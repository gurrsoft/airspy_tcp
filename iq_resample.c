// iq_resample.c - shared int16 I/Q resampling pipeline (see iq_resample.h).
//
// Backend is selected at compile time: -DRESAMPLE_SOXR builds against
// libsoxr, -DRESAMPLE_SAMPLERATE against libsamplerate, and -DRESAMPLE_NONE
// compiles resampling out entirely (create() fails, process() returns 0).
// The Makefile auto-detects via pkg-config (soxr preferred); see
// tests/PERFORMANCE.md for the measurements behind the preference.

#include "iq_resample.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#ifdef RESAMPLE_SOXR
#include <soxr.h>
#elif defined(RESAMPLE_SAMPLERATE)
#include <samplerate.h>
#endif

// Extra output capacity beyond in_frames*ratio. A single call may emit a
// few more frames than the steady-state ratio while the filter flushes
// samples accumulated at startup; if capacity is ever too small the
// backends simply emit fewer frames now and hold the rest - no data loss.
#define RESAMPLE_SLACK 512

struct iq_resampler {
	double ratio;		// client_rate / hw_rate
#ifdef RESAMPLE_SOXR
	soxr_t soxr;
#elif defined(RESAMPLE_SAMPLERATE)
	SRC_STATE *src;
#endif
	float *fin;		// scratch: input as float, I/Q interleaved
	int fin_cap;		// in float values
	float *fout;		// scratch: resampler output as float
	int fout_cap;		// in float values
	int err_printed;	// report a process() failure only once
};

#if defined(RESAMPLE_SOXR) || defined(RESAMPLE_SAMPLERATE)

#ifdef RESAMPLE_SOXR

static unsigned soxr_quality_for(iq_quality_t q)
{
	switch (q) {
	case IQ_RESAMPLE_BEST:	return SOXR_VHQ;	// 28-bit
	case IQ_RESAMPLE_HIGH:	return SOXR_HQ;		// 20-bit
	case IQ_RESAMPLE_LOW:	return SOXR_LQ;
	default:		return SOXR_QQ;
	}
}

const char *iq_resample_backend(void) { return "libsoxr"; }

#else // RESAMPLE_SAMPLERATE

static int src_converter_for(iq_quality_t q)
{
	switch (q) {
	case IQ_RESAMPLE_BEST:	return SRC_SINC_BEST_QUALITY;
	case IQ_RESAMPLE_HIGH:	return SRC_SINC_MEDIUM_QUALITY;
	case IQ_RESAMPLE_LOW:	return SRC_SINC_FASTEST;
	default:		return SRC_LINEAR;
	}
}

const char *iq_resample_backend(void) { return "libsamplerate"; }

#endif // backend quality maps

#else // RESAMPLE_NONE

const char *iq_resample_backend(void) { return "none"; }

#endif // backend selection

iq_resampler *iq_resample_create(uint32_t hw_rate, uint32_t client_rate,
				 iq_quality_t quality)
{
	iq_resampler *rs = (iq_resampler *) calloc(1, sizeof(*rs));

	if (rs == NULL)
		return NULL;
	rs->ratio = (double) client_rate / (double) hw_rate;

#if defined(RESAMPLE_SOXR)
	{
		soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
		soxr_quality_spec_t q = soxr_quality_spec(soxr_quality_for(quality), 0);
		soxr_error_t err;

		// default runtime spec = single thread: measured best at our
		// block sizes anyway (tests/PERFORMANCE.md)
		rs->soxr = soxr_create((double) hw_rate, (double) client_rate, 2,
				       &err, &io, &q, NULL);
		if (rs->soxr == NULL) {
			fprintf(stderr, "soxr_create() failed: %s\n",
				soxr_strerror(err));
			free(rs);
			return NULL;
		}
	}
#elif defined(RESAMPLE_SAMPLERATE)
	{
		int err = 0;

		rs->src = src_new(src_converter_for(quality), 2, &err);
		if (rs->src == NULL) {
			fprintf(stderr, "src_new() failed with error %d\n", err);
			free(rs);
			return NULL;
		}
	}
#else // RESAMPLE_NONE
	{
		static int warned;

		if (!warned) {
			fprintf(stderr, "resampling not available: this build "
				"has neither libsoxr nor libsamplerate\n");
			warned = 1;
		}
	}
	free(rs);
	return NULL;
#endif

	return rs;
}

