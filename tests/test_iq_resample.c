// test_iq_resample.c - unit tests for the shared iq_resample pipeline.
//
// Links against the production iq_resample.c, so the exact code
// airspy_tcp uses is what gets tested. The backend follows the Makefile
// auto-detection (soxr preferred); force one with:
//   make BACKEND=soxr test       /   make BACKEND=samplerate test
// Host-only, no device needed.

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <math.h>
#include "iq_resample.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define HW_RATE   4096000u
#define CLIENT    2048000u
#define BLOCK     4096
#define NBLOCKS   16
#define TONE      100000.0
#define AMP       8000
#define SKIP      4	// warm-up blocks discarded before measuring

static int failures = 0;

static void check(int ok, const char *what, const char *fmt, ...)
{
	va_list ap;
	if (!ok) {
		fprintf(stderr, "FAIL: %s: ", what);
		va_start(ap, fmt);
		vfprintf(stderr, fmt, ap);
		va_end(ap);
		fputc('\n', stderr);
		failures++;
	}
}

// Goertzel power of the I channel at frequency f
static double goertzel(const short *x, int frames, double fs, double f)
{
	double coeff = 2.0 * cos(2.0 * M_PI * f / fs);
	double s1 = 0, s2 = 0, s0;
	int i;
	for (i = 0; i < frames; i++) {
		s0 = x[2 * i] + coeff * s1 - s2;
		s2 = s1;
		s1 = s0;
	}
	return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

// Feed nblocks blocks of a sine (freq, amp) through rs; append the output
// (after skipping the first `skip` blocks) to out16. Returns frame count.
static int run_sine(iq_resampler *rs, double freq, int skip,
		    short *out16, int out_cap)
{
	short *in = malloc(BLOCK * 2 * sizeof(short));
	int total = 0, b, i;

	if (!in) { failures++; return 0; }
	for (b = 0; b < NBLOCKS; b++) {
		int n;
		for (i = 0; i < BLOCK; i++) {
			double t = (double) (b * BLOCK + i) / HW_RATE;
			in[2 * i] = (short) (AMP * sin(2.0 * M_PI * freq * t));
			in[2 * i + 1] = 0;
		}
		n = iq_resample_process(rs, in, BLOCK, out16 + 2 * total,
					out_cap - total);
		if (b >= skip && total + n <= out_cap)
			total += n;
		else if (b >= skip)
			check(0, "run_sine", "output buffer overflow");
	}
	free(in);
	return total;
}

// Every quality level: create, resample a tone, sanity-check the result.
static void test_quality_levels(void)
{
	int q;
	for (q = 0; q <= 3; q++) {
		iq_resampler *rs = iq_resample_create(HW_RATE, CLIENT,
						      (iq_quality_t) q);
		char label[64];
		short *out;
		int frames, i, expect = (NBLOCKS - SKIP) * BLOCK / 2;
		double mean = 0, p_tone, p_off;

		snprintf(label, sizeof(label), "-Q %d (%s backend)", q,
			 iq_resample_backend());
		check(rs != NULL, label, "iq_resample_create() failed");
		if (!rs)
			continue;

		out = malloc((size_t) (expect + 4096) * 2 * sizeof(short));
		if (!out) { failures++; iq_resample_destroy(rs); continue; }

		frames = run_sine(rs, TONE, SKIP, out, expect + 4096);

		// frame accounting: steady state emits ~ratio per input frame;
		// startup holdback + flush slack is bounded by a couple thousand
		check(frames > expect - 4096 && frames < expect + 4096, label,
		      "output frames %d, expected ~%d (ratio 0.5)", frames, expect);

		// the 100 kHz tone must still be at 100 kHz, and dominate an
		// out-of-band frequency
		p_tone = goertzel(out, frames, CLIENT, TONE);
		p_off = goertzel(out, frames, CLIENT, 400000.0);
		check(p_tone > 100.0 * p_off, label,
		      "tone not preserved: P(100k)=%.3g P(400k)=%.3g", p_tone, p_off);

		// a sine has ~zero mean once the filter has settled
		for (i = 0; i < frames * 2; i += 2)
			mean += out[i];
		mean /= frames;
		check(fabs(mean) < 100.0, label, "DC offset %.1f after settling", mean);

		iq_resample_destroy(rs);
		free(out);
	}
}

// Upsampling: 2.048M -> 4.096M must emit ~2x the input frames.
static void test_upsample(void)
{
	iq_resampler *rs = iq_resample_create(CLIENT, HW_RATE, IQ_RESAMPLE_HIGH);
	short *in, *out;
	int total = 0, b, i;
	const int expect = (NBLOCKS - SKIP) * BLOCK * 2;

	check(rs != NULL, "upsample", "iq_resample_create() failed");
	if (!rs)
		return;

	in = malloc(BLOCK * 2 * sizeof(short));
	out = malloc((size_t) (expect + 4096) * 2 * sizeof(short));
	if (!in || !out) { failures++; goto done; }

	for (i = 0; i < BLOCK * 2; i++)
		in[i] = (i % 2) ? 0 : 1000;	// DC on I

	for (b = 0; b < NBLOCKS; b++) {
		int n = iq_resample_process(rs, in, BLOCK, out + 2 * total,
					    (expect + 4096) - total);
		if (b >= SKIP && total + n <= expect + 4096)
			total += n;
	}
	check(total > expect - 4096 && total < expect + 4096, "upsample",
	      "output frames %d, expected ~%d (ratio 2)", total, expect);

	// DC must be preserved through upsampling
	{
		double mean = 0;
		int i2;
		for (i2 = SKIP * BLOCK * 2; i2 < total * 2; i2 += 2)
			mean += out[i2];
		mean /= (total - SKIP * BLOCK);
		check(fabs(mean - 1000.0) < 20.0, "upsample",
		      "DC not preserved: mean %.1f, expected ~1000", mean);
	}

done:
	iq_resample_destroy(rs);
	free(in);
	free(out);
}

// A too-small output buffer must not lose data: frames held back come out
// on later calls (the contract in iq_resample.h).
static void test_small_buffer(void)
{
	iq_resampler *rs = iq_resample_create(HW_RATE, CLIENT, IQ_RESAMPLE_BEST);
	short *in, *out;
	int total = 0, b, i;
	int big = 0;

	check(rs != NULL, "small_buffer", "iq_resample_create() failed");
	if (!rs)
		return;

	in = malloc(BLOCK * 2 * sizeof(short));
	out = malloc(BLOCK * sizeof(short));	// deliberately too small
	if (!in || !out) { failures++; goto done; }

	for (i = 0; i < BLOCK * 2; i++)
		in[i] = 0;

	for (b = 0; b < NBLOCKS; b++) {
		int n = iq_resample_process(rs, in, BLOCK, out, BLOCK / 2);
		total += n;
		if (n > BLOCK / 2)
			check(0, "small_buffer", "wrote past out_cap");
	}
	// 16 blocks of DC-zero: steady state emits ~BLOCK/2 per call, minus
	// the startup holdback; a lossless backend stays within a few hundred
	// frames of 16*BLOCK/2 = 32768.
	big = NBLOCKS * BLOCK / 2;
	check(total > big - 2048 && total <= big, "small_buffer",
	      "frames %d vs steady-state %d (holdback should be small)", total, big);

done:
	iq_resample_destroy(rs);
	free(in);
	free(out);
}

int main(void)
{
	printf("iq_resample unit tests (backend: %s)\n", iq_resample_backend());

	test_quality_levels();
	test_upsample();
	test_small_buffer();

	if (failures) {
		printf("%d failure(s)\n", failures);
		return 1;
	}
	printf("all tests passed\n");
	return 0;
}