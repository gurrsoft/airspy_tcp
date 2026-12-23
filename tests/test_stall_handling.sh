#!/bin/bash
# Verify the stalled-client fix (CODE_REVIEW priority item 1): a client that
# stops reading (TCP window full, e.g. a network drop without FIN) must not
# hang tcp_worker forever. After ~10 s of a non-writable socket the worker
# declares the client gone, the session tears down, and the server keeps
# serving new clients instead of blocking in pthread_join.
#
# Integration test: requires a live Airspy device (like the other tests/*).
PORT=1234
PASS=0; FAIL=0
TMP=tests/tmp                      # local scratch dir, created per run and removed on exit
mkdir -p "$TMP"
LOG="$TMP/stall_test.log"

srv_up() { stdbuf -oL -eL ./airspy_tcp -v -p $PORT -f 100000000 > "$LOG" 2>&1 & echo $!; }
wait_ready() { for i in $(seq 1 20); do ss -tln 2>/dev/null | grep -q ":$PORT " && return 0; sleep 0.3; done; return 1; }

cleanup() { [ -n "$pid" ] && kill -TERM "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; rm -rf "$TMP"; }
trap cleanup EXIT

echo "A) stalled client is dropped and the server recovers"
: > "$LOG"
pid=$(srv_up); wait_ready

# A client that connects, reads a little, then stops reading. The server's
# TCP send window fills; tcp_worker's select() times out repeatedly and, after
# 10 consecutive timeouts, declares the client gone.
python3 - "$PORT" <<'EOF' &
import socket, sys, time
port = int(sys.argv[1])
s = socket.create_connection(("127.0.0.1", port), timeout=5)
s.sendall(bytes([0x01]) + (100_000_000).to_bytes(4, "big"))  # SET_FREQUENCY
s.recv(65536)          # read dongle info + a bit of IQ, then stop reading
time.sleep(20)         # stall: window fills, server gives up after ~10 s
s.close()
EOF
STALL_CLI=$!

# wait for the stall-detection message (worker gives up after ~10 s)
ok=0
for i in $(seq 1 30); do
    grep -q "client stalled" "$LOG" && { ok=1; break; }
    sleep 0.5
done
if [ $ok = 1 ]; then echo "  OK: stall detected (worker gave up)"; PASS=$((PASS+1));
else echo "  FAIL: stall not detected within 15 s"; FAIL=$((FAIL+1)); fi

# the server must still be alive (not hung in pthread_join)
if ps -p "$pid" >/dev/null 2>&1; then echo "  OK: server still alive"; PASS=$((PASS+1));
else echo "  FAIL: server died"; FAIL=$((FAIL+1)); fi

# give the session teardown a moment, then a fresh client must be served
sleep 2
out=$(python3 tests/rtlsdr_client.py --port $PORT --rate 2048000 --seconds 2 2>&1)
if echo "$out" | grep -q "kS/s"; then
    echo "  OK: second client served after recovery"; PASS=$((PASS+1))
else
    echo "  FAIL: second client got no data"; FAIL=$((FAIL+1))
fi

kill "$STALL_CLI" 2>/dev/null; wait "$STALL_CLI" 2>/dev/null

echo ""
echo "passed: $PASS, failed: $FAIL"
[ $FAIL -eq 0 ]