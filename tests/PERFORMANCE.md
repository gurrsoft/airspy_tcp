# Resampling performance: libsamplerate vs libsoxr

Measurements behind the `-Q` resampling backend choice. Benchmark programs:
`tests/bench_resample.c` (`make bench`) and `tests/bench_soxr.c`
(`make bench-soxr`). Both are host-only (no Airspy needed).

Measured 2026-12 on an Intel Core i7-13600K, one core, `-O2`,
libsamplerate 0.2.2, libsoxr 0.1.3.

## Why this was measured

`-Q 0` (libsamplerate `SINC_BEST`) could not keep up with the 4.096/6 MSPS
Airspy rates: it needs 4.1–6 MS/s of input processing but delivers only
2.2–2.5 MS/s per core — 165–270% of one core. Resampling runs synchronously
inside the libairspy USB callback, so CPU saturation directly causes USB
overruns and dropouts.

## Where the CPU time goes

`bench_resample` times the three stages of the pipeline separately:
int16→float conversion, `src_process()`, float→int16 conversion (per
8192-frame block, SINC_BEST, ratio 0.5: conv_in 1.0 µs, **src 3263 µs**,
conv_out 3.6 µs).

| `-Q` | libsamplerate converter | max input throughput | conversion share |
|---|---|---|---|
| 0 best | SINC_BEST | 2.2–2.5 MS/s | <0.5% |
| 1 medium | SINC_MEDIUM | 7.6–7.8 MS/s | <1% |
| 2 fastest | SINC_FASTEST | ~17 MS/s | ~2% |
| — | LINEAR (reference) | 200–300 MS/s | ~33% |

Conclusions:

- **Float conversion is negligible** with the SINC converters — optimizing it
  would be pointless. (With LINEAR it's a third of the cost, but LINEAR is
  100× faster than SINC_BEST anyway.)
- The sinc math is ~100% of the cost; **quality level dominates**. Ratio
  matters little (worst case 0.341 is only ~12% slower than 0.5).

## libsoxr throughput (worst case: ratio 2.048M/6.000M = 0.341, 8192-frame blocks)

| soxr quality | max input throughput | vs libsamplerate equivalent |
|---|---|---|
| VHQ (28-bit) | **~95 MS/s** | 42× faster than SINC_BEST (2.27 MS/s) |
| HQ (20-bit) | ~149 MS/s | 19× faster than SINC_MEDIUM (7.8 MS/s) |
| LQ | ~172 MS/s | 10× faster than SINC_FASTEST (17.7 MS/s) |
| QQ | ~282 MS/s | (libsamplerate LINEAR: 200–300 MS/s) |

`-Q 0` needs 6 MS/s input processing; soxr VHQ delivers 95 MS/s — **~16×
headroom** on one core, versus a 270%-of-one-core deficit for libsamplerate.

Block size (4096 / 8192 / 16384 frames) makes no measurable difference
(93–95 MS/s for VHQ at all three).

### Multithreading: no benefit at these block sizes

soxr 0.1.3 has built-in threading (`soxr_runtime_spec(num_threads)`,
0 = per `OMP_NUM_THREADS`). Measured with VHQ at 8192-frame blocks:

| threads | max input throughput |
|---|---|
| 0 (per env) | 95–123 MS/s |
| 2 | 93 MS/s |
| 4 | 93 MS/s |

All within run-to-run variance — 8192-frame blocks are below soxr's internal
parallelization threshold, and the single-threaded budget is already 16× the
requirement. **No need for multiple conversion threads**; the module keeps
the default single-threaded runtime spec. (On a many-core machine with much
larger block sizes it could engage, but there is nothing to win here.)

## Quality: soxr vs libsamplerate agreement

`bench_soxr` part 1 resamples the same sine wave through both backends
(steady state, filter startup discarded) and compares band powers with a
full non-decimated DFT (Hann-windowed — with a rectangular window, leakage
skirts from the tone dominate noise-floor bands within a few kHz of it;
an early version of the benchmark measured this and produced a bogus
"soxr worse" result):

| case | signal power ratio (soxr/lsr) | near-Nyquist residual | mid-band floor |
|---|---|---|---|
| 6M→2.048M, 100 kHz tone | 1.007 | soxr −78.8 dB rel. signal | soxr −73.2 dB, lsr −73.2 dB |
| 4.096M→2.048M, 500 kHz tone | 1.036 | soxr −75.7 dB rel. signal | soxr −66.4 dB, lsr −66.6 dB |

Signal amplitudes agree within 3.6% (the remainder is the different filter
passband/rolloff tradeoffs of the two libraries), and residual/noise floors
are identical within measurement precision. Both backends are transparent
for SDR use; neither shows a quality advantage over the other.

## `-Q` mapping (both backends, consistent quality ordering)

Quality levels are defined relative — 0 is best, 3 is fastest — and each
backend maps them to its own best/medium/fastest options:

| `-Q` | soxr backend (default when installed) | libsamplerate backend (fallback) |
|---|---|---|
| 0 | SOXR_VHQ (28-bit) | SRC_SINC_BEST_QUALITY |
| 1 | SOXR_HQ (20-bit) | SRC_SINC_MEDIUM_QUALITY |
| 2 | SOXR_LQ | SRC_SINC_FASTEST |
| 3 | SOXR_QQ | SRC_LINEAR |

Note on `-Q 3` with libsamplerate: it maps to LINEAR, not to another SINC
level, because LINEAR is the only libsamplerate option that is genuinely
fast (~250 MS/s — the point of `-Q 3` is low-power devices such as a
Raspberry Pi). On the libsamplerate backend, `-Q 2` (SINC_FASTEST) is
already the lowest-quality SINC option. The quality *ordering* stays
consistent across backends; the absolute character of each level differs
(see the quality agreement section above).

## Recommendation

The Makefile auto-detects the backend via pkg-config and prefers libsoxr,
so a plain `make` gets the fast backend for `-Q 0` at full Airspy rates.
If only libsamplerate is installed it is used instead (fine for `-Q 1`,
~30% headroom at 6 MSPS, and all lower levels); with neither library
installed, resampling is compiled out and `-Q` reports an error. Force a
specific backend with `make BACKEND=soxr|samplerate|none`.