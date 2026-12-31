#!/usr/bin/env python3
"""Measure the Airspy gain curve empirically.

Connects to airspy_tcp, disables AGC, and measures the signal power at each
linearity gain index (0..21). Outputs a table, saves results to JSON, and
optionally renders an ASCII spectrum of the captured band.

Usage:
  measure_gain_curve.py [--host H] [--port P] [--freq F] [--rate R]
                        [--seconds S] [--settle S] [--out FILE] [--spectrum]

Power is reported in dBFS (dB relative to full scale, 0 dBFS = all samples
at max amplitude). With increasing gain the noise floor should rise, so the
power table should trend upward with the index -- unless a strong signal
dominates the band, in which case the clip fraction column shows saturation
and the measurement is not meaningful (find a quieter frequency, or narrow
the band with a lower --rate). The band width equals the effective sample
rate: --rate 0 (the default) keeps the server's current rate; rates the
device does not support natively are rejected by the server unless it runs
with -Q, which resamples to any client rate.

Sample format: the server's default 8-bit output is unsigned with 128 (0x80)
as mid-scale (the rtl_tcp convention -- see the BitWidth==1 branch of
enqueue_iq() in airspy_tcp.c). Bytes are parsed as uint8 and shifted by -128
before computing power; reading them as signed int8 inverts the meaning of
quiet data (0x7F/0x80 near-silence would read as full scale).

--spectrum captures one extra second at the final gain index and renders an
ASCII FFT of the band alongside the mean power, for visual confirmation that
the band is quiet and the gain is doing what the numbers say.
"""
import argparse
import json
import math
import os
import socket
import struct
import sys
import time

import numpy as np

SET_FREQUENCY = 0x01
SET_SAMPLE_RATE = 0x02
SET_GAIN_MODE = 0x03
SET_TUNER_GAIN_BY_INDEX = 0x0D

CLIP_LEVEL = 127  # samples at or beyond this deviation from mid-scale count as clipped


def to_samples(iq):
    """Interleaved IQ bytes -> signed float samples.

    The server's 8-bit wire format is unsigned with 128 as mid-scale (rtl_tcp
    convention), so subtract 128 to get values in [-128, 127].
    """
    a = np.frombuffer(iq, dtype=np.uint8).astype(np.float64)
    return a - 128.0


def compute_power_and_clip(iq):
    """Mean power (dBFS) and clip fraction of interleaved IQ bytes."""
    if len(iq) < 2:
        return -100.0, 0.0
    a = to_samples(iq)
    n = len(a) // 2
    i_val, q_val = a[0:2 * n:2], a[1:2 * n:2]
    mean_power = float(np.mean(i_val * i_val + q_val * q_val) / 2.0)
    power_db = 10.0 * math.log10(max(mean_power, 1e-12) / (128.0 * 128.0))
    clip_frac = float(np.mean((np.abs(i_val) >= CLIP_LEVEL) | (np.abs(q_val) >= CLIP_LEVEL)))
    return power_db, clip_frac


