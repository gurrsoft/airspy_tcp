CFLAGS = -D_GNU_SOURCE -Wall -O2 -pthread  `pkg-config --cflags libairspy`
LDLIBS = -lm -pthread  `pkg-config --libs libairspy` -lusb-1.0

airspy_tcp:	airspy_tcp.o controlThreadAirspy.o
	$(CC) $^ -o $@ $(LDLIBS)

clean:
	@\rm -f *.o airspy_tcp
