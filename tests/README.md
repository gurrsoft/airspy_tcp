# Airspy TCP Test Scripts

## Integration tests

All integration tests require a connected Airspy device and the server binary built (`make`).

### test_gain_handling.sh

Tests the gain control implementation:
- **A**: Server starts with AGC enabled (`-g 0`) and data flows
- **B**: Server starts with manual gain (`-g 100` = 10 dB), verbose log shows linearity index
- **C**: `SET_GAIN_MODE` switches between AGC and manual modes
- **D**: `SET_TUNER_GAIN_BY_INDEX` clamps out-of-range indices (SDR++ sends up to 28, we clamp to 21)
- **E**: `SET_AGC_MODE` (0x08) is a no-op matching rtl-sdr behavior

Run individually:
```bash
./tests/test_gain_handling.sh
```

Or as part of the full integration suite:
```bash
make test-integration
```

### Other integration tests

- `test_stall_handling.sh` — stalled-client recovery
- `test_signal_handling.sh` — SIGTERM/SIGINT handling
- `test_release_mode.sh` — device release/reopen in `-r` mode
- `test_rate_matrix.sh` — sample rate switching and resampling
- `test_control_client.sh` — control-port register reports

All run sequentially in `make test-integration` with 3-second gaps between suites to let the device settle (the Airspy refuses `airspy_open` for ~1s after rapid open/close cycles).

## Measurement tools

### measure_gain_curve.py

Empirically measures the gain curve: captures the band at each linearity gain index (0..21) with AGC disabled, reports mean power in dBFS plus the clip fraction, checks monotonicity and dynamic range, saves JSON, and can render an ASCII FFT spectrum of the band (`--spectrum`) alongside the mean power for visual confirmation. Requires the server running and a connected Airspy.

Usage:
```bash
# Start the server
./airspy_tcp -v -p 1234 -f 433900000

# In another terminal, measure the gain curve with a spectrum snapshot
python3 tests/measure_gain_curve.py --port 1234 --freq 433900000 --spectrum

# Custom output file
python3 tests/measure_gain_curve.py --out tests/tmp/my_gain_curve.json
```

Options:
- `--host H` — server host (default: 127.0.0.1)
- `--port P` — server port (default: 1234)
- `--freq F` — center frequency in Hz (default: 100000000)
- `--rate R` — requested sample rate in Hz (default: 0 = keep the server's current rate)
- `--seconds S` — capture duration per gain index (default: 1.0)
- `--settle S` — read-and-discard window after each gain/rate change (default: 1.5)
- `--out FILE` — output JSON file (default: tests/tmp/gain_curve.json)
- `--spectrum` — render an ASCII FFT of the band at the final gain index, with the mean power printed next to it

Notes on interpreting the results:

- **Sample format**: the server's default 8-bit wire output is unsigned with 128 (0x80) as mid-scale — the rtl_tcp convention (see the `BitWidth == 1` branch of `enqueue_iq()`). The script parses bytes as uint8 and subtracts 128; reading them as signed int8 would invert the meaning of quiet data.
- **Band width**: the measured band equals the effective sample rate. `--rate 0` (the default) keeps the server's current rate. The server rejects rates the device does not support natively unless it runs with `-Q` (which resamples to any client rate); the script warns when the achieved rate deviates from `--rate` by more than 5%.
- **Fixed device floor**: at low gain the chain is nearly silent and the ADC output sits at a fixed internal floor (~-45 dBFS on the R2/Mini, identical across frequencies). The curve only rises where amplified noise exceeds that floor, so expect most of the dynamic range (~7-8 dB on a quiet band) in the upper indices. A monotonic curve with 0% clip is a pass.
- **Saturation**: indices with >5% clipped samples are flagged `SATURATED` — a strong signal is dominating the band and those readings reflect the signal, not the noise floor. Pick a quieter frequency or narrow the band.
- **Transient interference**: a total dynamic range below 2 dB triggers a warning — usually a temporary broadband emitter pinning the floor at every gain (seen once at 433.9 MHz, gone minutes later). Re-run or move frequency.

### rtlsdr_client.py

Minimal rtl-tcp protocol client for basic connectivity tests. Sets frequency and sample rate, captures IQ data, reports throughput.

Usage:
```bash
python3 tests/rtlsdr_client.py --port 1234 --rate 2048000 --seconds 1 --quiet
```

## Unit tests

Host-only tests that don't require a device:
- `test_pick_hw_rate` — hardware sample rate selection logic
- `test_iq_resample` — resampling backend (soxr or libsamplerate)

Run with:
```bash
make test
```

## Benchmarking

### bench_iq_resample

Cross-backend resampling performance comparison. Builds and runs benchmarks for all installed backends (soxr, libsamplerate).

Usage:
```bash
make bench
```

Requires no device; measures pure resampling performance.