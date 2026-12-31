/*
 * Copyright (C) 2012 by Steve Markgraf <steve@steve-m.de>
 * Copyright (C) 2012-2013 by Hoernchen <la@tfc-server.de>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * Airspy port :
 * Copyright (C) 2018 by Thierry Leconte http://www.github.com/TLeconte
 *
 * Modifications QIRX :
 * Copyright (C) 2019 by Clem Schmidt https://qirx.softsyst.com
 *
 * Further modifications and improvements :
 * Copyright (C) 2026 by https://github.com/gurrsoft
 *
 */

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <math.h>

#ifndef _WIN32
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <fcntl.h>
#else
#include <winsock2.h>
#include "getopt/getopt.h"
#define usleep(x) Sleep(x/1000)
#endif

#include <pthread.h>
#include <libusb.h>
//#include "convenience/convenience.h"

#include <libairspy/airspy.h>
#include "airspy_tcp.h"
#include "rate_select.h"
#include "iq_resample.h"
#include "version.h"

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")

typedef int socklen_t;

#else
#define closesocket close
#define SOCKADDR struct sockaddr
#define SOCKET int
#define SOCKET_ERROR -1
#endif

#ifdef _WIN32

/* Offset between 1/1/1601 and 1/1/1970 in 100 nanosec units */
#define _W32_FT_OFFSET (116444736000000000)

int gettimeofday(struct timeval *tp, void *tzp)
{
	union {
		unsigned __int64 ns100; /* Time since 1 Jan 1601, in 100ns units */
		FILETIME ft;
	} _now;

	if (tp) {
		GetSystemTimeAsFileTime(&_now.ft);
		tp->tv_usec = (long)((_now.ns100 / 10) % 1000000);
		tp->tv_sec = (long)((_now.ns100 - _W32_FT_OFFSET) / 10000000);
	}

	return 0;
}
#endif


#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
	bool	load_airspyFunctions(HINSTANCE Handle);

	extern pfn_airspy_lib_version airspy_lib_version;
	extern pfn_airspy_init		   airspy_init;
	extern pfn_airspy_exit		   airspy_exit;
	extern pfn_airspy_error_name	   airspy_error_name;
	extern pfn_airspy_open		   airspy_open;
	extern pfn_airspy_close	   airspy_close;
	extern pfn_airspy_get_samplerates airspy_get_samplerates;
	extern pfn_airspy_set_samplerate  airspy_set_samplerate;
	extern pfn_airspy_start_rx	   airspy_start_rx;
	extern pfn_airspy_stop_rx	   airspy_stop_rx;
	extern pfn_airspy_set_sample_type airspy_set_sample_type;
	extern pfn_airspy_set_freq	   airspy_set_freq;
	extern pfn_airspy_set_lna_gain	   airspy_set_lna_gain;
	extern pfn_airspy_set_mixer_gain  airspy_set_mixer_gain;
	extern pfn_airspy_set_vga_gain	   airspy_set_vga_gain;
	extern pfn_airspy_set_linearity_gain airspy_set_linearity_gain;
	extern pfn_airspy_set_sensitivity_gain airspy_set_sensitivity_gain;
	extern pfn_airspy_set_lna_agc	   airspy_set_lna_agc;
	extern pfn_airspy_set_mixer_agc   airspy_set_mixer_agc;
	extern pfn_airspy_set_rf_bias	   airspy_set_rf_bias;
	extern pfn_airspy_board_id_read   airspy_board_id_read;
	extern pfn_airspy_board_id_name   airspy_board_id_name;
	extern pfn_airspy_board_partid_serialno_read airspy_board_partid_serialno_read;
	extern pfn_airspy_set_packing airspy_set_packing;
	extern pfn_airspy_r820t_write airspy_r820t_write;
	extern pfn_airspy_r820t_read airspy_r820t_read;
#endif


	static SOCKET client_socket = -1;	// -1 when no session is active

	static pthread_t tcp_worker_thread;
	static pthread_t command_thread;

	static pthread_mutex_t ll_mutex;
	static pthread_cond_t cond;

	struct llist {
		char *data;
		size_t len;
		struct llist *next;
	};

	typedef struct { /* structure size must be multiple of 2 bytes */
		char magic[4];
		uint32_t tuner_type;
		uint32_t tuner_gain_count;
	} dongle_info_t;

	static struct airspy_device* dev = NULL;
	static pthread_mutex_t dev_mutex;

	void airspy_dev_lock(void) { pthread_mutex_lock(&dev_mutex); }
	void airspy_dev_unlock(void) { pthread_mutex_unlock(&dev_mutex); }

	static uint32_t fscount, *supported_samplerates;
	static uint32_t supported_samplerates_cap = 0;	// entries allocated in supported_samplerates
	static int verbose = 0;		// 0 = quiet, 1 = verbose, 2 = debug traces
	static int identity = 0;
	static int ppm_error = 0;
	static int ppm_error100 = 0;	//ppm error * 100
	static int frequencyHz = 100000000;
	static int BitWidth = 1; // 8-Bit default

	static int enable_biastee = 0;
	static int global_numq = 0;
	static int release_when_idle = 0;	// -r: close the device when no clients are connected
	static uint32_t frequency = 100000000;	// starting frequency [Hz], applied on every (re)open
	static uint32_t samp_rate = 0;			// -s: fixed hardware sample rate [Hz], 0 = not given

	// resampling (-Q)
	static int resample_quality = -1;	// -1: disabled; 0..3: quality level (iq_quality_t)
	static iq_resampler *rs_state = NULL;	// NULL: pass-through, no resampling active
	static uint32_t client_rate = 0;	// rate currently requested by the client
	static uint32_t hw_rate = 0;		// hardware sample rate actually programmed
	static pthread_mutex_t resample_mutex;	// guards rs_state/client_rate against rate switches

	static struct llist *ls_buffer = NULL;
	static struct llist *le_buffer = NULL;
	static int llbuf_num = 64;

	// Set by the signal handler only: a real shutdown request. Never cleared
	// between client sessions, so a signal arriving during session teardown
	// cannot be lost. sig_atomic_t: the only type guaranteed safe to write
	// from a signal handler.
	static volatile sig_atomic_t do_exit = 0;

	// Set by a worker thread when its client session ends (socket error or
	// EOF), to wake the other worker so the session can be torn down. Reset
	// when the next client session starts. Distinct from do_exit so that
	// worker-driven session ends never look like shutdown requests.
	static volatile int client_gone = 0;

	// Set when the device's rx stream is running. command_worker owns the
	// rx stream: it starts it at thread start and stops/restarts it on
	// hardware-rate switches; main() only stops it at session end (guarded
	// by this flag). Keeps start/stop calls from ever racing or doubling.
	static int rx_active = 0;

	// Mark the client session as gone and wake tcp_worker. The flag must be
	// set under ll_mutex: tcp_worker evaluates its wait predicate under that
	// mutex, and a signal sent without the lock can be lost if it lands
	// between the predicate check and cond_wait registration. Without that
	// wake-up the worker (and the pthread_join in main) can block forever.
	static void mark_client_gone(void)
	{
		pthread_mutex_lock(&ll_mutex);
		client_gone = 1;
		pthread_mutex_unlock(&ll_mutex);
		pthread_cond_signal(&cond);
	}


	void usage(void)
	{
		fprintf(stderr, "airspy_tcp, a rtl-tcp compatible, I/Q server for airspy SDR\n\n"
			"Usage:\t[-a listen address]\n"
			"\t[-p listen port (default: 1234)]\n"
			"\t[-f frequency to tune to [Hz]]\n"
			"\t[-g gain (default: 0 for auto)]\n"
			"\t[-s samplerate in Hz ]\n"
			"\t[-n max number of linked list buffer to keep ]\n"
			"\t[-T enable bias-T ]\n"
			"\t[-P ppm_error (default: 0) ]\n"
			"\t[-W sample width 0=4bit, 1=8bit, 2=16bit (default: 1)]\n"
			"\t[-A use alternate identity Airspy in protocol header (default: RTL-SDR)]\n"
			"\t[-r release the device when no clients are connected (reopen on each client) ]\n"
			"\t[-Q resampling quality 0=best, 1=high, 2=low, 3=fastest (enables resampling; -s becomes optional) ]\n"
			"\t[-v Verbose (repeat for debug traces: -v -v) ]\n");
		exit(1);
	}

	// Async-signal-safe: only stores to the sig_atomic_t flag. We must not
	// call pthread_cond_signal() here (it is not async-signal-safe), and we
	// don't need to: tcp_worker is woken by rx_callback (new data) and by
	// command_worker (session end); the accept loop and control thread
	// re-check do_exit on their 1 s select timeouts. On Windows a
	// BOOL(DWORD) wrapper (console_ctrl_handler below) calls this from
	// SetConsoleCtrlHandler, where signum is not meaningful and is ignored.
	static void sighandler(int signum)
	{
		(void)signum;
		do_exit = 1;
	}

