#!/usr/bin/env bash
# test_transfer.sh — End-to-end arqft transfer test.
#
# Tests:
#   1. Basic loopback transfer (no artificial loss)
#   2. Transfer under 5% simulated packet loss via tc-netem
#   3. Transfer under 10% simulated packet loss
#
# Requires: dd, md5sum, tc (iproute2), sudo for tc commands.
# Usage: bash tests/test_transfer.sh
#        or: make test

set -euo pipefail

SENDER=./sender
RECEIVER=./receiver
INPUT=/tmp/rudp_test_input
OUTPUT=/tmp/rudp_test_output
SIZE_MB=2

RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

pass() { echo -e "${GREEN}[PASS]${NC} $1"; }
fail() { echo -e "${RED}[FAIL]${NC} $1"; FAILED=$((FAILED+1)); }
FAILED=0

# Ensure binaries exist
[ -x "$SENDER" ]   || { echo "Build first: make"; exit 1; }
[ -x "$RECEIVER" ] || { echo "Build first: make"; exit 1; }

tc_cleanup() {
    sudo tc qdisc del dev lo root 2>/dev/null || true
}
trap tc_cleanup EXIT

run_test() {
    local label=$1
    local loss=$2    # e.g. "0%" or "5%"

    echo ""
    echo "=== Test: $label ==="

    # Generate random test file
    dd if=/dev/urandom of="$INPUT" bs=1M count=$SIZE_MB 2>/dev/null
    INPUT_MD5=$(md5sum "$INPUT" | cut -d' ' -f1)
    rm -f "$OUTPUT"

    # Apply netem loss if requested
    tc_cleanup
    if [ "$loss" != "0%" ]; then
        sudo tc qdisc add dev lo root netem loss "$loss"
        echo "  [net] simulating $loss packet loss on loopback"
    fi

    # Start receiver in background
    "$RECEIVER" 127.0.0.1 "$OUTPUT" &
    RECV_PID=$!
    sleep 0.3   # give receiver time to bind

    # Run sender
    "$SENDER" 127.0.0.1 "$INPUT" || true

    wait $RECV_PID 2>/dev/null || true
    tc_cleanup

    if [ ! -f "$OUTPUT" ]; then
        fail "$label — output file not created"
        return
    fi

    OUTPUT_MD5=$(md5sum "$OUTPUT" | cut -d' ' -f1)
    if [ "$INPUT_MD5" = "$OUTPUT_MD5" ]; then
        pass "$label — MD5 match (0% data loss verified)"
    else
        fail "$label — MD5 mismatch (data corruption detected)"
        echo "  expected: $INPUT_MD5"
        echo "  got:      $OUTPUT_MD5"
    fi
}

run_test "No packet loss (baseline)"    "0%"
run_test "5% packet loss  (netem)"     "5%"
run_test "10% packet loss (netem)"     "10%"

echo ""
if [ "$FAILED" -eq 0 ]; then
    echo -e "${GREEN}All tests passed.${NC}"
    exit 0
else
    echo -e "${RED}$FAILED test(s) failed.${NC}"
    exit 1
fi
