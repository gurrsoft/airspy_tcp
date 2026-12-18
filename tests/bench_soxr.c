// bench_soxr.c - libsoxr throughput and quality vs the libsamplerate backend
//
// Two parts:
//   1) Agreement check: resample a known sine (below Nyquist of the output
//      rate, so it must survive) with soxr and with libsamplerate at the
//      quality level we would map -Q onto, and compare in-band response,
//      stopband rejection and output noise.  Tells us the quality recipes
//      are comparable before we care about speed.
//   2) Throughput: same stage-split timing as bench_resample.c (int16->float,
//      resampler, float->int16), plus soxr's built-in multithreading via
//      soxr_runtime_spec(num_threads).
//
// Build: see `make bench-soxr` in the Makefile. Host-only, no device needed.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <soxr.h>
#include <samplerate.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double now_sec(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// Run fn for at least min_secs seconds; returns total seconds and reports
// the actual iteration count via *iters_done.
static double time_iters(void (*fn)(void *), void *arg, int n_iters,
			 double min_secs, long *iters_done)
{
	double t0, t1, elapsed;
	long i;

	t0 = now_sec();
	for (i = 0; i < n_iters; i++)
		fn(arg);
	t1 = now_sec();
	*iters_done = n_iters;
	elapsed = t1 - t0;
	if (elapsed >= min_secs)
		return elapsed;

	{
		long extra = (long)(n_iters * min_secs / elapsed);
		t0 = now_sec();
		for (i = 0; i < extra; i++)
			fn(arg);
		t1 = now_sec();
		*iters_done += extra;
		return elapsed + (t1 - t0);
	}
}

// ---------------------------------------------------------------- part 1 --

// Resample `frames` frames of interleaved stereo sine (freq hz on I only,
// Q = 0) through one converter call sequence, returning the output as
// interleaved float.  Both backends are fed identical input.
struct sine_out {
	float *data;   // frames_out * 2
	long frames_out;
};

static void fill_sine(short *iq, int frames, double hw_rate, double freq)
{
	int i;
	for (i = 0; i < frames; i++) {
		double ph = 2.0 * M_PI * freq * i / hw_rate;
		// 12-bit-ish amplitude with a little dither so quantization
		// noise doesn't dominate the comparison
		iq[2 * i] = (short)(2000.0 * sin(ph) + (rand() % 5 - 2));
		iq[2 * i + 1] = (short)(rand() % 5 - 2);
	}
}

// power of output I channel in [lo, hi] Hz via a direct DFT over the whole
// output (no decimation - decimating the probe aliases the measured tone).
// O(bins * n); the agreement check uses short outputs so this is fine.
static double band_power(const float *out, long frames, double fs,
			 double lo, double hi)
{
	double pw = 0.0;
	long n = frames, k0 = (long)(lo / fs * n), k1 = (long)(hi / fs * n);
	long k;
	if (k1 >= n) k1 = n - 1;
	for (k = k0; k <= k1; k++) {
		double sr = 0.0, si = 0.0;
		long idx;
		for (idx = 0; idx < n; idx++) {
			// Hann window: without it, leakage skirts from a
			// non-bin-centered tone dominate "noise floor" bands
			// within a few kHz of the tone (measured: floors above
			// the signal power itself).
			double w = 0.5 - 0.5 * cos(2.0 * M_PI * idx / (n - 1));
			double ph = -2.0 * M_PI * k * idx / n;
			sr += w * out[2 * idx] * cos(ph);
			si += w * out[2 * idx] * sin(ph);
		}
		pw += sr * sr + si * si;
	}
	return pw;
}

