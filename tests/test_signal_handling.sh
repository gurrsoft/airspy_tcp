#!/bin/bash
# Verify the do_exit/client_gone fix: signals must never be swallowed.
PORT=1270
PASS=0; FAIL=0
TMP=tests/tmp                      # local scratch dir, created per run and removed on exit
mkdir -p "$TMP"
cleanup() { rm -rf "$TMP"; }
trap cleanup EXIT

srv_up() { stdbuf -oL -eL ./airspy_tcp -v -p $PORT -f 100000000 > "$TMP"/sig_test.log 2>&1 & echo $!; }
wait_ready() { for i in $(seq 1 20); do ss -tln 2>/dev/null | grep -q ":$PORT " && return 0; sleep 0.3; done; return 1; }

echo "A) SIGTERM on idle server"
pid=$(srv_up); wait_ready
kill -TERM $pid
# poll for exit instead of a fixed sleep
ok=0
for j in $(seq 1 10); do ps -p $pid >/dev/null 2>&1 || { ok=1; break; }; sleep 0.3; done
if [ $ok = 1 ]; then echo "  OK: exited"; PASS=$((PASS+1)); else echo "  FAIL: still alive"; FAIL=$((FAIL+1)); fi
wait $pid 2>/dev/null

echo "B) SIGTERM immediately after client disconnect (the race)"
for i in 1 2 3; do
    pid=$(srv_up); wait_ready
    python3 tests/rtlsdr_client.py --port $PORT --rate 2048000 --seconds 1 --quiet >/dev/null 2>&1
    # client just closed; signal NOW, while the server tears down the session
    kill -TERM $pid
    ok=0
    for j in $(seq 1 10); do ps -p $pid >/dev/null 2>&1 || { ok=1; break; }; sleep 0.3; done
    if [ $ok = 1 ]; then echo "  run $i: OK (exited)"; PASS=$((PASS+1)); else echo "  run $i: FAIL (hung)"; FAIL=$((FAIL+1)); kill -9 $pid 2>/dev/null; fi
    wait $pid 2>/dev/null
done

echo "C) SIGTERM during an active client session"
pid=$(srv_up); wait_ready
python3 tests/rtlsdr_client.py --port $PORT --rate 2048000 --seconds 30 --quiet >/dev/null 2>&1 &
CLI=$!
sleep 2
kill -TERM $pid
ok=0
for j in $(seq 1 10); do ps -p $pid >/dev/null 2>&1 || { ok=1; break; }; sleep 0.3; done
if [ $ok = 1 ]; then echo "  OK: exited"; PASS=$((PASS+1)); else echo "  FAIL: hung"; FAIL=$((FAIL+1)); kill -9 $pid 2>/dev/null; fi
kill $CLI 2>/dev/null; wait $CLI 2>/dev/null; wait $pid 2>/dev/null

echo "D) client disconnects, server survives and serves a second client"
pid=$(srv_up); wait_ready
python3 tests/rtlsdr_client.py --port $PORT --rate 2048000 --seconds 2 --quiet >/dev/null 2>&1
sleep 1
if ps -p $pid >/dev/null 2>&1; then
    out=$(python3 tests/rtlsdr_client.py --port $PORT --rate 2048000 --seconds 2 2>&1)
    if echo "$out" | grep -q "kS/s"; then echo "  OK: second client served"; PASS=$((PASS+1)); else echo "  FAIL: second client got no data"; FAIL=$((FAIL+1)); fi
else
    echo "  FAIL: server died after first client"; FAIL=$((FAIL+1))
fi
kill -TERM $pid; wait $pid 2>/dev/null

echo ""
echo "passed: $PASS, failed: $FAIL"
[ $FAIL -eq 0 ]
