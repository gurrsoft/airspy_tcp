# Resampling backend for iq_resample.c: libsamplerate (default) or libsoxr.
# See tests/PERFORMANCE.md for the measurements behind the choice.
# NOTE: object files don't track the backend flag - run `make clean`
# before switching BACKEND.
BACKEND ?= samplerate
ifeq ($(BACKEND),soxr)
BE_CFLAGS = -DRESAMPLE_SOXR `pkg-config --cflags soxr`
BE_LIBS = `pkg-config --libs soxr`
else
BE_CFLAGS = `pkg-config --cflags samplerate`
BE_LIBS = `pkg-config --libs samplerate`
endif

CFLAGS = -D_GNU_SOURCE -Wall -O2 -pthread  `pkg-config --cflags libairspy` $(BE_CFLAGS)
LDLIBS = -lm -pthread  `pkg-config --libs libairspy` $(BE_LIBS) -lusb-1.0

airspy_tcp:	airspy_tcp.o controlThreadAirspy.o rate_select.o iq_resample.o
	$(CC) $^ -o $@ $(LDLIBS)

# unit tests (host-only, no device needed); test the resampling backend
# selected by BACKEND, e.g. `make BACKEND=soxr test`
test:	tests/test_pick_hw_rate tests/test_iq_resample
	./tests/test_pick_hw_rate
	./tests/test_iq_resample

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