void iq_resample_destroy(iq_resampler *rs)
{
	if (rs == NULL)
		return;

#ifdef RESAMPLE_SOXR
	soxr_delete(rs->soxr);
#elif defined(RESAMPLE_SAMPLERATE)
	src_delete(rs->src);
#endif
	free(rs->fin);
	free(rs->fout);
	free(rs);
}

int iq_resample_out_capacity(const iq_resampler *rs, int in_frames)
{
	int cap = (int) (in_frames * rs->ratio) + RESAMPLE_SLACK;

	return cap > 0 ? cap : 1;
}

int iq_resample_process(iq_resampler *rs, const short *in, int in_frames,
			short *out, int out_cap)
{
	int in_len = in_frames * 2;		// I and Q interleaved
	int need = iq_resample_out_capacity(rs, in_frames);
	size_t cap = (size_t) (out_cap < need ? out_cap : need);
	int out_frames = 0, i;

	if (in_frames <= 0 || cap == 0)
		return 0;

	if (in_len > rs->fin_cap) {
		float *p = (float *) realloc(rs->fin, (size_t) in_len * sizeof(float));
		if (p == NULL)
			return 0;
		rs->fin = p;
		rs->fin_cap = in_len;
	}
	if ((int) (cap * 2) > rs->fout_cap) {
		float *p = (float *) realloc(rs->fout, (size_t) cap * 2 * sizeof(float));
		if (p == NULL)
			return 0;
		rs->fout = p;
		rs->fout_cap = (int) (cap * 2);
	}

	for (i = 0; i < in_len; i++)
		rs->fin[i] = (float) in[i] * (1.0f / 32768.0f);

#if defined(RESAMPLE_SOXR)
	{
		size_t idone = 0, odone = 0;
		soxr_error_t e = soxr_process(rs->soxr, rs->fin, (size_t) in_frames,
					      &idone, rs->fout, cap, &odone);
		if (e != 0) {
			if (!rs->err_printed) {
				fprintf(stderr, "soxr_process() failed: %s\n",
					soxr_strerror(e));
				rs->err_printed = 1;
			}
			return 0;
		}
		if ((int) idone < in_frames) {
			// output buffer filled before all input was consumed:
			// the unconsumed tail is dropped. Should not happen
			// with out_capacity()-sized buffers.
			if (!rs->err_printed) {
				fprintf(stderr, "soxr_process() input overflow: "
					"%d of %d frames consumed\n",
					(int) idone, in_frames);
				rs->err_printed = 1;
			}
		}
		out_frames = (int) odone;
	}
#elif defined(RESAMPLE_SAMPLERATE)
	{
		SRC_DATA data;

		data.data_in = rs->fin;
		data.input_frames = in_frames;
		data.data_out = rs->fout;
		data.output_frames = (int) cap;
		data.src_ratio = rs->ratio;
		data.end_of_input = 0;

		if (src_process(rs->src, &data) != 0) {
			if (!rs->err_printed) {
				fprintf(stderr, "src_process() failed with error %d\n",
					src_error(rs->src));
				rs->err_printed = 1;
			}
			return 0;
		}
		out_frames = (int) data.output_frames_gen;
	}
#endif

	if (out_frames <= 0)
		return 0;

	for (i = 0; i < out_frames * 2; i++) {
		float f = rs->fout[i] * 32767.0f;
		if (f > 32767.0f) f = 32767.0f;
		else if (f < -32768.0f) f = -32768.0f;
		out[i] = (short) lrintf(f);
	}

	return out_frames;
}