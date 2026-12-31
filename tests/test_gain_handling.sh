#!/bin/bash
# Verify gain control: AGC/manual switching, linearity index mapping, no dead output.
# Requires a connected Airspy device.
PORT=1281
PASS=0; FAIL=0
TMP=tests/tmp
mkdir -p "$TMP"
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT

srv_up() { stdbuf -oL -eL ./airspy_tcp -v -p $PORT -f 100000000 > "$TMP"/gain_test.log 2>&1 & echo $!; }
wait_ready() { for i in $(seq 1 20); do ss -tln 2>/dev/null | grep -q ":$PORT " && return 0; sleep 0.3; done; return 1; }
# The device-dependent startup rate (first supported rate), read from the
# server's verbose log. The client's 5% check needs a rate the server streams
# exactly; without -Q, requests for rates the device does not support are
# rejected outright and the device keeps its current rate.
startup_rate() { sed -n 's/.*setting starting samplerate to: \([0-9]*\).*/\1/p' "$1" | head -1; }

echo "A) Server starts with AGC enabled (-g 0)"
pid=$(srv_up); wait_ready
RATE=$(startup_rate "$TMP"/gain_test.log)
# Connect a client at the device's startup rate, capture 1s, verify data
# flows (exit code 0 = success)
if python3 tests/rtlsdr_client.py --port $PORT --rate "$RATE" --seconds 1 --quiet; then
    echo "  OK: data received with AGC"; PASS=$((PASS+1))
else
    echo "  FAIL: no data with AGC"; FAIL=$((FAIL+1))
fi
kill -TERM $pid; wait $pid 2>/dev/null
sleep 2

echo "B) Server starts with manual gain (-g 100 = 10 dB)"
./airspy_tcp -v -p $PORT -f 100000000 -g 100 > "$TMP"/gain_manual.log 2>&1 &
pid=$!
wait_ready
# Check verbose log for gain setting
if grep -q "Tuner gain set to" "$TMP"/gain_manual.log; then
    echo "  OK: verbose log shows gain setting"; PASS=$((PASS+1))
else
    echo "  FAIL: no gain setting in log"; FAIL=$((FAIL+1))
fi
# Capture data at the device's startup rate
RATE=$(startup_rate "$TMP"/gain_manual.log)
if python3 tests/rtlsdr_client.py --port $PORT --rate "$RATE" --seconds 1 --quiet; then
    echo "  OK: data received with manual gain"; PASS=$((PASS+1))
else
    echo "  FAIL: no data with manual gain"; FAIL=$((FAIL+1))
fi
kill -TERM $pid; wait $pid 2>/dev/null
sleep 2

echo "C) SET_GAIN_MODE switches between AGC and manual"
pid=$(srv_up); wait_ready
# Send SET_GAIN_MODE(0) = AGC on, then (1) = manual, then capture
python3 - <<'PYEOF'
import socket, struct, time, sys
s = socket.create_connection(("127.0.0.1", 1281), timeout=5)
s.settimeout(5)
# AGC on
s.sendall(struct.pack(">BI", 0x03, 0))
time.sleep(0.5)
# Drain
for _ in range(5):
    try: s.recv(65536)
    except: break
# Manual
s.sendall(struct.pack(">BI", 0x03, 1))
time.sleep(0.5)
# Set gain index 10
s.sendall(struct.pack(">BI", 0x0D, 10))
time.sleep(0.5)
# Capture 1s
total = 0
end = time.time() + 1
while time.time() < end:
    try:
        buf = s.recv(65536)
        if not buf: break
        total += len(buf)
    except: break
s.close()
if total > 10000:
    print("OK")
    sys.exit(0)
else:
    print("FAIL")
    sys.exit(1)
PYEOF
if [ $? -eq 0 ]; then
    echo "  OK: gain mode switching works"; PASS=$((PASS+1))
else
    echo "  FAIL: gain mode switching failed"; FAIL=$((FAIL+1))
fi
kill -TERM $pid; wait $pid 2>/dev/null
sleep 2

echo "D) SET_TUNER_GAIN_BY_INDEX clamping (SDR++ sends up to 28)"
pid=$(srv_up); wait_ready
# Send out-of-range index (28), should clamp to 21 and server should survive
python3 - <<'PYEOF'
import socket, struct, time, sys
s = socket.create_connection(("127.0.0.1", 1281), timeout=5)
s.settimeout(5)
s.sendall(struct.pack(">BI", 0x0D, 28))  # SDR++ max slider value
time.sleep(0.5)
# Capture 0.5s to see if server is still alive
total = 0
end = time.time() + 0.5
while time.time() < end:
    try:
        buf = s.recv(65536)
        if not buf: break
        total += len(buf)
    except: break
s.close()
# Server should still be running and producing data (clamped to 21)
if total > 5000:
    print("OK")
    sys.exit(0)
else:
    print("FAIL")
    sys.exit(1)
PYEOF
if [ $? -eq 0 ]; then
    echo "  OK: out-of-range index clamped, server survives"; PASS=$((PASS+1))
else
    echo "  FAIL: clamping failed"; FAIL=$((FAIL+1))
fi
kill -TERM $pid; wait $pid 2>/dev/null
sleep 2

echo "E) SET_AGC_MODE (0x08) is a no-op (matches rtl-sdr)"
pid=$(srv_up); wait_ready
# Send SET_AGC_MODE(1), should not crash, server keeps working
python3 - <<'PYEOF'
import socket, struct, time, sys
s = socket.create_connection(("127.0.0.1", 1281), timeout=5)
s.settimeout(5)
s.sendall(struct.pack(">BI", 0x01, 100000000))  # freq
s.sendall(struct.pack(">BI", 0x02, 2048000))    # rate
s.sendall(struct.pack(">BI", 0x08, 1))          # SET_AGC_MODE
time.sleep(0.5)
# Capture 0.5s
total = 0
end = time.time() + 0.5
while time.time() < end:
    try:
        buf = s.recv(65536)
        if not buf: break
        total += len(buf)
    except: break
s.close()
if total > 5000:
    print("OK")
    sys.exit(0)
else:
    print("FAIL")
    sys.exit(1)
PYEOF
if [ $? -eq 0 ]; then
    echo "  OK: SET_AGC_MODE no-op, server survives"; PASS=$((PASS+1))
else
    echo "  FAIL: SET_AGC_MODE caused crash"; FAIL=$((FAIL+1))
fi
kill -TERM $pid; wait $pid 2>/dev/null

echo ""
echo "passed: $PASS, failed: $FAIL"
[ $FAIL -eq 0 ]