#ifdef _WIN32
	// SetConsoleCtrlHandler expects a PHANDLER_ROUTINE, i.e. BOOL(DWORD).
	// sighandler is void(int): casting it would be an ABI mismatch (the
	// caller would read a garbage return value as the "handled" flag).
	// Returning TRUE tells Windows the event was handled.
	static BOOL console_ctrl_handler(DWORD ctrlType)
	{
		(void)ctrlType;
		sighandler(0);
		return TRUE;
	}
#endif

	/**
	uint16_t rtlsdr_demod_read_reg(airspy_device *dev, uint8_t page, uint16_t addr, uint8_t len)
	{
		int r;
		unsigned char data[2];

		uint16_t index = page;
		uint16_t reg;
		addr = (addr << 8) | 0x20;

		r = libusb_control_transfer(dev->devh, CTRL_IN, 0, addr, index, data, len, CTRL_TIMEOUT);

		if (r < 0)
			fprintf(stderr, "%s failed with %d\n", __FUNCTION__, r);

		reg = (data[1] << 8) | data[0];

		return reg;
	}

	int rtlsdr_demod_write_reg(airspy_device *dev, uint8_t page, uint16_t addr, uint16_t val, uint8_t len)
	{
		int r;
		unsigned char data[2];
		uint16_t index = 0x10 | page;
		addr = (addr << 8) | 0x20;

		if (len == 1)
			data[0] = val & 0xff;
		else
			data[0] = val >> 8;

		data[1] = val & 0xff;

		r = libusb_control_transfer(dev->devh, CTRL_OUT, 0, addr, index, data, len, CTRL_TIMEOUT);

		if (r < 0)
			fprintf(stderr, "%s failed with %d\n", __FUNCTION__, r);

		rtlsdr_demod_read_reg(dev, 0x0a, 0x01, 1);

		return (r == len) ? 0 : -1;
	}

	void rtlsdr_set_i2c_repeater(airspy_device *dev, int on)
	{
		rtlsdr_demod_write_reg(dev, 1, 0x01, on ? 0x18 : 0x10, 1);
	}

*/
#define CTRL_IN			(LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_ENDPOINT_IN)
#define CTRL_OUT		(LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_ENDPOINT_OUT)
#define CTRL_TIMEOUT	300

