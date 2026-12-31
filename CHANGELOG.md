# Changelog

All notable changes to this project are documented here.
The format is based on [Keep a Changelog](https://keepachangelog.com/).

## [0.17] - 2026-12-31

### Added

- Gain setting and AGC control now work, compatible with rtl_tcp:
  startup gain (`-g`), and the rtl_tcp gain commands from clients such
  as SDR++. The dongle info reports the correct number of gain steps.
- Gain-curve measurement tooling and a gain-control test suite.

### Changed

- Unsupported sample rates are now rejected explicitly (the device
  keeps its current rate) instead of being silently remapped. With
  `-Q`, any client rate is handled by rate selection and resampling.
- Revamped and split documentation: README split to `USAGE.md` and
  `CHANGELOG.md`; added `AGENT.md`.

### Fixed

- Stability and robustness improvements and bugfixes from a
  full-codebase review.

### Removed

- The silent 2048000 → 4096000 sample-rate remapping (see Changed).
- The `-D` (digital shift) option: never implemented.

## [0.16] - 2026-12-18

### Added

- `-Q <quality>` resampling mode: clients can request any standard
  rtl-sdr sample rate while the device runs at one of its native
  hardware rates (quality 0 = best to 3 = fastest).
- `-r` release mode: the device is released while no client is
  connected and reopened on demand.
- Layered `-v` verbosity (`-vv` for debug traces).
- Unit and integration test suites and resampling benchmarks.

### Changed

- Automatic gain control is disabled again: enabling it in 0.15
  produced bad reception.

## [0.15] - 2026-08-30

Backport of improvements from [softsyst/sdr_tcpip](https://github.com/softsyst/sdr_tcpip),
making the code build and run cleanly on Linux:

- Protocol header adjusted to match what RTL-SDR clients expect, with
  a new `-A` flag to report "Airspy" identity instead.
- Default sample format changed to 8-bit.
- The sample rate is no longer forced to 4096000 at startup.
- Code converted to clean C for Linux; Windows support preserved.

## Pre-history (up to 2018)

A port of [rtl_tcp](https://github.com/osmocom/rtl-sdr) for Airspy
devices, started by Thierry Leconte.