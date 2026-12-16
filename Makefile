CFLAGS = -D_GNU_SOURCE -Wall -O2 -pthread  `pkg-config --cflags libairspy` `pkg-config --cflags samplerate`
LDLIBS = -lm -pthread  `pkg-config --libs libairspy` `pkg-config --libs samplerate` -lusb-1.0

airspy_tcp:	airspy_tcp.o controlThreadAirspy.o rate_select.o
	$(CC) $^ -o $@ $(LDLIBS)

clean:
	@\rm -f *.o airspy_tcp