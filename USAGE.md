# Usage

Details on running the server and what the options and caveats mean.
Build instructions are in the [README](README.md); for the list of
changes per version see [CHANGELOG.md](CHANGELOG.md).

## Command-line options

	 Usage: [-a listen address]
	        [-p listen port (default: 1234)]
	        [-f frequency to tune to [Hz]]
	        [-g gain (default: 0 for auto)]
	        [-s samplerate in Hz ]
	        [-n max number of linked list buffer to keep ]
	        [-T enable bias-T ]
	        [-P ppm_error (default: 0) ]
	        [-W sample width 0=4bit, 1=8bit, 2=16bit (default: 1)]
	        [-A use alternate identity Airspy in protocol header (default: RTL-SDR)]
	        [-r release the device when no clients are connected (reopen on each client) ]
	        [-Q resampling quality 0=best, 1=high, 2=low, 3=fastest (enables resampling; -s becomes optional) ]
	        [-v Verbose (repeat for debug traces: -v -v) ]

Defaults: listens on 127.0.0.1:1234, tunes to 100 MHz, AGC on, 8-bit
output. A second "control port" (port + 1) is used for periodic
register reads (QIRX and similar).

`-b`, `-d`, and `-D` are not supported and print a message if given.
(rtl_tcp's `-D` means direct sampling, which libairspy does not offer
for the R820T.)

## Sample rates

Each Airspy model supports only a handful of hardware sample rates
(e.g. the Airspy Mini offers 3 MSPS and 6 MSPS, plus an undocumented
4096 kS/s). At startup the server tunes the device to the first
supported rate; the actual startup rate is device-dependent and shown
in the verbose log.

**Without `-Q`:** a client that requests a rate the device does not
support natively is told so, and the device keeps streaming at its
current rate. Use `-s` to pin a hardware rate, or use `-Q`.

**With `-Q`:** the server resamples on the fly so clients can request
any standard rtl-sdr rate (e.g. 2048000, 250000). Quality: `0` best,
`1` high, `2` low, `3` fastest; the resampling backend (libsoxr or
libsamplerate) is auto-detected at build time — see
[tests/PERFORMANCE.md](tests/PERFORMANCE.md) for benchmarks and the
quality mapping.

- If `-s` is **not** given, the hardware rate is picked per client
  request: the smallest supported rate that is >= the client rate and
  forms a "round" ratio with it (small numerator/denominator, e.g. 2/1
  or 3/2). For the Airspy Mini's rates, a client asking 2048000 gets
  hardware 4096000 (2/1, the undocumented rate), 2000000 gets 3000000
  (3/2), 4000000 gets 6000000 (3/2). If the client rate is above every
  hardware rate, an error is printed and the previous setting keeps
  streaming.
- If `-s` **is** given, that hardware rate is always used and the
  program upsamples or downsamples to the client rate as needed;
  upsampling emits a warning, since it cannot create information the
  radio never sampled.

## Gain control

`-g` takes gain in dB (decimal allowed): `-g 0` enables AGC (the rtl_tcp
convention and the default), any nonzero value sets manual gain at
startup.

Clients control gain the rtl_tcp way: gain mode (AGC on/off), absolute
gain, and gain-by-index. Airspy gain is exposed as 22 linearity preset
steps (0..21, reported in the dongle info header), which is the
monotonic single-knob view of the LNA/mixer/VGA chain. The steps are
not uniform in dB, so absolute-gain requests are mapped to the nearest
index (approximate); the chosen index is logged with `-v`. Out-of-range
indices from clients are clamped.

## Release mode (`-r`)

The device is opened at startup only to read out the supported sample
rates, then released. It is (re)opened and configured when a client
connects, and released again when that client disconnects (the server
serves one client at a time). While the device is released,
control-port clients (port + 1) are rejected and disconnected. Use
this if another program (or a USB hub / power management) needs
exclusive access to the Airspy while the server idles.

## Wire format

The server speaks the rtl_tcp protocol. IQ data is interleaved I/Q in
the width selected with `-W`:

- `1` (default): 8-bit **unsigned**, 128 (0x80) is mid-scale — the
  standard rtl_tcp format. Tools that parse this as signed int8 will
  read near-silence as full scale.
- `2`: 16-bit signed little-endian, and `0`: 4-bit, one byte per I/Q
  pair (I in the low nibble, Q in the high nibble) — these are
  extensions from the softsyst/QIRX port, not standard rtl_tcp. The
  selected width is also reported in the dongle info header (byte 7),
  which is how QIRX clients know which format to expect.

Not implemented (rejected or no-op, matching rtl-sdr where applicable):
direct sampling, AGC mode (the RTL2832U device-level AGC has no Airspy
equivalent), tuner XTAL selection.

## Testing

`make test` (unit tests, no device required) and
`make test-integration` (live-server scripts, requires a connected
Airspy). See [tests/README.md](tests/README.md) for details.