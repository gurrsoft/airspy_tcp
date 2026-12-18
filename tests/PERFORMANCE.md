# Resampling performance: libsamplerate vs libsoxr

Measurements behind the `-Q` resampling backend choice. Benchmark program:
`tests/bench_iq_resample.c` (`make bench`) — it uses only the public
`iq_resample` API and is built once per backend, so both binaries measure
the exact production code. Host-only (no Airspy needed); only backends
whose library is installed are built. (An earlier stage-split profiling
program, `bench_resample.c`, was removed after its conclusions were folded
into "Where the CPU time goes" below.)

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

## Complete throughput table (both backends)

`make bench` output (max input kS/s, minimum 0.25 s per cell; block size
makes no measurable difference, shown for completeness):

**libsoxr backend**

| ratio | block | -Q 0 | -Q 1 | -Q 2 | -Q 3 |
|---|---|---|---|---|---|
| 6.000M→2.048M | 4096 | 94812 | 146816 | 169290 | 282968 |
| 6.000M→2.048M | 8192 | 95078 | 149757 | 171264 | 286043 |
| 6.000M→2.048M | 16384 | 95520 | 150375 | 172213 | 286220 |
| 4.096M→2.048M | 4096 | 157147 | 201200 | 226861 | 216796 |
| 4.096M→2.048M | 8192 | 158625 | 203889 | 230242 | 217628 |
| 4.096M→2.048M | 16384 | 160302 | 206885 | 231183 | 218497 |
| 3.000M→2.048M | 4096 | 56129 | 87425 | 97509 | 170323 |
| 3.000M→2.048M | 8192 | 56388 | 88349 | 99673 | 170587 |
| 3.000M→2.048M | 16384 | 56626 | 88345 | 99580 | 171831 |
| 2.048M→4.096M | 4096 | 72888 | 92962 | 98789 | 67100 |
| 2.048M→4.096M | 8192 | 73049 | 93800 | 99344 | 67077 |
| 2.048M→4.096M | 16384 | 73054 | 94097 | 99347 | 67131 |

**libsamplerate backend**

| ratio | block | -Q 0 | -Q 1 | -Q 2 | -Q 3 |
|---|---|---|---|---|---|
| 6.000M→2.048M | 4096 | 2256 | 7814 | 17648 | 300642 |
| 6.000M→2.048M | 8192 | 2256 | 7813 | 17609 | 301199 |
| 6.000M→2.048M | 16384 | 2235 | 7814 | 17648 | 302547 |
| 4.096M→2.048M | 4096 | 2492 | 7954 | 16691 | 261743 |
| 4.096M→2.048M | 8192 | 2510 | 7975 | 16689 | 262418 |
| 4.096M→2.048M | 16384 | 2513 | 7971 | 16706 | 262589 |
| 3.000M→2.048M | 4096 | 2185 | 7294 | 15789 | 192479 |
| 3.000M→2.048M | 8192 | 2188 | 7321 | 15733 | 192245 |
| 3.000M→2.048M | 16384 | 2200 | 7319 | 15720 | 192419 |
| 2.048M→4.096M | 4096 | 1205 | 3642 | 7330 | 74927 |
| 2.048M→4.096M | 8192 | 1205 | 3637 | 7328 | 74215 |
| 2.048M→4.096M | 16384 | 1205 | 3618 | 7331 | 74880 |

Reading notes:

- **-Q 0 is the problem case on libsamplerate** (1.2–2.5 MS/s input) and a
  non-issue on soxr (56–160 MS/s input; even the slowest cell has >9×
  headroom over the 6 MS/s requirement).
- **soxr QQ (-Q 3) is not uniformly the fastest**: it wins at the worst
  decimation ratio (283 MS/s at 0.341) but is *slower* than LQ at ratio
  0.5 (217 vs 227 MS/s) and much slower when upsampling (67 vs 99 MS/s at
  ratio 2) — soxr's QQ is cubic interpolation, whose per-output cost grows
  with the interpolation factor. On the libsamplerate backend, LINEAR
  (-Q 3) is the fastest option at every ratio, as expected for a Pi-viable
  fallback.
- **libsamplerate upsampling is slow at every SINC quality** (1.2–7.3 MS/s
  input for 2.048M→4.096M). A client asking 4.096M from a 2.048M hardware
  rate would drop out on -Q 0..2 there; the soxr backend handles it easily.
- Ratio 0.683 (3.000M→2.048M) is the slowest soxr decimation cell for -Q 0
  (56 MS/s) — still 9× the requirement.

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

The benchmark resamples the same sine wave through each backend (steady
state, filter startup discarded) and compares band powers with a full
non-decimated DFT (Hann-windowed — with a rectangular window, leakage
skirts from the tone dominate noise-floor bands within a few kHz of it;
an early version of the benchmark measured this and produced a bogus
"soxr worse" result).

Across backends (6M→2.048M, 100 kHz tone; and 4.096M→2.048M, 500 kHz
tone): signal power ratios 1.007 and 1.036, near-Nyquist residuals
−76 to −79 dB, mid-band floors −66 to −73 dB — identical within
measurement precision.

Across `-Q` levels on the production module (6M→2.048M, 100 kHz tone):

| backend | signal power spread over -Q 0..3 | near-Nyquist | mid-band floor |
|---|---|---|---|
| libsoxr | ±0.25 dB | −71 to −84 dB | −70 to −73 dB |
| libsamplerate | ±0.01 dB | −72 to −84 dB | −70 to −73 dB |

Signal amplitudes agree within a few percent everywhere (the remainder is
the different filter passband/rolloff tradeoffs), and residual/noise floors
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