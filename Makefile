# Resampling backend for iq_resample.c, auto-detected via pkg-config:
# libsoxr is preferred when available, otherwise libsamplerate, and when
# neither is installed resampling is compiled out (-Q reports an error).
# Override with e.g. `make BACKEND=samplerate` or `BACKEND=none`.
# See tests/PERFORMANCE.md for the measurements behind the preference.
# NOTE: object files don't track the backend flag - run `make clean`
# before switching BACKEND.
BACKEND ?= auto
HAVE_SOXR := $(shell pkg-config --exists soxr && echo yes)
HAVE_LSR := $(shell pkg-config --exists samplerate && echo yes)
ifeq ($(BACKEND),auto)
override BACKEND := $(strip $(if $(filter yes,$(HAVE_SOXR)),soxr,\
	$(if $(filter yes,$(HAVE_LSR)),samplerate,none)))
endif
ifeq ($(BACKEND),soxr)
ifeq ($(HAVE_SOXR),)
$(error BACKEND=soxr requested but pkg-config does not find libsoxr \
(install libsoxr-dev, or use BACKEND=samplerate or BACKEND=none))
endif
BE_CFLAGS = -DRESAMPLE_SOXR `pkg-config --cflags soxr`
BE_LIBS = `pkg-config --libs soxr`
else ifeq ($(BACKEND),samplerate)
ifeq ($(HAVE_LSR),)
$(error BACKEND=samplerate requested but pkg-config does not find \
libsamplerate (install libsamplerate-dev, or use BACKEND=soxr or BACKEND=none))
endif
BE_CFLAGS = -DRESAMPLE_SAMPLERATE `pkg-config --cflags samplerate`
BE_LIBS = `pkg-config --libs samplerate`
else ifeq ($(BACKEND),none)
BE_CFLAGS = -DRESAMPLE_NONE
BE_LIBS =
else
$(error invalid BACKEND '$(BACKEND)' (use auto, soxr, samplerate or none))
endif

# Optional protocol extension: SET_FREQUENCYCORRECTION_PPM100 (command 0x4a,
# fine-grained frequency correction in ppm*100). Enabled by default; build
# with `make PPM100=0` to omit it. The macro value itself lives in
# airspy_tcp.h (#if PPM100 -> #define ... 0x4a). NOTE: object files don't
# track this flag - run `make clean` before switching.
PPM100 ?= 1
ifeq ($(PPM100),1)
PPM100_CFLAGS = -DPPM100=1
else ifeq ($(PPM100),0)
PPM100_CFLAGS =
else
$(error invalid PPM100 '$(PPM100)' (use 0 or 1))
endif

CFLAGS = -D_GNU_SOURCE -Wall -O2 -pthread  `pkg-config --cflags libairspy` $(BE_CFLAGS) $(PPM100_CFLAGS)
LDLIBS = -lm -pthread  `pkg-config --libs libairspy` $(BE_LIBS) -lusb-1.0

airspy_tcp:	airspy_tcp.o controlThreadAirspy.o rate_select.o iq_resample.o
	$(CC) $^ -o $@ $(LDLIBS)

# unit tests (host-only, no device needed); test the resampling backend
# selected by BACKEND, e.g. `make BACKEND=libsamplerate test`
ifeq ($(BACKEND),none)
test:	tests/test_pick_hw_rate
	./tests/test_pick_hw_rate
	@echo "note: test_iq_resample skipped (BACKEND=none)"
else
test:	tests/test_pick_hw_rate tests/test_iq_resample
	@echo "resampling backend: $(BACKEND)"
	./tests/test_pick_hw_rate
	./tests/test_iq_resample
endif

# Integration tests: exercise the live-device server behaviour — stalled-client
# recovery, signal handling, device release/reopen, the sample-rate matrix, and
# the control-port register reports. These require a connected Airspy (unlike
# `make test`, which is host-only). The binary is built first; the scripts run
# sequentially and make stops on the first failure. Run any one directly, e.g.
# ./tests/test_signal_handling.sh.
# Between suites: after several device open/close cycles the Airspy refuses
# airspy_open for ~1 s while still being enumerable (lsusb sees it). The gap
# lets the device settle so the next suite's server does not hit that window.
test-integration:	airspy_tcp
	./tests/test_stall_handling.sh
	sleep 3
	./tests/test_signal_handling.sh
	sleep 3
	./tests/test_release_mode.sh
	sleep 3
	./tests/test_rate_matrix.sh
	sleep 3
	./tests/test_control_client.sh
	sleep 3
	./tests/test_gain_handling.sh

tests/test_pick_hw_rate:	tests/test_pick_hw_rate.c rate_select.c rate_select.h
	$(CC) -Wall -O2 -o $@ $< rate_select.c

tests/test_iq_resample:	tests/test_iq_resample.c iq_resample.c iq_resample.h
	$(CC) -Wall -O2 -I. $(BE_CFLAGS) -o $@ $< iq_resample.c $(BE_LIBS) -lm

# Runtime spot-check of the libairspy struct ABI hack (tests/check_abi.c):
# verifies the libusb handle extracted via *((_int64*)dev + 1) is a real handle
# for the Airspy. Requires a connected Airspy; skips (passes) when none is.
tests/check_abi:	tests/check_abi.c
	$(CC) -Wall -O2 -o $@ $< `pkg-config --cflags libairspy` `pkg-config --libs libairspy` -lusb-1.0

check-abi:	tests/check_abi
	./tests/check_abi

# resampling benchmark: complete cross-backend table (host-only, no device
# needed). The module is single-backend per compilation unit, so the bench
# source is built once per backend and both binaries exercise the exact
# production iq_resample.c code. Only backends whose library is installed
# are built and run.
BENCH_BINS =
ifeq ($(HAVE_SOXR),yes)
BENCH_BINS += tests/bench_iq_resample_soxr
endif
ifeq ($(HAVE_LSR),yes)
BENCH_BINS += tests/bench_iq_resample_lsr
endif

bench: $(BENCH_BINS)
	@for b in $(BENCH_BINS); do ./$$b; echo; done

tests/bench_iq_resample_soxr: tests/bench_iq_resample.c iq_resample.c iq_resample.h
	$(CC) -Wall -O2 -I. -DRESAMPLE_SOXR `pkg-config --cflags soxr` -o $@ $< iq_resample.c `pkg-config --libs soxr` -lm

tests/bench_iq_resample_lsr: tests/bench_iq_resample.c iq_resample.c iq_resample.h
	$(CC) -Wall -O2 -I. -DRESAMPLE_SAMPLERATE `pkg-config --cflags samplerate` -o $@ $< iq_resample.c `pkg-config --libs samplerate` -lm

clean:
	@\rm -f *.o airspy_tcp tests/test_pick_hw_rate tests/test_iq_resample \
		tests/bench_iq_resample_soxr tests/bench_iq_resample_lsr tests/check_abi

.PHONY: test test-integration bench check-abi