// iq_resample.h - shared int16 I/Q resampling pipeline.
//
// Wraps a resampling backend behind a small API: create on rate switch,
// process int16 I/Q blocks, destroy. The backend is chosen at compile time
// (-DRESAMPLE_SOXR, -DRESAMPLE_SAMPLERATE, or -DRESAMPLE_NONE to compile
// resampling out); the Makefile auto-detects via pkg-config, preferring
// libsoxr. Enqueue-agnostic: the caller provides the output buffer, so
// airspy_tcp.c keeps its enqueue_iq() hand-off and benchmarks/tests can
// link the exact production code (see tests/).
//
// State is explicit (no function-statics). The resampler is NOT
// thread-safe; the caller serializes process() against create/destroy
// (airspy_tcp.c holds resample_mutex for this).

#ifndef IQ_RESAMPLE_H
#define IQ_RESAMPLE_H

#include <stdint.h>

// Relative quality levels - 0 is best, 3 is fastest. Each backend maps
// them to its own options (see tests/PERFORMANCE.md for the mapping and
// the measured throughput/quality data behind it):
//   BEST    -> soxr VHQ          / libsamplerate SINC_BEST
//   HIGH    -> soxr HQ           / libsamplerate SINC_MEDIUM
//   LOW     -> soxr LQ           / libsamplerate SINC_FASTEST
//   FASTEST -> soxr QQ           / libsamplerate LINEAR
typedef enum {
	IQ_RESAMPLE_BEST = 0,
	IQ_RESAMPLE_HIGH = 1,
	IQ_RESAMPLE_LOW = 2,
	IQ_RESAMPLE_FASTEST = 3
} iq_quality_t;

typedef struct iq_resampler iq_resampler;

// Create a resampler converting hw_rate -> client_rate (stereo int16
// I/Q interleaved). Returns NULL on failure - including when built with
// -DRESAMPLE_NONE, in which case iq_resample_backend() returns "none".
// The caller then either keeps the old configuration or falls back to
// pass-through.
iq_resampler *iq_resample_create(uint32_t hw_rate, uint32_t client_rate,
				 iq_quality_t quality);

void iq_resample_destroy(iq_resampler *rs);

// Output capacity in frames that iq_resample_process() may write for one
// call with in_frames input frames. Allocate the output buffer with this.
int iq_resample_out_capacity(const iq_resampler *rs, int in_frames);

// Resample in_frames int16 I/Q frames into out (caller buffer of at least
// iq_resample_out_capacity() frames). Returns the number of output frames
// written (0..capacity). Frames the backend holds back for filter flush
// come out on later calls - none are lost, even if the capacity is
// momentarily too small.
int iq_resample_process(iq_resampler *rs, const short *in, int in_frames,
			short *out, int out_cap);

// Backend identification for logging: "libsoxr", "libsamplerate", or
// "none" when built without resampling support.
const char *iq_resample_backend(void);

#endif // IQ_RESAMPLE_H