// libairspy's struct airspy_device is opaque: there is no public accessor for
// its libusb_device_handle. The handle lives at a fixed offset (the second
// 8-byte word) in libairspy's internal struct layout, so this cast relies on
// that ABI and must be re-verified whenever libairspy changes its struct.
static libusb_device_handle *tcp_libusb_handle(void *dev)
{
	return (libusb_device_handle *)(*((_int64 *)dev + 1));
}

	uint16_t airspy_demod_read_reg(void *dev, uint8_t page, uint16_t addr, uint16_t len)
	{
		int r;
		// Zero-initialised: on a transfer failure (r < 0) or a len < 2 read,
		// reg must not be built from uninitialised stack bytes.
		unsigned char data[2] = {0};

		uint16_t index = page;
		uint16_t reg;
		addr = (addr << 8) | 0x20;

		libusb_device_handle* devh = tcp_libusb_handle(dev);
		r = libusb_control_transfer(devh, CTRL_IN, 0, addr, index, data, len, CTRL_TIMEOUT);

		if (r < 0)
			fprintf(stderr, "%s failed with %d\n", __FUNCTION__, r);

		reg = (data[1] << 8) | data[0];

		return reg;
	}

	int airspy_demod_write_reg(void *dev, uint8_t page, uint16_t addr, uint16_t val, uint8_t len)
	{
		int r;
		unsigned char data[2];
		uint16_t index = 0x10 | page;
		addr = (addr << 8) | 0x20;

		if (len == 1)
			data[0] = val & 0xff;
		else
			data[0] = val >> 8;

		data[1] = val & 0xff;

		libusb_device_handle* devh = tcp_libusb_handle(dev);
		r = libusb_control_transfer(devh, CTRL_OUT, 0, addr, index, data, len, CTRL_TIMEOUT );

		if (r < 0)
			fprintf(stderr, "%s failed with %d\n", __FUNCTION__, r);

		airspy_demod_read_reg(dev, 0x0a, 0x01, 1);

		return (r == len) ? 0 : -1;
	}

	// Written by main (reset per session) and read by the control thread;
	// volatile so every poll reloads it instead of caching in a register.
	static volatile sig_atomic_t started = 0;

	int airspy_get_tuner_register(struct airspy_device *dev, uint8_t* data, int len)
	{
		int r = 0;

		if (!dev )
			return -1;

		for (int i = 0; i < len; i++)
		{
			if (started && (i >=20 ))// && i <=27 ))
			{
				//printf("Register %d skipped\n", i);
				//usleep(1000000);
				continue;
			}
			//r = airspy_r820t_read(dev, i, &data[i]);

			libusb_device_handle* devh = tcp_libusb_handle(dev);
			// CTRL_TIMEOUT, not 0 (wait forever): the control thread holds
			// dev_mutex across this loop, so an indefinite wait on a stalled
			// device would block device reopen (-r mode) and shutdown forever.
			r = libusb_control_transfer(devh, 0xc0, 5, 0, (unsigned short)i, data+ (uint8_t)i, 1, CTRL_TIMEOUT);

			//usleep(1000000);
			if (r != AIRSPY_SUCCESS+1)
			{
				fprintf(stderr, "Airspy read r820t failed at register %d with error %d\n", i, r);
				return r;
			}
			//printf("Register %d \n", i);
		}
		started = 1;
		return 0;
	}
	//-cs end


	// Convert int16 I/Q samples to the output format selected with -W and
	// queue them for sending. Called from rx_callback only.
	static void enqueue_iq(short *pIn, int sample_count)
	{
		int len;
		int i;
		struct llist *rpt = NULL;

		if (BitWidth == 2) // 16-Bit
		{
			len = BitWidth*2 * sample_count; //bw== 1: 8, bw==2: 16 Bit transfer
			uint8_t *buf;
			buf = (uint8_t*) (pIn);
			rpt = (struct llist*) malloc(sizeof(struct llist));
			if (rpt == NULL) {
				fprintf(stderr, "enqueue_iq: out of memory\n");
				return;
			}
			rpt->data = (char*) malloc(len);
			if (rpt->data == NULL) {
				fprintf(stderr, "enqueue_iq: out of memory\n");
				free(rpt);
				return;
			}
			rpt->len = len;
			rpt->next = NULL;
			memcpy(rpt->data, buf, len);
		}
		else if (BitWidth == 1) // 8-Bit
		{
			len = BitWidth*2 * sample_count; //bw== 1: 8, bw==2: 16 Bit transfer
			rpt = (struct llist*) malloc(sizeof(struct llist));
			if (rpt == NULL) {
				fprintf(stderr, "enqueue_iq: out of memory\n");
				return;
			}
			uint8_t *buf = (uint8_t*) malloc(len);
			if (buf == NULL) {
				fprintf(stderr, "enqueue_iq: out of memory\n");
				free(rpt);
				return;
			}
			rpt->data = (char*)buf;
			rpt->len = len;
			rpt->next = NULL;

			for (i = 0; i < len; i++)
			{
				//restore the unsigned 12-Bit signal
				int tmp = (pIn[i] >> 4) + 2048 ;

				// cut the four low order bits
				tmp >>= 4;

				buf[i] = tmp;// (uint8_t)((pIn[i] >> 6) + 127);	//I-data, Q-data alternating
			}
		}
		else if (BitWidth == 0) // 4-Bit
		{
			// one byte per I/Q pair (I in the low nibble, Q in the high nibble)
			len = sample_count;
			rpt = (struct llist*) malloc(sizeof(struct llist));
			if (rpt == NULL) {
				fprintf(stderr, "enqueue_iq: out of memory\n");
				return;
			}
			uint8_t *buf = (uint8_t*) malloc(len);
			if (buf == NULL) {
				fprintf(stderr, "enqueue_iq: out of memory\n");
				free(rpt);
				return;
			}
			rpt->data = (char*) buf;
			rpt->len = len;
			rpt->next = NULL;

			for (i = 0; i < sample_count; i++)
			{
				//I-Byte
				uint8_t b = (uint8_t)(pIn[2*i] / 64 + 127);	//I-data
				// Low order nibble
				byte b2 = b >> 4;
				b2 &= 0x0f;

				//Q-Byte
				b = (uint8_t)(pIn[2*i +1] / 64 + 127);	//Q-data
				// High order nibble
				byte b3 = b & 0xf0;

				byte b4 = b2 | b3;
				buf[i] = b4;
			}
		}

		if (rpt == NULL)
			return;	// no width branch matched: nothing to enqueue

		pthread_mutex_lock(&ll_mutex);

		if (ls_buffer == NULL) {
			ls_buffer = le_buffer = rpt;
		} else {
			le_buffer->next = rpt;
			le_buffer = rpt;
		}

		global_numq++;

		if (global_numq > llbuf_num) {
			struct llist *curelem;
			curelem = ls_buffer;
			ls_buffer = ls_buffer->next;
			if (ls_buffer == NULL) le_buffer = NULL;
			global_numq--;
			free(curelem->data);
			free(curelem);
		}

		pthread_cond_signal(&cond);
		pthread_mutex_unlock(&ll_mutex);
	}

	// Drop all queued buffers (e.g. after a sample rate switch). The worker
	// thread may be sending an already-popped buffer; that one is not touched.
	static void flush_buffers(void)
	{
		struct llist *curelem, *prev;

		pthread_mutex_lock(&ll_mutex);
		curelem = ls_buffer;
		while (curelem != NULL) {
			prev = curelem;
			curelem = curelem->next;
			free(prev->data);
			free(prev);
		}
		ls_buffer = le_buffer = NULL;
		global_numq = 0;
		pthread_mutex_unlock(&ll_mutex);
	}

	// Resample one block of int16 I/Q samples and queue the result. The
	// pipeline itself lives in iq_resample.c (shared with the benchmarks);
	// this is just the enqueue_iq() hand-off. Must be called with
	// resample_mutex held.
	static void resample_block(short *pIn, int in_frames)
	{
		static short *iq16 = NULL;
		static int iq16_cap = 0;	// out int16 values
		int out_cap, out_frames;

		out_cap = iq_resample_out_capacity(rs_state, in_frames);
		if (out_cap * 2 > iq16_cap) {
			// Realloc into a temp pointer: on failure the old buffer and
			// iq16_cap must stay intact, otherwise iq16 becomes NULL while
			// iq16_cap keeps the old (large) capacity and a later call
			// skips the grow check and writes through NULL.
			short *p = (short*) realloc(iq16, (size_t)out_cap * 2 * sizeof(short));
			if (p == NULL) return;
			iq16 = p;
			iq16_cap = out_cap * 2;
		}

		out_frames = iq_resample_process(rs_state, pIn, in_frames, iq16, out_cap);
		if (out_frames > 0)
			enqueue_iq(iq16, out_frames);
	}

	static int rx_callback(airspy_transfer_t* transfer)
	{
		short *pIn = (short *) (transfer->samples);

		if (do_exit)
			return 0;

		pthread_mutex_lock(&resample_mutex);

		if (rs_state == NULL)
			enqueue_iq(pIn, transfer->sample_count);	// pass-through
		else
			resample_block(pIn, transfer->sample_count);

		pthread_mutex_unlock(&resample_mutex);

		return 0;
	}


	static void *tcp_worker(void *arg)
	{
		struct llist *curelem;
		int bytesleft, bytessent, index;
		struct timeval tv = { 1,0 };
		//struct timespec ts;
		//struct timeval tp;
		fd_set writefds;
		int r = 0;
		int timeouts = 0;	// consecutive select() timeouts (client not writable)

		while (1) {

			pthread_mutex_lock(&ll_mutex);
			while (ls_buffer == NULL && do_exit == 0 && client_gone == 0)
				pthread_cond_wait(&cond, &ll_mutex);

			if (do_exit || client_gone) {
				pthread_mutex_unlock(&ll_mutex);
				pthread_exit(0);
			}

			curelem = ls_buffer;
			ls_buffer = ls_buffer->next;
			global_numq--;
			pthread_mutex_unlock(&ll_mutex);

			bytesleft = curelem->len;
			index = 0;
			while (bytesleft > 0) {
				FD_ZERO(&writefds);
				FD_SET(client_socket, &writefds);
				tv.tv_sec = 1;
				tv.tv_usec = 0;
				r = select(client_socket + 1, NULL, &writefds, NULL, &tv);
				if (r) {
					timeouts = 0;
					bytessent = send(client_socket, &curelem->data[index], bytesleft, 0);
					bytesleft -= bytessent;
					index += bytessent;

					if (bytessent == SOCKET_ERROR)
					{
#ifdef _WIN32
						fprintf(stderr, "worker socket bye due to SOCKET_ERROR : %d\n", WSAGetLastError());
#else
						fprintf(stderr, "worker socket bye due to SOCKET_ERROR : %d\n", errno);
#endif
						// Free the element we are mid-send on: the bottom-of-
						// loop free below is never reached on this exit path.
						free(curelem->data);
						free(curelem);
						client_gone = 1;
						pthread_exit(NULL);
					}
				}
				else if (++timeouts >= 10) {
					// A stalled client (TCP window full, e.g. network drop
					// without FIN) would otherwise spin here forever, and
					// main joins this thread before serving the next client.
					fprintf(stderr, "worker socket bye: client stalled (no write-ready for %d s)\n",
						timeouts);
					free(curelem->data);
					free(curelem);
					client_gone = 1;
					pthread_exit(NULL);
				}

				if (do_exit || client_gone)
				{
					printf("worker socket bye due to exit request\n");

					free(curelem->data);
					free(curelem);
					pthread_exit(NULL);
				}
			}

			free(curelem->data);
			free(curelem);
		}
	}