def ascii_spectrum(iq, width=78, height=18):
    """Render an ASCII FFT of interleaved IQ bytes. Returns list of text lines."""
    a = to_samples(iq).astype(np.float32)
    n = len(a) // 2
    sig = a[0:2 * n:2] + 1j * a[1:2 * n:2]
    nfft = 2048
    nseg = max(1, len(sig) // nfft)
    win = np.hanning(nfft).astype(np.float32)
    psd = np.zeros(nfft // 2 + 1, dtype=np.float64)
    for i in range(nseg):
        seg = sig[i * nfft:(i + 1) * nfft] * win
        spec = np.fft.fft(seg)
        psd += np.abs(spec[:nfft // 2 + 1]) ** 2
    psd = 10.0 * np.log10(psd / nseg + 1e-30)

    # average bins down to `width` columns (max per column keeps peaks visible)
    edges = np.linspace(0, len(psd), width + 1).astype(int)
    cols = np.array([psd[edges[i]:max(edges[i + 1], edges[i] + 1)].max() for i in range(width)])
    lo, hi = float(psd.min()), float(psd.max())
    if hi - lo < 6.0:  # avoid a degenerate axis on a flat band
        mid = (hi + lo) / 2.0
        lo, hi = mid - 3.0, mid + 3.0
    ramp = " .:-=+*#%@"
    # Column bar heights: 0 (nothing) .. height-1 (top row). Cells below a
    # column's height get filled; the ramp character varies with fill level
    # so peaks stand out against the floor.
    heights = np.clip((cols - lo) / max(hi - lo, 1e-9) * (height - 1), 0, height - 1)
    lines = []
    for row in range(height - 1, -1, -1):
        line = ""
        for col in range(width):
            if row < heights[col]:
                fill = (row + 1) / max(heights[col], 1.0)  # 0 at bottom, 1 at peak
                line += ramp[min(int(fill * len(ramp)), len(ramp) - 1)]
            else:
                line += " "
        level = lo + (hi - lo) * row / (height - 1)
        lines.append(f"{level:7.1f} |{line}")
    lines.append("        +" + "-" * width)
    lines.append(f"         0 Hz{' ' * (width - 14)}full band ({len(sig)} samples, {nfft}-pt FFT)")
    return lines, lo, hi


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=1234)
    ap.add_argument("--freq", type=int, default=100_000_000)
    ap.add_argument("--rate", type=int, default=0,
                    help="requested sample rate in Hz (default 0 = keep the "
                         "server's current rate; unsupported rates are "
                         "rejected unless the server runs with -Q)")
    ap.add_argument("--seconds", type=float, default=1.0,
                    help="capture duration per gain index (default 1.0)")
    ap.add_argument("--settle", type=float, default=1.5,
                    help="read-and-discard window after each gain change (default 1.5)")
    ap.add_argument("--out", default="tests/tmp/gain_curve.json")
    ap.add_argument("--spectrum", action="store_true",
                    help="render an ASCII FFT spectrum at the final gain index")
    args = ap.parse_args()

    s = socket.create_connection((args.host, args.port), timeout=5)
    s.settimeout(5)

    def send_cmd(opcode, param):
        s.sendall(struct.pack(">BI", opcode, param))

    def drain(seconds):
        end = time.time() + seconds
        while time.time() < end:
            try:
                buf = s.recv(65536)
            except (socket.timeout, BrokenPipeError):
                break
            if not buf:
                break

    def capture(seconds):
        t0 = time.time()
        chunks = []
        deadline = t0 + seconds
        while time.time() < deadline:
            try:
                buf = s.recv(65536)
            except socket.timeout:
                break
            if not buf:
                break
            chunks.append(buf)
        dt = time.time() - t0
        return b"".join(chunks), dt

    # Configure frequency and sample rate
    send_cmd(SET_FREQUENCY, args.freq)
    if args.rate > 0:
        send_cmd(SET_SAMPLE_RATE, args.rate)
        print(f"Set freq={args.freq} Hz, rate={args.rate} Hz")
    else:
        print(f"Set freq={args.freq} Hz, keeping the server's current sample rate")
    drain(args.settle)

    # Verify the achieved rate: the server rejects rates the device does not
    # support natively (it keeps streaming at the old rate), so compare what
    # actually arrives against what was asked for.
    if args.rate > 0:
        probe, probe_dt = capture(0.3)
        ksps = len(probe) / 2 / probe_dt / 1000.0 if probe_dt > 0 else 0.0
        if abs(ksps * 1000.0 - args.rate) > 0.05 * args.rate:
            print(f"WARNING: requested {args.rate} Hz but measured {ksps:.1f} kS/s "
                  f"-- the server rejected the rate (unsupported without -Q?); "
                  f"the band measured below is the server's current rate")

    # Disable AGC (mode 1 = manual)
    send_cmd(SET_GAIN_MODE, 1)
    print("Disabled AGC (manual gain mode)")
    drain(args.settle)

    results = []
    print(f"\nMeasuring gain curve ({args.seconds:.1f}s per index):")
    print(f"{'Index':>5} {'Power (dBFS)':>13} {'Clip %':>7} {'kS/s':>8}  Notes")
    print("-" * 60)

    last_iq = b""
    for idx in range(22):  # 0..21
        send_cmd(SET_TUNER_GAIN_BY_INDEX, idx)
        drain(args.settle)

        iq_data, dt = capture(args.seconds)
        last_iq = iq_data
        power_db, clip_frac = compute_power_and_clip(iq_data)
        ksps = len(iq_data) / 2 / dt / 1000.0 if dt > 0 else 0.0

        notes = []
        if len(iq_data) < 1000:
            notes.append("WARNING: low data")
        if clip_frac > 0.05:
            notes.append("SATURATED")
        results.append({
            "index": idx,
            "power_db": power_db,
            "clip_frac": clip_frac,
            "bytes_received": len(iq_data),
            "duration_s": dt,
            "kS/s": ksps,
        })
        print(f"{idx:>5} {power_db:>13.2f} {clip_frac * 100:>6.1f}% {ksps:>8.1f}  {' '.join(notes)}")

    s.close()

    # Analyze: direction-agnostic monotonicity and dynamic range
    print("\nAnalysis:")
    powers = [r["power_db"] for r in results]
    # Use medians of the first/last 3 indices so a single saturated or
    # anomalous point does not decide the direction.
    head = sorted(powers[:3])[1]
    tail = sorted(powers[-3:])[1]
    direction = "rising" if tail > head else "falling"
    print(f"  Power {direction} with index (idx0 median {head:.2f} dBFS -> idx21 median {tail:.2f} dBFS)")

    monotonic = True
    step = 1.0 if tail > head else -1.0
    for i in range(1, len(results)):
        if step * (results[i]["power_db"] - results[i - 1]["power_db"]) < -1.0:
            monotonic = False
            print(f"  WARNING: power moved against the trend by more than 1 dB "
                  f"between index {results[i - 1]['index']} and {results[i]['index']}")
    if monotonic:
        print("  Curve is monotonic in the dominant direction (1 dB tolerance)")

    total_range = max(powers) - min(powers)
    print(f"  Total dynamic range: {total_range:.2f} dB")
    if total_range < 2.0:
        print("  WARNING: dynamic range below 2 dB is anomalous -- the band may have "
              "been temporarily overloaded (transient interference) or the device left "
              "in a bad state; re-run, or try another frequency")

    sat_indices = [r["index"] for r in results if r["clip_frac"] > 0.05]
    if sat_indices:
        print(f"  NOTE: saturated at indices {sat_indices} (>5% clipped samples); "
              f"power readings there reflect the dominant signal, not the noise floor")

    if args.spectrum and last_iq:
        lines, lo, hi = ascii_spectrum(last_iq)
        p, c = compute_power_and_clip(last_iq)
        print(f"\nASCII spectrum at final gain index (mean power {p:.2f} dBFS, clip {c * 100:.1f}%):")
        for line in lines:
            print(line)

    # Save results
    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w") as f:
        json.dump({
            "config": {
                "freq": args.freq,
                "rate": args.rate,
                "seconds_per_index": args.seconds,
                "settle_time": args.settle,
            },
            "results": results,
            "analysis": {
                "monotonic": monotonic,
                "direction": direction,
                "dynamic_range_db": total_range,
                "saturated_indices": sat_indices,
            },
        }, f, indent=2)
    print(f"\nResults saved to {args.out}")

    return 0


if __name__ == "__main__":
    sys.exit(main())