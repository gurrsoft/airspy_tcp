#!/usr/bin/env python3
"""Minimal rtl-tcp protocol client for testing airspy_tcp.

Usage:
  rtlsdr_client.py [--host H] [--port P] [--freq F] [--rate R]
                   [--seconds S] [--out FILE] [--quiet]

Connects, sends SET_FREQUENCY (0x01) and SET_SAMPLE_RATE (0x02), then
captures IQ data to a file. IQ is int8 interleaved (rtl-tcp wire format).
"""
import argparse
import socket
import struct
import sys
import time

SET_FREQUENCY = 0x01
SET_SAMPLE_RATE = 0x02


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=1234)
    ap.add_argument("--freq", type=int, default=100_000_000)
    ap.add_argument("--rate", type=int, default=2_048_000)
    ap.add_argument("--seconds", type=float, default=2.0)
    ap.add_argument("--settle", type=float, default=1.0,
                    help="seconds to read-and-discard after SET_SAMPLE_RATE "
                         "before measuring, so the server's rate switch and "
                         "resampler startup flush are not counted")
    ap.add_argument("--out", default=None)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    s = socket.create_connection((args.host, args.port), timeout=5)
    s.settimeout(5)

    def log(msg):
        if not args.quiet:
            print(msg, file=sys.stderr)

    # rtl-tcp wire format: 1-byte opcode + 4-byte big-endian param = 5 bytes
    s.sendall(struct.pack(">BI", SET_FREQUENCY, args.freq))
    log(f"sent SET_FREQUENCY {args.freq}")

    # SET_SAMPLE_RATE
    s.sendall(struct.pack(">BI", SET_SAMPLE_RATE, args.rate))
    log(f"sent SET_SAMPLE_RATE {args.rate}")

    # Read-and-discard for the settle window: the server's rate switch and
    # the resampler's startup flush are consumed but not counted. A plain
    # sleep would let the server buffer a backlog (llbuf_num transfers) that
    # the measurement then counts, inflating the measured rate.
    if args.settle > 0:
        log(f"draining {args.settle:.2f}s after rate switch (not measured)")
        drain_end = time.time() + args.settle
        while time.time() < drain_end:
            try:
                buf = s.recv(65536)
            except (socket.timeout, BrokenPipeError):
                break
            if not buf:
                break

    # read some data
    out = args.out
    f = open(out, "wb") if out else None
    total = 0
    t0 = time.time()
    deadline = t0 + args.seconds
    chunks = 0
    try:
        while time.time() < deadline:
            buf = s.recv(65536)
            if not buf:
                log("server closed connection")
                break
            total += len(buf)
            chunks += 1
            if f:
                f.write(buf)
    except socket.timeout:
        log("recv timeout (no data?)")
    except BrokenPipeError:
        log("server died")
    finally:
        if f:
            f.close()
        s.close()

    dt = time.time() - t0
    # int8 IQ: 2 bytes per complex sample
    samples = total / 2
    log(f"received {total} bytes ({chunks} chunks) in {dt:.2f}s "
        f"= {samples/dt/1000:.1f} kS/s (requested {args.rate/1000:.1f} kS/s)")
    if out:
        log(f"wrote {out}")

    # sanity: rate should be within 5% of requested
    if samples / dt > 0 and abs(samples / dt - args.rate) / args.rate > 0.05:
        log("WARNING: measured rate deviates >5% from requested")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())