// Resample `nblocks` blocks of the same sine through a fresh converter and
// append the steady-state output (after `skip` warmup blocks) to `out`.
// Returns total frames written.  backend: 0 = soxr VHQ, 1 = lsr SINC_BEST.
static long resample_steady(int backend, double hw_rate, double client_rate,
			    double freq, int nblocks, int skip,
			    const short *iq, float *out, long out_cap)
{
	const int frames = 8192;
	float *fin = malloc((size_t)frames * 2 * sizeof(float));
	float *fout = malloc((size_t)(frames + 512) * 2 * sizeof(float));
	long total = 0;
	int blk, i;
	soxr_t sx = NULL;
	SRC_STATE *lsr = NULL;
	int err;

	if (backend == 0) {
		soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
		soxr_quality_spec_t qs = soxr_quality_spec(SOXR_VHQ, 0);
		soxr_error_t e = NULL;
		sx = soxr_create(hw_rate, client_rate, 2, &e, &io, &qs, NULL);
		if (sx == NULL) { printf("soxr_create failed: %s\n", soxr_strerror(e)); exit(1); }
	} else {
		lsr = src_new(SRC_SINC_BEST_QUALITY, 2, &err);
		if (lsr == NULL) { printf("src_new failed\n"); exit(1); }
	}

	for (blk = 0; blk < nblocks; blk++) {
		const short *src = iq + (size_t)(blk % 8) * frames * 2;
		for (i = 0; i < frames * 2; i++)
			fin[i] = (float)src[i] * (1.0f / 32768.0f);

		if (backend == 0) {
			size_t idone = 0, odone = 0;
			soxr_error_t e = soxr_process(sx, fin, frames, &idone,
						      fout, frames + 512, &odone);
			if (e) { printf("soxr_process failed: %s\n", soxr_strerror(e)); exit(1); }
			if (blk >= skip && total + (long)odone <= out_cap) {
				memcpy(out + total * 2, fout, odone * 2 * sizeof(float));
				total += (long)odone;
			}
		} else {
			SRC_DATA d;
			d.data_in = fin; d.input_frames = frames;
			d.data_out = fout; d.output_frames = frames + 512;
			d.src_ratio = client_rate / hw_rate; d.end_of_input = 0;
			if (src_process(lsr, &d) != 0) {
				printf("src_process failed: %s\n",
				       src_strerror(src_error(lsr)));
				exit(1);
			}
			if (blk >= skip && total + d.output_frames_gen <= out_cap) {
				memcpy(out + total * 2, fout,
				       d.output_frames_gen * 2 * sizeof(float));
				total += d.output_frames_gen;
			}
		}
	}

	if (sx) soxr_delete(sx);
	if (lsr) src_delete(lsr);
	free(fin); free(fout);
	return total;
}

static void agreement_check(double hw_rate, double client_rate, double freq)
{
	const int frames_total = 8 * 8192;   // 8 blocks of 8192
	const int skip = 4;                  // discard first 4 blocks (startup)
	const long out_cap = (long)((frames_total - skip * 8192) * client_rate / hw_rate) + 1024;
	short *iq = malloc((size_t)frames_total * 2 * sizeof(short));
	float *out_soxr = malloc((size_t)out_cap * 2 * sizeof(float));
	float *out_lsr = malloc((size_t)out_cap * 2 * sizeof(float));
	long n_soxr, n_lsr;
	double p_sig_s, p_sig_l, p_stop_s, p_stop_l, p_noise_s, p_noise_l;

	// 8 distinct blocks so the tone phase is continuous across the stream
	fill_sine(iq, frames_total, hw_rate, freq);

	n_soxr = resample_steady(0, hw_rate, client_rate, freq, 8, skip, iq, out_soxr, out_cap);
	n_lsr = resample_steady(1, hw_rate, client_rate, freq, 8, skip, iq, out_lsr, out_cap);

	// band powers: signal band, the band just below Nyquist (where folding
	// artifacts would land for a tone near Nyquist), and a noise-floor
	// reference band chosen to exclude the tone and its immediate edges.
	{
		double nyq = client_rate / 2.0;
		double lo = freq * 0.95, hi = freq * 1.05;   // signal
		double nlo = nyq * 0.9, nhi = nyq * 0.99;    // near-Nyquist band
		// noise reference: a band at least 10% of Nyquist away from the
		// tone, on whichever side has room
		double mlo, mhi;
		if (freq < nyq * 0.5) { mlo = freq * 3; mhi = freq * 4; }
		else { mlo = freq * 0.2; mhi = freq * 0.3; }
		if (mhi > nyq) { mhi = nyq * 0.999; mlo = mhi * 0.5; }
		p_sig_s = band_power(out_soxr, n_soxr, client_rate, lo, hi);
		p_sig_l = band_power(out_lsr, n_lsr, client_rate, lo, hi);
		p_stop_s = band_power(out_soxr, n_soxr, client_rate, nlo, nhi);
		p_stop_l = band_power(out_lsr, n_lsr, client_rate, nlo, nhi);
		p_noise_s = band_power(out_soxr, n_soxr, client_rate, mlo, mhi);
		p_noise_l = band_power(out_lsr, n_lsr, client_rate, mlo, mhi);
	}

	printf("  %.3f MSPS -> %.3f MSPS, tone %.0f Hz (%ld frames each):\n",
	       hw_rate / 1e6, client_rate / 1e6, freq, n_soxr);
	printf("    signal power    soxr %10.4g  lsr %10.4g  (ratio %.4f)\n",
	       p_sig_s, p_sig_l, p_sig_l > 0 ? p_sig_s / p_sig_l : 0.0);
	printf("    near-Nyquist    soxr %10.4g  lsr %10.4g  (soxr/signal %.1f dB)\n",
	       p_stop_s, p_stop_l,
	       p_stop_s > 0 ? 10 * log10(p_stop_s / p_sig_s) : -999.0);
	printf("    mid-band floor  soxr %10.4g  lsr %10.4g  (soxr/signal %.1f dB)\n",
	       p_noise_s, p_noise_l,
	       p_noise_s > 0 ? 10 * log10(p_noise_s / p_sig_s) : -999.0);

	free(iq); free(out_soxr); free(out_lsr);
}

