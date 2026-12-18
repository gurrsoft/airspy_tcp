// bench_iq_resample.c - complete throughput/quality table for the
// production iq_resample module.
//
// Uses only the public iq_resample.h API, so it measures the exact code
// airspy_tcp runs. The module is single-backend per compilation unit, so
// the Makefile builds this file twice (see `make bench`):
//   tests/bench_iq_resample_soxr  (libsoxr backend)
//   tests/bench_iq_resample_lsr   (libsamplerate backend)
// Each binary prints:
//   1) quality agreement - how well a known tone survives each -Q level
//   2) throughput grid   - -Q 0..3 x ratio x block size, in kS/s input
// Host-only, no device needed. Only backends whose library is installed
// are built.

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <math.h>
#include "iq_resample.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double now_sec(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// Minimum measured time per grid cell. 0.25 s keeps the slowest cell
// (libsamplerate SINC_BEST) around a second while staying precise enough.
#define MIN_SECS 0.25

// ---------------------------------------------------------------- part 1 --
// Quality agreement: resample a known sine through each -Q level and
// measure, Hann-windowed, the signal band and two "floor" bands (where
// folding artifacts and noise would show up). The Hann window matters:
// rectangular-window leakage from a non-bin-centered tone dominates
// floor bands within a few kHz of the tone.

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

// Power of the output I channel in [lo, hi] Hz via a direct Hann-windowed
// DFT over the whole output. O(bins * n); the outputs here are short.
static double band_power(const short *out, long frames, double fs,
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
			double w = 0.5 - 0.5 * cos(2.0 * M_PI * idx / (n - 1));
			double ph = -2.0 * M_PI * k * idx / n;
			sr += w * out[2 * idx] * cos(ph);
			si += w * out[2 * idx] * sin(ph);
		}
		pw += sr * sr + si * si;
	}
	return pw;
}

static void quality_check(void)
{
	const int nblocks = 8, skip = 4, block = 8192;
	const double hw = 6000000.0, cl = 2048000.0, freq = 100000.0;
	const double nyq = cl / 2.0;
	long out_cap = (long)((nblocks - skip) * block * cl / hw) + 1024;
	short *in = malloc((size_t) nblocks * block * 2 * sizeof(short));
	short *out = malloc((size_t) out_cap * 2 * sizeof(short));
	double p_sig[4], p_nyq[4], p_mid[4];
	int q, b;

	if (!in || !out) { printf("oom\n"); exit(1); }
	srand(42);
	fill_sine(in, nblocks * block, hw, freq);

	printf("== quality agreement (%.3f MSPS -> %.3f MSPS, tone %.0f Hz,"
	       " Hann-windowed) ==\n", hw / 1e6, cl / 1e6, freq);

	for (q = 0; q <= 3; q++) {
		iq_resampler *rs = iq_resample_create((uint32_t) hw,
						      (uint32_t) cl,
						      (iq_quality_t) q);
		long total = 0;

		if (rs == NULL) {
			printf("  -Q %d: create failed\n", q);
			p_sig[q] = p_nyq[q] = p_mid[q] = 0.0;
			continue;
		}
		for (b = 0; b < nblocks; b++) {
			int n = iq_resample_process(rs, in + (size_t) b * block * 2,
						    block, out + total * 2,
						    (int) (out_cap - total));
			if (b >= skip && total + n <= out_cap)
				total += n;
		}
		iq_resample_destroy(rs);

		p_sig[q] = band_power(out, total, cl, freq * 0.95, freq * 1.05);
		p_nyq[q] = band_power(out, total, cl, nyq * 0.9, nyq * 0.99);
		p_mid[q] = band_power(out, total, cl, freq * 3.0, freq * 4.0);
	}

	for (q = 0; q <= 3; q++) {
		if (p_sig[q] <= 0.0)
			continue;
		printf("  -Q %d: signal %10.4g (%+.2f dB vs -Q 0)"
		       "  near-Nyquist %6.1f dB  mid-band %6.1f dB\n",
		       q, p_sig[q], 10.0 * log10(p_sig[q] / p_sig[0]),
		       p_nyq[q] > 0 ? 10.0 * log10(p_nyq[q] / p_sig[q]) : -999.0,
		       p_mid[q] > 0 ? 10.0 * log10(p_mid[q] / p_sig[q]) : -999.0);
	}

	free(in);
	free(out);
}

