#!/bin/bash
#
# Integration test matrix for airspy_tcp -Q resampling mode.
# Requires a connected Airspy device. Run from the project root:
#
#	bash tests/test_rate_matrix.sh
#
# Each case starts a fresh server, connects the test client (tests/rtlsdr_client.py),
# captures a few seconds of IQ, and reports the measured sample rate plus the
# relevant server log lines (hw rate switch, resampling ratio, errors).

PORT=${PORT:-1250}
SECS=${SECS:-3}		# 3 s is plenty for the +/-1% rate assertions; override for longer captures
TMP=tests/tmp			# local scratch dir, created per run and removed on exit
mkdir -p "$TMP"

wait_ready() { for i in $(seq 1 20); do ss -tln 2>/dev/null | grep -q ":$PORT " && return 0; sleep 0.3; done; return 1; }

cleanup() {
	[ -n "$pid" ] && kill "$pid" 2>/dev/null
	wait "$pid" 2>/dev/null
	pid=
}
# cleanup() also runs between test cases, so the scratch dir is only
# removed by the exit trap, not by cleanup itself
trap 'cleanup; rm -rf "$TMP"' EXIT

run_test() {
	local desc="$1"; local rate="$2"; shift 2
	cleanup
	sleep 1		# give the previous server time to release the USB device
	stdbuf -oL -eL ./airspy_tcp -v -Q 2 -p "$PORT" -f 100000000 "$@" \
		> "$TMP"/mt_srv.log 2>&1 &
	pid=$!
	wait_ready

	local out
	out=$(python3 tests/rtlsdr_client.py --port "$PORT" --freq 100000000 \
		--rate "$rate" --seconds "$SECS" --out "$TMP"/mt_cap.int8 2>&1)
	local measured
	measured=$(echo "$out" | grep -oE '[0-9.]+ kS/s' | head -1)
	local srv
	srv=$(grep -E "switching hw sample rate|resampling |not supported|warning: upsampling|failed" "$TMP"/mt_srv.log | tr '\n' '; ')
	[ -z "$measured" ] && measured="NO DATA"

	printf "%-42s req=%-8s got=%-14s | %s\n" "$desc" "$rate" "$measured" "$srv"
	if [ -z "$measured" ]; then
		echo "  client output: $out"
		echo "  server log tail: $(tail -3 "$TMP"/mt_srv.log | tr '\n' ' ')"
	fi
}

echo "=== -Q 2, no -s (automatic hw rate selection) ==="
run_test "client 2048000, expect hw 4096000 (2/1)" 2048000
run_test "client 2000000, expect hw 3000000 (3/2)" 2000000
run_test "client 4000000, expect hw 6000000 (3/2)" 4000000
run_test "client 1024000, expect hw 4096000 (4/1)" 1024000
run_test "client 250000, expect hw 3000000 fallback" 250000
run_test "client 8000000, expect 'not supported' error" 8000000

echo ""
echo "=== -Q 2 with -s 3000000 (fixed hw rate) ==="
run_test "client 4000000, upsampling 3M->4M warning" 4000000 -s 3000000
run_test "client 2400000, downsampling 3M->2.4M" 2400000 -s 3000000