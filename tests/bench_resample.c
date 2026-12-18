// bench_resample.c - where does resampling CPU time actually go?
//
// Replicates the workload of resample_block() in airspy_tcp.c and times the
// three stages separately:
//   A) int16 -> float conversion (short* -> float* loop)
//   B) src_process()            (libsamplerate SINC/LINEAR filtering)
//   C) float -> int16 conversion (clamp + lrintf loop)
//
// For each converter quality, ratio and block size it reports per-stage time,
// the percentage breakdown, and the maximum sustainable input data rate
// (input frames/s) the CPU can sustain for that combination.
//
// Build: see `make bench` in the Makefile. Host-only, no device needed.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <samplerate.h>

#define FRAMES_PER_SEC 1000000.0

static double now_sec(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// Run fn for at least min_secs seconds (or n_iters, whichever runs longer).
// Returns total seconds; reports the actual iteration count via *iters_done
// (the extend-to-min-secs branch runs more iterations than n_iters).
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

	// extend until min_secs reached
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

struct bench {
	SRC_STATE *st;
	short *in16;      // synthetic input, int16 I/Q interleaved
	float *fin;       // converted input
	float *fout;      // raw resampler output
	short *out16;     // converted output
	int frames;       // input frames per call
	int out_cap;      // fout/out16 capacity in frames
	double ratio;
	long gen;         // last output_frames_gen seen
};

// A) int16 -> float, exactly as resample_block() does it
static void conv_in(void *arg)
{
	struct bench *b = arg;
	int n = b->frames * 2, i;
	for (i = 0; i < n; i++)
		b->fin[i] = (float)b->in16[i] * (1.0f / 32768.0f);
}

// B) libsamplerate processing only
static void do_src(void *arg)
{
	struct bench *b = arg;
	SRC_DATA data;

	data.data_in = b->fin;
	data.input_frames = b->frames;
	data.data_out = b->fout;
	data.output_frames = b->out_cap;
	data.src_ratio = b->ratio;
	data.end_of_input = 0;

	if (src_process(b->st, &data) != 0) {
		printf("src_process failed: %d\n", src_error(b->st));
		exit(1);
	}
	b->gen = data.output_frames_gen;
}

// C) float -> int16 with clamp + lrint, exactly as resample_block()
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

struct result {
	const char *qname;
	int frames;
	double ratio;
	double t_in, t_src, t_out;   // seconds for the timed loop
	double in_rate;              // sustainable input frames/s
};

static void bench_one(const char *qname, int converter, const char *rname,
		      double ratio, int frames)
{
	struct bench b;
	int err, i;
	long it_in, it_src, it_out;
	double total, sec_in, sec_src, sec_out;

	b.st = src_new(converter, 2, &err);
	if (b.st == NULL) {
		printf("src_new failed: %d\n", err);
		exit(1);
	}
	b.frames = frames;
	b.ratio = ratio;
	b.out_cap = (int)(frames * ratio) + 512;

	b.in16 = malloc((size_t)frames * 2 * sizeof(short));
	b.fin = malloc((size_t)frames * 2 * sizeof(float));
	b.fout = malloc((size_t)b.out_cap * 2 * sizeof(float));
	b.out16 = malloc((size_t)b.out_cap * 2 * sizeof(short));
	if (!b.in16 || !b.fin || !b.fout || !b.out16) {
		printf("out of memory\n");
		exit(1);
	}
	// deterministic pseudo-random full-scale-ish signal
	srand(42);
	for (i = 0; i < frames * 2; i++)
		b.in16[i] = (short)(rand() - RAND_MAX / 2);

	// warmup (fills the sinc filter history so we time steady state)
	for (i = 0; i < 1000; i++)
		do_src(&b);

	// Time each phase separately, then combine as per-input-frame cost:
	// pipeline rate = 1 / (t_in + t_src + t_out) per input frame.
	sec_in = time_iters(conv_in, &b, 100, 0.2, &it_in);
	sec_src = time_iters(do_src, &b, 100, 0.2, &it_src);
	sec_out = time_iters(conv_out, &b, 100, 0.2, &it_out);

	total = sec_in / it_in + sec_src / it_src + sec_out / it_out;

	printf("  %-14s ratio %-9s blk %5d: ", qname, rname, frames);
	printf("in %5.1f%%  src %5.1f%%  out %5.1f%%  |  ",
	       100 * (sec_in / it_in) / total, 100 * (sec_src / it_src) / total,
	       100 * (sec_out / it_out) / total);
	printf("max input %8.0f kS/s\n", (double)frames / total / 1000.0);

	src_delete(b.st);
	free(b.in16); free(b.fin); free(b.fout); free(b.out16);
}

int main(void)
{
	// block sizes to sweep; libairspy delivers ~4k-16k samples per callback
	static const int blocks[] = { 4096, 8192, 16384 };
	// the ratios we actually generate: hw 4.096M/3M/6M -> client rates
	struct { const char *name; double ratio; } ratios[] = {
		{ "2.048M/4.096M", 2048000.0 / 4096000.0 },   // 0.5, downsample 2:1
		{ "2.000M/3.000M", 2000000.0 / 3000000.0 },   // 0.667, downsample 3:2
		{ "2.048M/6.000M", 2048000.0 / 6000000.0 },   // 0.341, worst case
	};
	struct { const char *name; int conv; } quals[] = {
		{ "SINC_BEST",  SRC_SINC_BEST_QUALITY },
		{ "SINC_MEDIUM", SRC_SINC_MEDIUM_QUALITY },
		{ "SINC_FASTEST", SRC_SINC_FASTEST },
		{ "LINEAR",     SRC_LINEAR },
	};
	unsigned q, r, blk;

	printf("bench_resample: conversion vs libsamplerate cost breakdown\n");
	printf("(lower 'max input kS/s' = more CPU-bound; ratio 0.341 is the worst case)\n\n");

	for (q = 0; q < sizeof(quals) / sizeof(quals[0]); q++) {
		for (r = 0; r < sizeof(ratios) / sizeof(ratios[0]); r++) {
			for (blk = 0; blk < sizeof(blocks) / sizeof(blocks[0]); blk++)
				bench_one(quals[q].name, quals[q].conv,
					  ratios[r].name, ratios[r].ratio, blocks[blk]);
		}
		printf("\n");
	}
	return 0;
}