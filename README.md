# airspy_tcp
## a rtl-tcp compatible, IQ server for airspy SDR

### 2026-12-16
New feature: `-r` release mode

The device is opened at startup only to read out the supported sample rates, then released. It is (re)opened and configured when the first client
connects, and released again when the last client disconnects. While the device is released, control-port clients (port + 1) are rejected and 
disconnected. Use this if another program (or a USB hub/ power management) needs exclusive access to the Airspy while the server idles.

### 2026-08-30
Backporting improvements from https://github.com/softsyst/sdr_tcpip (by gurrsoft).

### Compiling on Debian-ish distros
Ensure required libraries are installed:

	sudo apt update
	sudo apt install -y libairspy-dev libusb-1.0-0-dev

You may need `pthread` as well. You probably want to install `airspy` package as well.

Clone the repository and compile it:

	git clone ...
	cd airspy_tcp
	make

If all worked out you should see the compiled binary `airspy_tcp` in the directory. Copy or move it to your preferred location, then start using it.

### Compiling on Windows
<p>Sorry, while I tried to preserve all the code bits softsyst/QIRX has written for Windows support (and QIRX support generally), none of these are tested. 
I am also not set up to do Windows builds.</p>

### Original readme notes
airspy_tcp is a direct port of [rtl_tcp](https://github.com/osmocom/rtl-sdr) for the [airspy](https://airspy.com/).

As the rtl_tcp protocol is only 8 bits IQ, man will loose the major advantage of an airspy : its 12bits DAC, but :

1. It will work with any rtl_tcp capable frontend (Well I hope, see below)
2. As it's opensource, you could compile it on any Linux (and perhaps other UNIXes) server

Notes :
 - I try it with gqrx and sdrangelove frontend only. Other tests are welcome.
 - The rtl_tcp frontend client must set one of the only two sample frequencies that the airspy supports. Others sample frequencies are not supported.
 - It must work with airspy mini too, but not tested.