// ---------------------------------------------------------------- part 2 --

struct bench {
	soxr_t sx;
	SRC_STATE *lsr;
	short *in16;
	float *fin;
	float *fout;
	short *out16;
	int frames;
	int out_cap;
	double ratio;
};

static void conv_in(void *arg)
{
	struct bench *b = arg;
	int n = b->frames * 2, i;
	for (i = 0; i < n; i++)
		b->fin[i] = (float)b->in16[i] * (1.0f / 32768.0f);
}

static void do_soxr(void *arg)
{
	struct bench *b = arg;
	size_t idone = 0, odone = 0;
	soxr_error_t e = soxr_process(b->sx, b->fin, b->frames, &idone,
				      b->fout, b->out_cap, &odone);
	if (e) { printf("soxr_process failed: %s\n", soxr_strerror(e)); exit(1); }
}

static void do_lsr(void *arg)
{
	struct bench *b = arg;
	SRC_DATA d;
	d.data_in = b->fin; d.input_frames = b->frames;
	d.data_out = b->fout; d.output_frames = b->out_cap;
	d.src_ratio = b->ratio; d.end_of_input = 0;
	if (src_process(b->lsr, &d) != 0) { printf("src_process failed\n"); exit(1); }
}

static void conv_out(void *arg)
{
	struct bench *b = arg;
	int n = (int)(b->frames * b->ratio) * 2, i;
	for (i = 0; i < n; i++) {
		float f = b->fout[i] * 32767.0f;
		if (f > 32767.0f) f = 32767.0f;
		else if (f < -32768.0f) f = -32768.0f;
		b->out16[i] = (short)lrintf(f);
	}
}

