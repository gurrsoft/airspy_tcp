CFLAGS = -D_GNU_SOURCE -Wall -O2 -pthread  `pkg-config --cflags libairspy` `pkg-config --cflags samplerate`
LDLIBS = -lm -pthread  `pkg-config --libs libairspy` `pkg-config --libs samplerate` -lusb-1.0

airspy_tcp:	airspy_tcp.o controlThreadAirspy.o rate_select.o
	$(CC) $^ -o $@ $(LDLIBS)

# unit tests (host-only, no device needed)
test:	tests/test_pick_hw_rate

tests/test_pick_hw_rate:	tests/test_pick_hw_rate.c rate_select.c rate_select.h
	$(CC) -Wall -O2 -o $@ $< rate_select.c

clean:
	@\rm -f *.o airspy_tcp tests/test_pick_hw_rate

.PHONY: test