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

CFLAGS = -D_GNU_SOURCE -Wall -O2 -pthread  `pkg-config --cflags libairspy` $(BE_CFLAGS)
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

tests/test_pick_hw_rate:	tests/test_pick_hw_rate.c rate_select.c rate_select.h
	$(CC) -Wall -O2 -o $@ $< rate_select.c

tests/test_iq_resample:	tests/test_iq_resample.c iq_resample.c iq_resample.h
	$(CC) -Wall -O2 -I. $(BE_CFLAGS) -o $@ $< iq_resample.c $(BE_LIBS) -lm

# resampling CPU benchmark (host-only, no device needed)
bench:	tests/bench_resample

tests/bench_resample:	tests/bench_resample.c
	$(CC) -Wall -O2 -o $@ $< `pkg-config --cflags samplerate` `pkg-config --libs samplerate` -lm

# soxr vs libsamplerate benchmark (host-only, no device needed)
bench-soxr:	tests/bench_soxr

tests/bench_soxr:	tests/bench_soxr.c
	$(CC) -Wall -O2 -o $@ $< `pkg-config --cflags soxr` `pkg-config --libs soxr` `pkg-config --cflags samplerate` `pkg-config --libs samplerate` -lm

clean:
	@\rm -f *.o airspy_tcp tests/test_pick_hw_rate tests/test_iq_resample \
		tests/bench_resample tests/bench_soxr

.PHONY: test bench bench-soxr