// ---------------------------------------------------------------- part 2 --
// Throughput grid: -Q 0..3 x ratio x block size, reported as maximum
// input frames/s. Ratios cover the worst decimation (Airspy 6 MSPS to a
// 2.048 MSPS client), the two other useful Mini ratios, and upsampling.

static const struct {
	double hw, cl;
	const char *label;
} RATIOS[] = {
	{ 6000000.0, 2048000.0, "6.000M->2.048M" },	// ratio 0.341, worst case
	{ 4096000.0, 2048000.0, "4.096M->2.048M" },	// ratio 0.500
	{ 3000000.0, 2048000.0, "3.000M->2.048M" },	// ratio 0.683
	{ 2048000.0, 4096000.0, "2.048M->4.096M" },	// ratio 2.000, upsample
};
#define NRATIOS ((int) (sizeof(RATIOS) / sizeof(RATIOS[0])))

static const int BLOCKS[] = { 4096, 8192, 16384 };
#define NBLOCKS ((int) (sizeof(BLOCKS) / sizeof(BLOCKS[0])))

// Stream blocks through rs for at least MIN_SECS; return input frames
// per second. The input block is generated once and reused: resampler
// throughput doesn't depend on signal content, and regenerating a sine
// inside the timed loop would dominate the fast backends.
static double throughput(iq_resampler *rs, double hw_rate, int block)
{
	short *in, *out;
	int out_cap = iq_resample_out_capacity(rs, block);
	long total_in = 0;
	double t0, t1;
	int i;

	in = malloc((size_t) block * 2 * sizeof(short));
	out = malloc((size_t) out_cap * 2 * sizeof(short));
	if (!in || !out) { printf("oom\n"); exit(1); }

	for (i = 0; i < block; i++) {
		double ph = 2.0 * M_PI * 100000.0 * i / hw_rate;
		in[2 * i] = (short)(2000.0 * sin(ph));
		in[2 * i + 1] = 0;
	}

	t0 = now_sec();
	do {
		iq_resample_process(rs, in, block, out, out_cap);
		total_in += block;
	} while (now_sec() - t0 < MIN_SECS);
	t1 = now_sec();

	free(in);
	free(out);
	return (double) total_in / (t1 - t0);
}

static void throughput_grid(void)
{
	int r, b, q;

	printf("\n== throughput: max input kS/s (min %.2f s per cell) ==\n",
	       MIN_SECS);
	printf("  %-16s %7s", "ratio", "block");
	for (q = 0; q <= 3; q++)
		printf(" %10s", q == 0 ? "-Q 0" : q == 1 ? "-Q 1" :
		       q == 2 ? "-Q 2" : "-Q 3");
	fputc('\n', stdout);

	for (r = 0; r < NRATIOS; r++) {
		for (b = 0; b < NBLOCKS; b++) {
			int block = BLOCKS[b];
			printf("  %-16s %7d", RATIOS[r].label, block);
			for (q = 0; q <= 3; q++) {
				iq_resampler *rs = iq_resample_create(
					(uint32_t) RATIOS[r].hw,
					(uint32_t) RATIOS[r].cl,
					(iq_quality_t) q);
				double kss;
				if (rs == NULL) {
					printf(" %10s", "fail");
					continue;
				}
				kss = throughput(rs, RATIOS[r].hw, block) / 1000.0;
				iq_resample_destroy(rs);
				printf(" %10.0f", kss);
			}
			fputc('\n', stdout);
		}
	}
}

int main(void)
{
	printf("bench_iq_resample (backend: %s)\n", iq_resample_backend());

	quality_check();
	throughput_grid();

	return 0;
}