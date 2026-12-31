# airspy_tcp
## a rtl-tcp compatible, IQ server for airspy SDR

Use this if you have an Airspy and your SDR program supports neither
Airspy nor SpyServer: it serves I/Q data over the rtl_tcp protocol,
which most SDR programs speak.

### Features

- **rtl_tcp protocol compatible** — works with rtl_tcp clients.
- **Resampling*** — capable of serving client-requested sample rates
  even if the Airspy hardware does not support them (see
  [USAGE.md](USAGE.md)).
- **Gain control** — AGC and manual gain, rtl_tcp compatible.
- **Sample formats** — 8-bit (the rtl_tcp standard), plus 16-bit and
  4-bit modes from the QIRX lineage (untested).
- **Release mode** — the device is released while no client is
  connected, so other programs can use it.

### Building

On Debian-ish distros, ensure the required libraries are installed:

	sudo apt update
	sudo apt install -y libairspy-dev libusb-1.0-0-dev libsoxr-dev

Clone the repository and compile it:

	git clone -b master https://github.com/gurrsoft/airspy_tcp.git
	cd airspy_tcp
	make

If all worked out you should see the compiled binary `airspy_tcp` in
the directory. Copy or move it to your preferred location, then start
using it.

### Compiling on Windows
<p>Sorry, while I tried to preserve all the code bits softsyst/QIRX has written for Windows support (and QIRX support generally), none of these are tested. 
I am also not set up to do Windows builds.</p>

### Documentation

- [USAGE.md](USAGE.md) — detailed usage information.
- [CHANGELOG.md](CHANGELOG.md) — changelog.
- [tests/README.md](tests/README.md) — testing documentation.

### Original readme notes (pre- 0.15/2026-08-30)
airspy_tcp is a direct port of [rtl_tcp](https://github.com/osmocom/rtl-sdr) for the [airspy](https://airspy.com/).

As the rtl_tcp protocol is only 8 bits IQ, man will loose the major advantage of an airspy : its 12bits DAC, but :

1. It will work with any rtl_tcp capable frontend (Well I hope, see below)
2. As it's opensource, you could compile it on any Linux (and perhaps other UNIXes) server

Notes :
 - I try it with gqrx and sdrangelove frontend only. Other tests are welcome.
 - The rtl_tcp frontend client must set one of the only two sample frequencies that the airspy supports. Others sample frequencies are not supported.
 - It must work with airspy mini too, but not tested.