#ifdef _WIN32
#define __attribute__(x)
#pragma pack(push, 1)
#endif
	struct command {
		unsigned char cmd;
		unsigned int param;
	}__attribute__((packed));


	// Map tenths-of-dB to Airspy linearity gain index (0..21) and set it.
	// The linearity steps are non-uniform, so this is a linear approximation
	// with clamping. Returns AIRSPY_SUCCESS or the error from the library.
	static int set_gain_db10(int gain_db10)
	{
		int idx = (gain_db10 * (AIRSPY_LINEARITY_GAIN_STEPS - 1)) / 496;
		if (idx < 0) idx = 0;
		if (idx > AIRSPY_LINEARITY_GAIN_STEPS - 1) idx = AIRSPY_LINEARITY_GAIN_STEPS - 1;
		if (verbose) printf("set gain %d (%.1f dB) -> linearity index %d\n", gain_db10, gain_db10 / 10.0, idx);
		return airspy_set_linearity_gain(dev, (uint8_t)idx);
	}

	static int set_agc(uint8_t value)
	{
		int r;

		r = airspy_set_lna_agc(dev, value);
		if (r != AIRSPY_SUCCESS)
		{
			fprintf(stderr, "Set LNA AGC %d failed: %s (%d)\n", value, airspy_error_name((enum airspy_error)r), r);
			return r;
		}
		if (verbose)
			printf("Set LNA AGC %d succeeded\n", value);

		r = airspy_set_mixer_agc(dev, value);
		if (r != AIRSPY_SUCCESS)
		{
			fprintf(stderr, "Set Mixer AGC %d failed: %s (%d)\n", value, airspy_error_name((enum airspy_error)r), r);
			return r;
		}
		if (verbose)
			printf("Set Mixer AGC %d succeeded\n", value);
		return r;
	}

	 
	// The undocumented 4096000 must be set directly
	static int set_samplerate(uint32_t fs)
	{
		int r, i;

		//test
		if (fs == 2048000)
			fs = 4096000;

		// undocumented case
		if (fs == 4096000)
		{
			r = airspy_set_samplerate(dev, fs);
			if (r == AIRSPY_SUCCESS) {
				if (verbose) printf("Set sample rate %u succeeded\n", fs);
				hw_rate = fs;
			}
			else
				fprintf(stderr, "Set sample rate %u failed: %s (%d)\n", fs, airspy_error_name((enum airspy_error)r), r);
			return r;
		}

		for (i = 0; i < fscount; i++) {
			if (supported_samplerates[i] == fs)
				break;
		}
		if (i >= fscount) {
			fprintf(stderr, "sample rate %u not supported\n", fs);
			return AIRSPY_ERROR_INVALID_PARAM;
		}

		r = airspy_set_samplerate(dev, i);
		if (r == AIRSPY_SUCCESS) {
			if (verbose) printf("Set sample rate %u succeeded\n", fs);
			hw_rate = supported_samplerates[i];
		}
		else
			fprintf(stderr, "Set sample rate %u failed: %s (%d)\n", fs, airspy_error_name((enum airspy_error)r), r);
		return r;
	}

	static int set_freq(uint32_t f)
	{
		frequencyHz = f;

		// Both ppm corrections apply in a single airspy_set_freq: ppm_error
		// is integer ppm (-P or command 0x05), ppm_error100 is ppm*100
		// (command 0x4a, optional build feature). The original code issued
		// two absolute tune calls back to back, so the second one - which
		// stays 0 while 0x4a is disabled - cancelled the first correction.
		const double ppm = (double)ppm_error / 1e6 + (double)ppm_error100 / 1e8;
		uint32_t ff = (uint32_t)((double)f * (1.0 + ppm));
		if (verbose) {
			if (ppm_error || ppm_error100)
				printf("tuning to %u Hz (requested %u Hz + %+.0f Hz ppm correction)\n", ff, f, (double)ff - (double)f);
			else
				printf("tuning to %u Hz\n", f);
		}
		int r = airspy_set_freq(dev, ff);
		if (r != AIRSPY_SUCCESS)
			fprintf(stderr, "Set frequency %u failed: %s (%d)\n", ff, airspy_error_name((enum airspy_error)r), r);

		return r;
	}

	// --- resampling support (-Q) -------------------------------------------

	// Handle a client SET_SAMPLE_RATE request in resampling mode: choose (or
	// keep) the hardware rate, reconfigure the resampler and flush stale data.
	// Runs in the command_worker thread; rx_callback may run concurrently.
	static void resample_set_rate(uint32_t fs)
	{
		iq_resampler *new_state = NULL;
		iq_resampler *old_state;
		uint32_t want_hw;
		double new_ratio;
		int r;

		if (samp_rate != 0) {
			// -s given: the hardware rate is fixed
			want_hw = hw_rate;
		} else {
			want_hw = rate_select_pick(fs);
			if (want_hw == 0) {
				fprintf(stderr, "sample rate %u not supported\n", fs);
				return;
			}
		}

		if (want_hw == hw_rate && fs == client_rate) {
			if (verbose) printf("sample rate %u already configured\n", fs);
			return;
		}

		if (fs > want_hw)
			fprintf(stderr, "warning: upsampling from %u to %u\n", want_hw, fs);

		new_ratio = (double)fs / (double)want_hw;

		// create the new resampler before touching anything else, so a failure
		// leaves the current configuration intact
		if (new_ratio != 1.0) {
			new_state = iq_resample_create(want_hw, fs,
						       (iq_quality_t) resample_quality);
			if (new_state == NULL) {
				fprintf(stderr, "resampler creation failed\n");
				return;
			}
		}

		// switch the hardware rate if needed: a brief stop of the stream
		if (want_hw != hw_rate) {
			printf("switching hw sample rate %u -> %u\n", hw_rate, want_hw);

			// This thread owns the rx stream (command_worker started it),
			// so the stop/switch/restart below is fully sequential — no
			// other thread touches rx while a rate switch is in progress.
			r = airspy_stop_rx(dev);
			if (r != AIRSPY_SUCCESS)
				fprintf(stderr, "airspy_stop_rx() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			else
				rx_active = 0;

			r = set_samplerate(want_hw);
			if (r != AIRSPY_SUCCESS) {
				fprintf(stderr, "hw sample rate switch to %u failed, staying at %u\n", want_hw, hw_rate);
				iq_resample_destroy(new_state);
				return;
			}

			r = airspy_start_rx(dev, rx_callback, NULL);
			if (r != AIRSPY_SUCCESS)
				fprintf(stderr, "airspy_start_rx() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			else
				rx_active = 1;
		}

		// atomic swap of resampler + ratio
		pthread_mutex_lock(&resample_mutex);
		old_state = rs_state;
		rs_state = new_state;		// NULL means pass-through (ratio 1:1)
		client_rate = fs;
		pthread_mutex_unlock(&resample_mutex);

		iq_resample_destroy(old_state);	// NULL is a no-op

		// drop data buffered at the old rate
		flush_buffers();

		if (verbose)
			printf("resampling %u -> %u (ratio %.6f, quality %d)\n",
				hw_rate, fs, new_ratio, resample_quality);
	}

	// --- end resampling support ---------------------------------------------

	static void *command_worker(void *arg)
	{
		int left, received = 0;
		fd_set readfds;
		struct command cmd = { 0, 0 };
		struct timeval tv = { 1, 0 };
		int r = 0;
		unsigned int tmp;
		uint32_t pending_freq = 0;	// latest requested frequency, tuned lazily
		int pending_freq_set = 0;	// a frequency/ppm change awaits application

		// This thread exclusively owns the rx stream: it starts it here and
		// stops/restarts it on hardware-rate switches (resample_set_rate).
		// main() only joins and stops the stream at session end. Starting it
		// here — rather than in main before spawning the threads — removes
		// the race where a client's early SET_SAMPLE_RATE could switch the
		// rate while main was still calling airspy_start_rx (AIRSPY_ERROR_BUSY).
		printf("start rx\n");
		r = airspy_start_rx(dev, rx_callback, NULL);
		if (r == AIRSPY_ERROR_BUSY) {
			// A previous session's stop_rx may have failed, leaving rx running.
			// Stop the stale stream and retry once instead of killing this
			// session outright.
			fprintf(stderr, "rx already running, stopping stale stream and retrying\n");
			r = airspy_stop_rx(dev);
			if (r == AIRSPY_SUCCESS)
				r = airspy_start_rx(dev, rx_callback, NULL);
		}
		if (r != AIRSPY_SUCCESS) {
			fprintf(stderr, "airspy_start_rx() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			mark_client_gone();	// wake tcp_worker so the session tears down
			pthread_exit(NULL);
		}
		rx_active = 1;

		while (1) {
			left = sizeof(cmd);
			while (left > 0) {
				FD_ZERO(&readfds);
				FD_SET(client_socket, &readfds);
				tv.tv_sec = 1;
				tv.tv_usec = 0;
				r = select(client_socket + 1, &readfds, NULL, NULL, &tv);
				if (r) {
					received = recv(client_socket, (char*)&cmd + (sizeof(cmd) - left), left, 0);
					if (verbose >= 2) printf("DBG cmd recv %d bytes (left %d)\n", received, left);
					if (received == SOCKET_ERROR) {
#ifdef _WIN32
						fprintf(stderr, "comm socket error : %d\n", WSAGetLastError());
#else
						fprintf(stderr, "comm socket error : %d\n", errno);
#endif
						mark_client_gone();	// wake tcp_worker if it is waiting
						pthread_exit(NULL);
					}
					if (received == 0) {
						// client closed the connection (EOF). Must break the
						// loop explicitly: left would never shrink and we
						// would spin forever on the EOF.
						printf("comm recv bye (client closed)\n");
						mark_client_gone();
						pthread_exit(NULL);
					}
					left -= received;
				}
				if (do_exit || client_gone) {
					printf("comm recv bye\n");
					mark_client_gone();
					pthread_exit(NULL);
				}
			}
			//printf("Command %d arrived with parameter %d\n", cmd.cmd, ntohl(cmd.param));

			switch (cmd.cmd) {
			case SET_FREQUENCY://0x01
				if (verbose) printf("set freq %d\n", ntohl(cmd.param));
				// Defer the tune: record the latest frequency and apply it once
				// the command stream goes quiet (drain check below). This keeps
				// rapid tuning bursts (e.g. sdr++ mouse-drag) from each paying
				// the full airspy_set_freq cost.
				pending_freq = ntohl(cmd.param);
				pending_freq_set = 1;
				frequencyHz = pending_freq;
				break;
			case SET_SAMPLE_RATE://0x02
				if (verbose) printf("set sample rate : %d\n", ntohl(cmd.param));
				if (resample_quality >= 0)
					resample_set_rate(ntohl(cmd.param));
				else
					set_samplerate(ntohl(cmd.param));
				break;
			case SET_GAIN_MODE://0x03
				if (verbose) printf("set gain mode %d (%s)\n", ntohl(cmd.param), ntohl(cmd.param) ? "manual" : "auto");
				r = set_agc(ntohl(cmd.param) ? 0 : 1);  // mode 0 = AGC on, mode 1 = manual
				if (r != AIRSPY_SUCCESS)
					fprintf(stderr, "set_agc() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
				break;
			case SET_GAIN://0x04
				r = set_gain_db10(ntohl(cmd.param));
				if (r != AIRSPY_SUCCESS)
					fprintf(stderr, "airspy_set_linearity_gain() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
				break;
			case SET_FREQUENCY_CORRECTION://0x05
				if (verbose) printf("set freq correction %d\n", ntohl(cmd.param));
				ppm_error = -ntohl(cmd.param);
				pending_freq = frequencyHz;
				pending_freq_set = 1;
				break;
			case SET_IF_STAGE:
				if (verbose) printf("set if stage gain %d : not implemented\n", ntohl(cmd.param));
				break;
			case SET_TEST_MODE:
				if (verbose) printf("set test mode %d: not implemented\n", ntohl(cmd.param));
				break;
			case SET_AGC_MODE://0x08
				// rtl-sdr maps this to the RTL2832U's device-level AGC (register 0x14 bit 4),
				// which is a historical no-op on most RTL-SDR dongles. On Airspy there is no
				// separate device AGC layer, so we leave this unimplemented to match rtl-sdr.
				if (verbose) printf("set agc mode %d : not implemented (device AGC not applicable on Airspy)\n", ntohl(cmd.param));
				break;
			case SET_DIRECT_SAMPLING://0x09
				if (verbose) printf("set direct sampling %d: not implemented\n", ntohl(cmd.param));
				break;
			case SET_OFFSET_TUNING://0x0a
				if (verbose) printf("set offset tuning %d : not implemented\n", ntohl(cmd.param));
				break;
			case SET_RTL_CRYSTAL:
				if (verbose) printf("set rtl xtal %d : not implemented\n", ntohl(cmd.param));
				break;
			case SET_TUNER_CRYSTAL:
				if (verbose) printf("set tuner xtal %d : not implemented\n", ntohl(cmd.param));
				break;
			case SET_TUNER_GAIN_BY_INDEX:
				if (verbose) printf("set tuner gain by index %d\n", ntohl(cmd.param));
				{
					int idx = ntohl(cmd.param);
					if (idx < 0) {
						fprintf(stderr, "gain index %d is negative, clamping to 0\n", idx);
						idx = 0;
					}
					if (idx >= AIRSPY_LINEARITY_GAIN_STEPS) {
						if (verbose) printf("gain index %d exceeds %d, clamping to %d\n", idx, AIRSPY_LINEARITY_GAIN_STEPS - 1, AIRSPY_LINEARITY_GAIN_STEPS - 1);
						idx = AIRSPY_LINEARITY_GAIN_STEPS - 1;
					}
					r = airspy_set_linearity_gain(dev, (uint8_t)idx);
					if (r != AIRSPY_SUCCESS)
						fprintf(stderr, "airspy_set_linearity_gain() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
				}
				break;
			case SET_BIAS_TEE:
				if (verbose) printf("set bias tee %d\n", ntohl(cmd.param));
				airspy_set_rf_bias(dev, (int)ntohl(cmd.param));
				break;
			case SET_I2C_TUNER_REGISTER://0x43
				tmp = ntohl(cmd.param);
				if (verbose) printf("set i2c register x%03X to x%03X with mask x%02X\n", (tmp >> 20) & 0xfff, tmp & 0xfff, (tmp >> 12) & 0xff);
				airspy_r820t_write(dev, (tmp >> 20) & 0xfff, tmp & 0xfff);
				//airspy_r820t_write(dev, (tmp >> 20) & 0xfff, (tmp >> 12) & 0xff, tmp & 0xfff);
				break;
			case SET_SIDEBAND://0x46
				//tmp = ntohl(cmd.param) & 1;
				//if (tmp)
				//	printf("set to upper sideband\n");
				//else
				//	printf("set to lower sideband\n");
				//rtlsdr_set_tuner_sideband(dev, tmp);
				break;
#if PPM100
			case SET_FREQUENCYCORRECTION_PPM100: // 0x4a
				if (verbose) printf("set freq correction ppm*100: %d\n", ntohl(cmd.param));
				ppm_error100 = -ntohl(cmd.param);
				pending_freq = frequencyHz;
				pending_freq_set = 1;
				break;
#endif
			default:
				break;
			}
			cmd.cmd = 0xff;

			// Coalesce rapid frequency changes: if more commands are already
			// buffered, keep reading them instead of tuning now. Apply the
			// collected tune once the socket goes quiet, so a burst of small
			// steps results in a single airspy_set_freq instead of one per step.
			FD_ZERO(&readfds);
			FD_SET(client_socket, &readfds);
			tv.tv_sec = 0;
			tv.tv_usec = 0;
			if (select(client_socket + 1, &readfds, NULL, NULL, &tv) > 0)
				continue;	// more commands pending — don't tune yet
			if (pending_freq_set && !do_exit && !client_gone) {
				set_freq(pending_freq);
				pending_freq_set = 0;
			}
		}
	}



	/**
	 * Read the sample rates supported by the already-opened device.
	 * The supported_samplerates buffer is (re)allocated on demand so a reopen
	 * that reports more rates than before cannot overflow it.
	 */
	static int read_samplerates(void)
	{
		int r;

		r = airspy_get_samplerates(dev, &fscount, 0);
		if (r != AIRSPY_SUCCESS)
			return r;

		// Defensive: a zero-rate report would leave supported_samplerates[0]
		// (used as the default rate below) indexing an empty array. Real
		// hardware always reports rates; this only guards against a glitch.
		if (fscount == 0) {
			fprintf(stderr, "read_samplerates: device reports no supported sample rates\n");
			return AIRSPY_ERROR_NOT_FOUND;
		}

		// Grow the buffer if this device reports more rates than it holds.
		// The same device always reports the same count, but a reopen after a
		// device change could report more, so allocating on demand avoids a
		// heap overflow. (The undocumented 4096000 is not stored here —
		// rate_select_build() appends it to its own candidate list.)
		if (supported_samplerates == NULL || fscount > supported_samplerates_cap) {
			uint32_t *new_buf = (uint32_t *)malloc((size_t)fscount * sizeof(uint32_t));
			if (new_buf == NULL) {
				fprintf(stderr, "read_samplerates: out of memory\n");
				return AIRSPY_ERROR_NO_MEM;
			}
			free(supported_samplerates);	// NULL on the first call: free(NULL) is fine
			supported_samplerates = new_buf;
			supported_samplerates_cap = fscount;
		}

		r = airspy_get_samplerates(dev, supported_samplerates, fscount);
		return r;
	}

	/**
	 * Configure an already-opened device: sample type, packing, starting
	 * sample rate, frequency, bias-tee and AGC.
	 */
	static int setup_device(void)
	{
		int r;

		r = airspy_set_sample_type(dev, AIRSPY_SAMPLE_INT16_IQ);
		if (r != AIRSPY_SUCCESS) {
			fprintf(stderr, "airspy_set_sample_type() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			return r;
		}

		airspy_set_packing(dev, 1);

		r = read_samplerates();
		if (r != AIRSPY_SUCCESS) {
			fprintf(stderr, "airspy_get_sample_rate() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			return r;
		}

		// candidate hardware rates for resampling mode (supported + 4096000)
		rate_select_build(supported_samplerates, fscount);

		// -s given: use it as the (fixed) hardware rate; otherwise the first
		// supported rate. In resampling mode the rate is re-picked per client
		// request in resample_set_rate().
		{
			uint32_t rate = samp_rate ? samp_rate : supported_samplerates[0];

			if (verbose) fprintf(stderr, "setting starting samplerate to: %u\n", rate);

			r = set_samplerate(rate);
			if (r != AIRSPY_SUCCESS) {
				fprintf(stderr, "set_samplerate() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
				return r;
			}
		}

		/* Set the frequency */
		r = set_freq(frequency);
		frequencyHz = frequency;

		if (r != AIRSPY_SUCCESS) {
			fprintf(stderr, "airspy_set_freq() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			return r;
		}

		r = airspy_set_rf_bias(dev, enable_biastee);
		if (r != AIRSPY_SUCCESS) {
			fprintf(stderr, "airspy_set_rf_bias() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			return r;
		}

		r = set_agc(1);
		if (r != AIRSPY_SUCCESS) {
			fprintf(stderr, "set_agc() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			return r;
		}

		return AIRSPY_SUCCESS;
	}


	int main(int argc, char *const * argv)
	{
		int r, opt;
		char* addr = "127.0.0.1";
		int port = 1234;
		struct sockaddr_in local, remote;
		int gain = 0;
		pthread_attr_t attr;
		void *status;
		struct timeval tv = { 1,0 };
		// SO_LINGER {1, 0}: on close(), any queued data is discarded and an
		// RST is sent instead of a graceful FIN — close() never blocks on a
		// stalled client. (No-op on the listen socket, which has no queued
		// data; set for symmetry.)
		struct linger ling = { 1,0 };
		SOCKET listensocket;
		socklen_t rlen;
		fd_set readfds;
		dongle_info_t dongle_info;
		pthread_t thread_ctrl; //-cs- for periodically reading the register values
		volatile sig_atomic_t do_exit_thrd_ctrl = 0;	// polled by the control thread
		verbose = 0;	// quiet by default; -v = verbose, -v -v = debug traces

#ifdef _WIN32
		WSADATA wsd;
		int i = WSAStartup(MAKEWORD(2, 2), &wsd);	// declared here: unused elsewhere
		if (i != 0) {
			fprintf(stderr, "WSAStartup failed: %d\n", i);
			return -1;
		}
		extern int getopt(int argc, char *const * argv, const char *__shortopts);
#else
		struct sigaction sigact, sigign;
#endif

#ifdef _WIN32
		int lastError = 0;
		HINSTANCE Handle = LoadLibrary("libairspy.dll");
		if (Handle == 0)
		{
			fprintf(stderr, "Error %d loading libairspy.dll\n", GetLastError());
			return -1;
		}

		if (!load_airspyFunctions(Handle))
		{
			fprintf(stderr, "Cannot load functions from libairspy.dll library.\n");
			return -1;
		}
#endif

		airspy_lib_version_t libversion;
		airspy_lib_version(&libversion);

		while ((opt = getopt(argc, argv, "a:p:f:g:s:b:n:d:P:TD:W:vArQ:")) != -1) {
			switch (opt)
			{
			case 'a':
				addr = optarg;
				break;
			case 'p':
				port = atoi(optarg);
				break;
			case 'f':
				frequency = (uint32_t)atoi(optarg);
				break;
			case 'g':
				gain = (int)(atof(optarg) * 10); /* tenths of a dB */
				break;
			case 's':
				samp_rate = (uint32_t)atoi(optarg);
				break;
			case 'b':
				printf("Parameter b not supported.\n");
				break;
			case 'n':
				llbuf_num = atoi(optarg);
				break;
			case 'd':
				printf("Parameter d not supported.\n");
				break;
			case 'P':
				ppm_error = atoi(optarg);
				break;
			case 'T':
				enable_biastee = 1;
				break;
			case 'D':
				// rtl_tcp's -D means direct sampling, not "digital shift"
				// (the dead dshift variable in upstream sdr_tcpip was never
				// wired to anything). libairspy has no direct sampling for
				// the R820T either; reject instead of silently ignoring.
				printf("Parameter D not supported.\n");
				break;
			case 'W':
				BitWidth = atoi(optarg);
				if (BitWidth < 0 || BitWidth > 2) {
					fprintf(stderr, "invalid sample width %d (use 0=4bit, 1=8bit or 2=16bit)\n", BitWidth);
					usage();
				}
				printf("Bit width %d selected.\n", BitWidth);
				break;
			case 'v':
				verbose++;
				break;
			case 'A':
				identity = 1;
				break;
			case 'r':
				release_when_idle = 1;
				break;
			case 'Q':
				resample_quality = atoi(optarg);
				if (resample_quality < 0 || resample_quality > 3) {
					fprintf(stderr, "invalid resampling quality %d (use 0, 1, 2 or 3)\n", resample_quality);
					usage();
				}
				if (strcmp(iq_resample_backend(), "none") == 0) {
					fprintf(stderr, "resampling requested (-Q) but this build has no resampler "
						"(neither libsoxr nor libsamplerate found at build time)\n");
					exit(1);
				}
				printf("Resampling enabled: %s quality (%s backend).\n",
					resample_quality == 0 ? "best" :
					(resample_quality == 1 ? "high" :
					(resample_quality == 2 ? "low" : "fastest")),
					iq_resample_backend());
				break;
			default:
				usage();
				break;
			}
		}

		printf("airspy_tcp, an I/Q data server for Airspy receivers\n"
			"Version " VERSION ", " VERSION_DATE "\n\n");
		printf("Airspy library version %d.%d.%d\n\n", libversion.major_version, libversion.minor_version, libversion.revision);

		if (optind < argc)
			usage();

		r = airspy_open(&dev);
		if (r != AIRSPY_SUCCESS) {
			fprintf(stderr, "airspy_open() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
			airspy_exit();
			return -1;
		}

		if (release_when_idle) {
			/* Open the device only to check it and read out the supported
			   sample rates, then release it until a client connects */
			r = read_samplerates();
			if (r != AIRSPY_SUCCESS) {
				fprintf(stderr, "airspy_get_sample_rate() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
				airspy_close(dev);
				dev = NULL;
				airspy_exit();
				return -1;
			}

			// Note: samp_rate is deliberately left at 0 unless -s was given.
			// setup_device() falls back to supported_samplerates[0] on its own,
			// and resample_set_rate() must see samp_rate == 0 to do its
			// per-client hardware rate selection in -Q mode.

			airspy_close(dev);
			dev = NULL;

			printf("Device released, will be reopened on client connection\n");
		} else {
			r = setup_device();
			if (r != AIRSPY_SUCCESS) {
				airspy_close(dev);
				airspy_exit();
				return -1;
			}
		}

		// Set gain only if device is open (not in -r release mode)
		if (dev != NULL) {
			if (0 == gain) {
				/* Enable automatic gain (rtl_tcp convention: -g 0 = AGC) */
				r = set_agc(1);
				if (r != AIRSPY_SUCCESS) {
					fprintf(stderr, "set_agc() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
				}
			} else {
				/* Manual gain: map tenths-of-dB to linearity index */
				r = set_gain_db10(gain);
				if (r != AIRSPY_SUCCESS) {
					fprintf(stderr, "airspy_set_linearity_gain() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
					airspy_close(dev);
					airspy_exit();
					return -1;
				}
				if (verbose) fprintf(stderr, "Tuner gain set to %f dB.\n", gain / 10.0);
			}
		}

#ifndef _WIN32
		sigact.sa_handler = sighandler;
		sigemptyset(&sigact.sa_mask);
		sigact.sa_flags = 0;
		sigign.sa_handler = SIG_IGN;
		sigaction(SIGINT, &sigact, NULL);
		sigaction(SIGTERM, &sigact, NULL);
		sigaction(SIGQUIT, &sigact, NULL);
		sigaction(SIGPIPE, &sigign, NULL);
#else
		SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
#endif

		pthread_mutex_init(&ll_mutex, NULL);
		pthread_mutex_init(&dev_mutex, NULL);
		pthread_mutex_init(&resample_mutex, NULL);
		pthread_cond_init(&cond, NULL);

		memset(&local, 0, sizeof(local));
		local.sin_family = AF_INET;
		local.sin_port = htons(port);
		local.sin_addr.s_addr = inet_addr(addr);

		listensocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (listensocket == SOCKET_ERROR) {
			fprintf(stderr, "socket() failed\n");
			airspy_close(dev);
			airspy_exit();
			return -1;
		}
		r = 1;
		setsockopt(listensocket, SOL_SOCKET, SO_REUSEADDR, (char *)&r, sizeof(int));
		setsockopt(listensocket, SOL_SOCKET, SO_LINGER, (char *)&ling, sizeof(ling));
		if (bind(listensocket, (struct sockaddr *)&local, sizeof(local)) == SOCKET_ERROR) {
			fprintf(stderr, "bind to %s:%d failed\n", addr, port);
			closesocket(listensocket);
			airspy_close(dev);
			airspy_exit();
			return -1;
		}

#ifdef _WIN32
		{
			u_long blockmode = 1;
			ioctlsocket(listensocket, FIONBIO, &blockmode);
		}
#else
		r = fcntl(listensocket, F_GETFL, 0);
		r = fcntl(listensocket, F_SETFL, r | O_NONBLOCK);
#endif

		// periodically reading the tuner register values; the thread follows the
		// global device pointer, which may be NULL while the device is released.
		// Started only after the listen socket is up, so a setup failure above
		// can leave it uncreated (and therefore unjoined).
		ctrl_thread_data_t ctrldata = { &dev, port + 1, 500000, addr, &do_exit_thrd_ctrl };
		// A failed create must not be joined at out: (undefined behavior),
		// so remember whether the thread exists.
		int ctrl_thread_running = (pthread_create(&thread_ctrl, NULL, &ctrl_thread_fn, (void *)(&ctrldata)) == 0);
		if (!ctrl_thread_running)
			fprintf(stderr, "warning: control thread failed to start, tuner reports disabled\n");

		printf("Use the device argument 'rtl_tcp=%s:%d' in OsmoSDR "
			"(gr-osmosdr) source\n"
			"to receive samples in GRC and control "
			"parameters (frequency, gain, ...).\n",
			addr, port);

		while (1) {
			printf("listening...\n");
			if (listen(listensocket, 1) == SOCKET_ERROR) {
				fprintf(stderr, "listen() failed\n");
				goto out;
			}

			while (1) {
				FD_ZERO(&readfds);
				FD_SET(listensocket, &readfds);
				tv.tv_sec = 1;
				tv.tv_usec = 0;
				r = select(listensocket + 1, &readfds, NULL, NULL, &tv);
				if (do_exit) {
					goto out;
				}
				else if (r) {
					rlen = sizeof(remote);
					client_socket = accept(listensocket, (struct sockaddr *)&remote, &rlen);
					if (client_socket == SOCKET_ERROR) {
						fprintf(stderr, "accept() failed\n");
						continue;
					}
					break;
				}
			}

			setsockopt(client_socket, SOL_SOCKET, SO_LINGER, (char *)&ling, sizeof(ling));
			//r=5;setsockopt(client_socket, SOL_SOCKET, SO_PRIORITY, (char *)&r, sizeof(int));

			printf("client accepted!\n");

			if (dev == NULL) {
				/* release_when_idle mode: device was released, (re)open and
				   configure it for this client. Never touch an open device. */
				airspy_dev_lock();
				r = airspy_open(&dev);
				if (r == AIRSPY_SUCCESS)
					r = setup_device();

				if (r != AIRSPY_SUCCESS) {
					airspy_dev_unlock();
					if (dev != NULL) {
						airspy_close(dev);
						dev = NULL;
					}
					fprintf(stderr, "device (re)open failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
					closesocket(client_socket);
					client_socket = -1;
					continue;
				}

				airspy_dev_unlock();
			}

			if (identity == 0) {
				memset(&dongle_info, 0, sizeof(dongle_info));
				memcpy(&dongle_info.magic, "RTL0", 4);

				dongle_info.tuner_type = htonl(5);
			} else {
				memcpy(&dongle_info.magic, "ASPY", 4);

				dongle_info.tuner_type = htonl(TUNER_AIRSPY);
				dongle_info.tuner_type |= BitWidth << 16;			// Byte index 7
			}

			dongle_info.tuner_gain_count = htonl(AIRSPY_LINEARITY_GAIN_STEPS);

			r = send(client_socket, (const char *)&dongle_info, sizeof(dongle_info), 0);
			if (sizeof(dongle_info) != r) {
				fprintf(stderr, "failed to send dongle information\n");
				closesocket(client_socket);
				client_socket = -1;
				continue;	// one bad client must not kill the server
			}

			client_gone = 0;	// fresh session for this client
			rx_active = 0;		// command_worker will start rx for this session
			started = 0;		// fresh session: read all tuner registers again

			pthread_attr_init(&attr);
			pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);
			r = pthread_create(&tcp_worker_thread, &attr, tcp_worker, NULL);
			if (r != 0) {
				// No data thread: this session cannot work. Don't join an
				// uncreated thread below.
				fprintf(stderr, "pthread_create(tcp_worker) failed: %s\n", strerror(r));
				pthread_attr_destroy(&attr);
				closesocket(client_socket);
				client_socket = -1;
				continue;
			}
			r = pthread_create(&command_thread, &attr, command_worker, NULL);
			pthread_attr_destroy(&attr);
			if (r != 0) {
				// No command thread: rx never starts and commands are never
				// read. Wake tcp_worker (it may be waiting on cond), join it,
				// then tear the session down.
				fprintf(stderr, "pthread_create(command_worker) failed: %s\n", strerror(r));
				mark_client_gone();
				pthread_join(tcp_worker_thread, &status);
				closesocket(client_socket);
				client_socket = -1;
				continue;
			}

			// rx is started (and owned) by command_worker itself; main only
			// joins the threads and stops the stream below.

			pthread_join(tcp_worker_thread, &status);
			pthread_join(command_thread, &status);

			closesocket(client_socket);
			client_socket = -1;

			if (rx_active) {
				printf("stop rx\n");
				r = airspy_stop_rx(dev);
				if (r != AIRSPY_SUCCESS) {
					fprintf(stderr, "airspy_stop_rx() failed: %s (%d)\n", airspy_error_name((enum airspy_error)r), r);
					flush_buffers();
					// rx may still be running and the device state is
					// untrusted: close it so the next session reopens fresh
					// (the dev == NULL path at the top of the loop). Keeping
					// it and just continuing would leave the next session's
					// airspy_start_rx hitting AIRSPY_ERROR_BUSY.
					airspy_dev_lock();
					airspy_close(dev);
					dev = NULL;
					airspy_dev_unlock();

					// reset the resampler: the next client configures it again
					// (same as the release-when-idle path below)
					pthread_mutex_lock(&resample_mutex);
					iq_resample_destroy(rs_state);
					rs_state = NULL;
					client_rate = 0;
					pthread_mutex_unlock(&resample_mutex);
					continue;	// threads already joined; keep serving
				}
				rx_active = 0;
			}

			flush_buffers();

			if (release_when_idle && dev != NULL) {
				airspy_dev_lock();
				printf("No clients connected, releasing device\n");
				airspy_close(dev);
				dev = NULL;
				airspy_dev_unlock();

				// reset the resampler: the next client configures it again
				pthread_mutex_lock(&resample_mutex);
				iq_resample_destroy(rs_state);
				rs_state = NULL;
				client_rate = 0;
				pthread_mutex_unlock(&resample_mutex);
			}

			// Note: do_exit is deliberately NOT reset here. It is only ever
			// set by the signal handler, and a signal that arrived during
			// this session's teardown must still shut the server down on
			// the next trip through the accept loop.
		}

	out:
		// Stop the control thread first: it reads the device's tuner
		// registers, so it must be joined before the device is closed.
		// (The main do_exit flag does not reach this thread; it uses its
		// own do_exit_thrd_ctrl.)
		do_exit_thrd_ctrl = 1;
		if (ctrl_thread_running)
			pthread_join(thread_ctrl, NULL);

		if (dev != NULL)
			airspy_close(dev);
		airspy_exit();
		closesocket(listensocket);
		// Every close in the accept loop resets client_socket to -1, so this
		// only fires if a session was somehow still open at shutdown. Without
		// the reset a stale fd number could have been reused in between, and
		// we would close an unrelated descriptor.
		if (client_socket != -1)
			closesocket(client_socket);
#ifdef _WIN32
	WSACleanup();
#endif
		printf("bye!\n");
		return r >= 0 ? r : -r;
	}

#ifdef __cplusplus
}
#endif