static void bench_one(const char *label, int use_soxr, int quality_recipe,
		      double hw_rate, double client_rate, int frames,
		      unsigned num_threads)
{
	struct bench b;
	long it_in, it_rs, it_out;
	double sec_in, sec_rs, sec_out, total;
	int err, i;

	b.frames = frames;
	b.ratio = client_rate / hw_rate;
	b.out_cap = (int)(frames * b.ratio) + 512;
	b.in16 = malloc((size_t)frames * 2 * sizeof(short));
	b.fin = malloc((size_t)frames * 2 * sizeof(float));
	b.fout = calloc((size_t)b.out_cap * 2, sizeof(float));
	b.out16 = malloc((size_t)b.out_cap * 2 * sizeof(short));
	if (!b.in16 || !b.fin || !b.fout || !b.out16) { printf("oom\n"); exit(1); }
	srand(42);
	for (i = 0; i < frames * 2; i++)
		b.in16[i] = (short)(rand() - RAND_MAX / 2);

	if (use_soxr) {
		soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
		soxr_quality_spec_t qs = soxr_quality_spec(quality_recipe, 0);
		soxr_runtime_spec_t rt = soxr_runtime_spec(num_threads);
		soxr_error_t e = NULL;
		b.sx = soxr_create(hw_rate, client_rate, 2, &e, &io, &qs, &rt);
		if (b.sx == NULL) { printf("soxr_create failed: %s\n", soxr_strerror(e)); exit(1); }
	} else {
		b.lsr = src_new(quality_recipe, 2, &err);
		if (b.lsr == NULL) { printf("src_new failed\n"); exit(1); }
	}

	// warmup
	for (i = 0; i < 2000; i++)
		use_soxr ? do_soxr(&b) : do_lsr(&b);

	sec_in = time_iters(conv_in, &b, 100, 0.2, &it_in);
	sec_rs = time_iters(use_soxr ? do_soxr : do_lsr, &b, 100, 0.2, &it_rs);
	sec_out = time_iters(conv_out, &b, 100, 0.2, &it_out);

	total = sec_in / it_in + sec_rs / it_rs + sec_out / it_out;

	printf("  %-24s blk %5d thr %2u: in %4.1f%%  resample %4.1f%%  out %4.1f%%"
	       "  |  max input %8.0f kS/s\n",
	       label, frames, num_threads,
	       100 * (sec_in / it_in) / total, 100 * (sec_rs / it_rs) / total,
	       100 * (sec_out / it_out) / total,
	       (double)frames / total / 1000.0);

	if (use_soxr) soxr_delete(b.sx);
	else src_delete(b.lsr);
	free(b.in16); free(b.fin); free(b.fout); free(b.out16);
}

int main(int argc, char **argv)
{
	// part 1: quality agreement at our worst ratio
	printf("== part 1: output agreement, soxr VHQ vs libsamplerate SINC_BEST ==\n");
	agreement_check(6000000.0, 2048000.0, 100000.0);
	agreement_check(4096000.0, 2048000.0, 500000.0);

	// part 2: throughput at the mapping we propose for -Q
	//   -Q 0 -> SOXR_VHQ / SINC_BEST,  -Q 1 -> SOXR_HQ / SINC_MEDIUM,
	//   -Q 2 -> SOXR_LQ  / SINC_FASTEST
	printf("\n== part 2: throughput (ratio 2.048M/6.000M = worst case) ==\n");
	{
		double hw = 6000000.0, cl = 2048000.0;
		bench_one("soxr VHQ  (-Q 0)", 1, SOXR_VHQ, hw, cl, 8192, 1);
		bench_one("soxr HQ   (-Q 1)", 1, SOXR_HQ,  hw, cl, 8192, 1);
		bench_one("soxr LQ   (-Q 2)", 1, SOXR_LQ,  hw, cl, 8192, 1);
		bench_one("soxr QQ   (-Q 2?)", 1, SOXR_QQ, hw, cl, 8192, 1);
		bench_one("lsr SINC_BEST", 0, SRC_SINC_BEST_QUALITY, hw, cl, 8192, 1);
		bench_one("lsr SINC_MEDIUM", 0, SRC_SINC_MEDIUM_QUALITY, hw, cl, 8192, 1);
		bench_one("lsr SINC_FASTEST", 0, SRC_SINC_FASTEST, hw, cl, 8192, 1);
	}

	// multithreading angle
	printf("\n== part 2b: soxr VHQ with runtime threads ==\n");
	{
		double hw = 6000000.0, cl = 2048000.0;
		bench_one("soxr VHQ threads=0", 1, SOXR_VHQ, hw, cl, 8192, 0);
		bench_one("soxr VHQ threads=2", 1, SOXR_VHQ, hw, cl, 8192, 2);
		bench_one("soxr VHQ threads=4", 1, SOXR_VHQ, hw, cl, 8192, 4);
	}

	// block-size sensitivity for the chosen recipe
	printf("\n== part 2c: soxr VHQ block sizes ==\n");
	{
		double hw = 6000000.0, cl = 2048000.0;
		bench_one("soxr VHQ", 1, SOXR_VHQ, hw, cl, 4096, 1);
		bench_one("soxr VHQ", 1, SOXR_VHQ, hw, cl, 16384, 1);
	}

	if (argc > 1) (void)argc;
	return 0;
}