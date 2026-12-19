# airspy_tcp
## a rtl-tcp compatible, IQ server for airspy SDR

### Version 0.16 (2026-12-19)

#### `-Q` resampling quality levels

Airspy devices support only a handful of hardware sample rates each (the Airspy Mini, for instance, offers 3 MSPS and 6 MSPS; other models have different sets). With `-Q <quality>` the server resamples the SDR data on the fly so clients can request any "standard" rtl-sdr sample rate, e.g. 2048000 or 250000. Quality: `0` best, `1` high, `2` low, `3` fastest. Using `-Q` implicitly enables resampling.

The resampling backend is auto-detected at build time via pkg-config: [libsoxr](https://libsoxr.org/) is preferred (much faster at high quality levels), with [libsamplerate](https://libsamplerate.github.io/libsamplerate/) as fallback. If neither library is installed, resampling is compiled out and `-Q` reports an error at startup. Force a specific backend with `make BACKEND=soxr|samplerate|none`. See [tests/PERFORMANCE.md](tests/PERFORMANCE.md) for detailed benchmarks and the quality mapping table.

- If `-s` is **not** given, the program picks the hardware rate per client request: the smallest supported rate that is >= the client rate and forms a "round" ratio with it (small numerator/denominator, e.g. 2/1 or 3/2). For the Airspy Mini's rates, a client asking 2048000 gets hardware 4096000 (2/1, the undocumented rate), 2000000 gets 3000000 (3/2), 4000000 gets 6000000 (3/2). If the client rate is above every hardware rate, an error is printed and the previous setting keeps streaming.
- If `-s` **is** given, that hardware rate is always used and the program upsamples or downsamples to the client rate as needed; upsampling emits a warning, since it cannot create information the radio never sampled.

#### Layered `-v` verbosity

`-v` for verbose output, `-v -v` (or `-vv`) for debug traces such as individual protocol commands.

#### `-r` release mode

The device is opened at startup only to read out the supported sample rates, then released. It is (re)opened and configured when the first client
connects, and released again when the last client disconnects. While the device is released, control-port clients (port + 1) are rejected and 
disconnected. Use this if another program (or a USB hub/ power management) needs exclusive access to the Airspy while the server idles.

### Version 0.15 (2026-08-30)

Backporting improvements from https://github.com/softsyst/sdr_tcpip (by gurrsoft).

### Compiling on Debian-ish distros
Ensure required libraries are installed:

	sudo apt update
	sudo apt install -y libairspy-dev libusb-1.0-0-dev libsoxr-dev

You may need `pthread` as well. You probably want to install `airspy` package as well.

Clone the repository and compile it:

	git clone ...
	cd airspy_tcp
	make

If all worked out you should see the compiled binary `airspy_tcp` in the directory. Copy or move it to your preferred location, then start using it.

### Compiling on Windows
<p>Sorry, while I tried to preserve all the code bits softsyst/QIRX has written for Windows support (and QIRX support generally), none of these are tested. 
I am also not set up to do Windows builds.</p>

### Testing

`make test` runs the host-only unit tests (hardware rate selection and the
resampling backend); no device is required.

`make test-integration` runs the integration scripts under `tests/`, which
exercise the live server: stalled-client recovery, signal handling, device
release/reopen, and the sample-rate matrix. These require a connected Airspy
and run sequentially, stopping on the first failure. The binary is built first.
Any single script can also be run directly, e.g. `./tests/test_signal_handling.sh`.

### Original readme notes
airspy_tcp is a direct port of [rtl_tcp](https://github.com/osmocom/rtl-sdr) for the [airspy](https://airspy.com/).

As the rtl_tcp protocol is only 8 bits IQ, man will loose the major advantage of an airspy : its 12bits DAC, but :

1. It will work with any rtl_tcp capable frontend (Well I hope, see below)
2. As it's opensource, you could compile it on any Linux (and perhaps other UNIXes) server

Notes :
 - I try it with gqrx and sdrangelove frontend only. Other tests are welcome.
 - The rtl_tcp frontend client must set one of the only two sample frequencies that the airspy supports. Others sample frequencies are not supported.
 - It must work with airspy mini too, but not tested.
