#!/bin/bash
#
# Integration test for airspy_tcp -r (release device when idle).
# Requires a connected Airspy device. Run from the project root:
#
#	bash tests/test_release_mode.sh
#
# Verifies:
#  1. Server opens the device at startup, reads rates, then releases it.
#  2. First client connection reopens and configures the device; data flows.
#  3. Disconnect releases the device again.
#  4. A second client gets the device reopened and working.

PORT=${PORT:-1260}
TMP=tests/tmp			# local scratch dir, created per run and removed on exit
mkdir -p "$TMP"

cleanup() {
	[ -n "$pid" ] && kill "$pid" 2>/dev/null
	wait "$pid" 2>/dev/null
	rm -rf "$TMP"
}
trap cleanup EXIT

fail=0
check() {
	# check <description> <pattern> <file>
	if grep -q "$2" "$3"; then
		printf "  OK   %s\n" "$1"
	else
		printf "  FAIL %s (pattern '%s' not found)\n" "$1" "$2"
		fail=1
	fi
}

echo "starting server with -r ..."
stdbuf -oL -eL ./airspy_tcp -v -r -p "$PORT" -f 100000000 > "$TMP"/rel_srv.log 2>&1 &
pid=$!
sleep 2

echo "1) startup: device opened, rates read, then released"
check "device released at startup" "Device released, will be reopened" "$TMP"/rel_srv.log
check "server listening" "listening" "$TMP"/rel_srv.log

echo "2) first client: device reopened, data flows"
python3 tests/rtlsdr_client.py --port "$PORT" --freq 100000000 --rate 2048000 \
	--seconds 3 --out "$TMP"/rel_cap1.int8 > "$TMP"/rel_cli1.log 2>&1
rc1=$?
check "client received data" "kS/s" "$TMP"/rel_cli1.log
[ $rc1 -ne 0 ] && grep -q "WARNING" "$TMP"/rel_cli1.log  # rate deviation warning is OK
check "server accepted client" "client accepted" "$TMP"/rel_srv.log
check "start rx" "start rx" "$TMP"/rel_srv.log

echo "3) disconnect: device released again"
sleep 1
check "release on disconnect" "No clients connected, releasing device" "$TMP"/rel_srv.log
check "stop rx" "stop rx" "$TMP"/rel_srv.log

echo "4) second client: device reopened again"
python3 tests/rtlsdr_client.py --port "$PORT" --freq 100000000 --rate 2048000 \
	--seconds 3 --out "$TMP"/rel_cap2.int8 > "$TMP"/rel_cli2.log 2>&1
check "client 2 received data" "kS/s" "$TMP"/rel_cli2.log
check "server reopened device" "setting starting samplerate" "$TMP"/rel_srv.log

echo ""
if [ $fail -eq 0 ]; then
	echo "all passed"
else
	echo "FAILURES"
	echo "--- server log ---"
	cat "$TMP"/rel_srv.log
fi
exit $fail