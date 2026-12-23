#!/bin/bash
# Verify the control-port path (regression cover for the ctrl_thread_fn send
# loop, CODE_REVIEW item 2): a control client is accepted while the device is
# open and receives periodic I2C register reports. Each report is 35 bytes:
# cmd 0x48 (REPORT_I2C_REGS), 0, len 32, then the 32 R820T register bytes.
#
# The send loop's stalled-client timeout is NOT exercised here. The control
# thread sends ~35 bytes every 500 ms (~70 bytes/s), so a stalled client would
# need ~50 min to fill the ~208 KB TCP send buffer before select() ever times
# out — impractical to trigger in a test. That fix mirrors the consecutive-
# timeout counter already covered by tests/test_stall_handling.sh (tcp_worker);
# this test guards the send loop's normal operation instead.
#
# Integration test: requires a live Airspy device (like the other tests/*).
PORT=${PORT:-1280}
PASS=0; FAIL=0
TMP=tests/tmp                      # local scratch dir, created per run and removed on exit
mkdir -p "$TMP"
LOG="$TMP/control_client_test.log"

srv_up() { stdbuf -oL -eL ./airspy_tcp -v -p $PORT -f 100000000 > "$LOG" 2>&1 & echo $!; }
wait_ready() { for i in $(seq 1 20); do ss -tln 2>/dev/null | grep -q ":$PORT " && return 0; sleep 0.3; done; return 1; }

cleanup() { [ -n "$pid" ] && kill -TERM "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; rm -rf "$TMP"; }
trap cleanup EXIT

echo "A) control client is accepted and receives periodic I2C register reports"
: > "$LOG"
pid=$(srv_up); wait_ready

# A control client reads two consecutive reports. The first arrives after the
# ctrl thread's 5 s settle sleep; reports then repeat every 500 ms.
out=$(python3 - "$PORT" <<'EOF'
import socket, sys
port = int(sys.argv[1])
ctrl = port + 1  # control port = data port + 1

def read_report(s):
    # Each report is exactly 35 bytes; TCP is a stream, so accumulate.
    buf = b''
    while len(buf) < 35:
        d = s.recv(35 - len(buf))
        if not d:
            return buf
        buf += d
    return buf

def valid(r):
    return len(r) == 35 and r[0] == 0x48 and r[2] == 32

try:
    s = socket.create_connection(("127.0.0.1", ctrl), timeout=15)
    s.settimeout(15)
    r1 = read_report(s)
    r2 = read_report(s)
    print("OK" if valid(r1) and valid(r2) else f"BAD r1={len(r1)} r2={len(r2)}")
    s.close()
except OSError as e:
    print(f"CONNECT_FAIL {e}")
EOF
)
if [ "$out" = "OK" ]; then
    echo "  OK: received two valid I2C register reports"; PASS=$((PASS+1))
else
    echo "  FAIL: $out"; FAIL=$((FAIL+1))
fi

if grep -q "Control client accepted!" "$LOG"; then
    echo "  OK: server logged 'Control client accepted!'"; PASS=$((PASS+1))
else
    echo "  FAIL: no 'Control client accepted!' in log"; FAIL=$((FAIL+1))
fi

if ps -p "$pid" >/dev/null 2>&1; then
    echo "  OK: server still alive"; PASS=$((PASS+1))
else
    echo "  FAIL: server died"; FAIL=$((FAIL+1))
fi

echo ""
echo "passed: $PASS, failed: $FAIL"
[ $FAIL -eq 0 ]