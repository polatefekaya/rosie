#!/usr/bin/env bash
# Rosie Human-Simulated Live End-to-End Test Suite (`tests/test_live_human_e2e.sh`)
#
# Drives the ACTUAL LIVE running `rosie.service` daemon on this desktop exactly like a human:
#   1. Starts live chat HUD -> verifies `chat_state == active` AND real compositor ESC bind!
#   2. Sends live chat turns ("What's my name?", "What is my system health?") -> verifies
#      real owner identity (NOT sandbox!), real live telemetry, and encrypted owner chat persistence!
#   3. Exercises the EXACT `Escape` cancellation command (`rosie pause cancel`) -> verifies
#      `chat_state` is removed, compositor `Escape` bind is cleanly unbound (zero leaked binds!),
#      and daemon returns cleanly to `idle`!
#   4. Verifies `rosie audit verify` and `rosie.service` stability, restoring clean state.

set -euo pipefail

PASS=0
FAIL=0
RT_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/rosie"
DATA_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/rosie"
ROSIE_BIN="${ROSIE_BIN:-$HOME/.local/bin/rosie}"

ok()   { echo "  [PASS] $*"; PASS=$((PASS + 1)); }
fail() { echo "  [FAIL] $*" >&2; FAIL=$((FAIL + 1)); }

cleanup() {
    # Never leave a dangling chat session or Escape bind even on failure
    "$ROSIE_BIN" pause cancel >/dev/null 2>&1 || true
}
trap cleanup EXIT

echo "================================================================================"
echo "  ROSIE LIVE HUMAN-SIMULATION END-TO-END TEST SUITE (REAL DAEMON + COMPOSITOR)"
echo "================================================================================"

# 1. Pre-flight daemon health & clean baseline
if systemctl --user is-active --quiet rosie.service; then
    ok "rosie.service is active"
else
    fail "rosie.service is NOT active"
    exit 1
fi

"$ROSIE_BIN" pause cancel >/dev/null 2>&1 || true
sleep 0.4

if [ -f "$RT_DIR/chat_state" ]; then
    fail "stale chat_state still present before test"
else
    ok "clean idle baseline (no stale chat_state)"
fi

# Determine enrolled owner name (fallback "You")
OWNER_NAME="$("$ROSIE_BIN" identity list 2>/dev/null | awk '/role=owner/{print $2; exit}')"
[ -z "$OWNER_NAME" ] && OWNER_NAME="You"
echo "  [INFO] Enrolled owner identity: $OWNER_NAME"

OWNER_CHAT_DIR="$DATA_DIR/chats/$OWNER_NAME"
SANDBOX_CHAT_DIR="$DATA_DIR/chats/sandbox"
PRE_OWNER_COUNT=$(ls "$OWNER_CHAT_DIR"/s_*.jsonl 2>/dev/null | wc -l || echo 0)
PRE_SANDBOX_COUNT=$(ls "$SANDBOX_CHAT_DIR"/s_*.jsonl 2>/dev/null | wc -l || echo 0)

# 2. Open Chat HUD like a human & verify LIVE Hyprland/Hyprlua Escape bind!
"$ROSIE_BIN" chat start >/dev/null 2>&1
sleep 0.6

if [ -f "$RT_DIR/chat_state" ] && grep -q "active" "$RT_DIR/chat_state"; then
    ok "chat-start activated chat_state"
else
    fail "chat-start did not activate $RT_DIR/chat_state"
fi

if command -v hyprctl >/dev/null 2>&1 && [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
    if hyprctl binds -j 2>/dev/null | grep -q "Rosie Chat ESC"; then
        ok "Hyprland/Hyprlua live global Escape bind verified in hyprctl binds -j"
    else
        fail "Escape bind NOT present in hyprctl binds -j while Chat HUD is active!"
    fi
fi

# 3. Live Turn 1: Fast-Path OS Telemetry ("What is my system health?")
"$ROSIE_BIN" chat "What is my system health?" >/dev/null 2>&1
# Wait up to 8s for chat turn to persist under owner
FOUND_SESS=""
for _ in $(seq 1 32); do
    NEW_SESS=$(ls -t "$OWNER_CHAT_DIR"/s_*.jsonl 2>/dev/null | head -n 1 || true)
    CUR_COUNT=$(ls "$OWNER_CHAT_DIR"/s_*.jsonl 2>/dev/null | wc -l || echo 0)
    if [ "$CUR_COUNT" -gt "$PRE_OWNER_COUNT" ] && [ -n "$NEW_SESS" ]; then
        FOUND_SESS="$NEW_SESS"
        break
    fi
    sleep 0.25
done

POST_SANDBOX_COUNT=$(ls "$SANDBOX_CHAT_DIR"/s_*.jsonl 2>/dev/null | wc -l || echo 0)
if [ -n "$FOUND_SESS" ] && [ "$POST_SANDBOX_COUNT" -eq "$PRE_SANDBOX_COUNT" ]; then
    ok "live turn 1 persisted to OWNER vault ($OWNER_NAME), 0 sandbox demotions"
else
    fail "live turn 1 missed owner vault (owner=$FOUND_SESS, sandbox_before=$PRE_SANDBOX_COUNT, sandbox_after=$POST_SANDBOX_COUNT)"
fi

# 4. Live Turn 2: Identity check ("What's my name?") — verify real Qwen + whoami returns OWNER!
"$ROSIE_BIN" chat "What's my name?" >/dev/null 2>&1
# Wait up to 16s for Qwen3.5-9B worker cold-load + response append
PRE_SIZE=$(stat -c %s "$FOUND_SESS" 2>/dev/null || echo 0)
for _ in $(seq 1 64); do
    CUR_SIZE=$(stat -c %s "$FOUND_SESS" 2>/dev/null || echo 0)
    if [ "$CUR_SIZE" -gt "$PRE_SIZE" ]; then
        break
    fi
    sleep 0.25
done

# Build tiny read-only inspector to verify decrypted session content
if [ -n "$FOUND_SESS" ]; then
    REL_KEY="chats/$OWNER_NAME/$(basename "$FOUND_SESS")"
    cat << 'CEOF' > /tmp/rosie_e2e_verify.c
#include "core/rosie_chat_store.h"
#include "core/rosie_pqc.h"
#include "core/rosie_base.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
    if (argc < 3) return 2;
    uint8_t key[32];
    if (rosie_chat_store_load_or_create_key(argv[1], key) != 0) return 3;
    char path[640];
    snprintf(path, sizeof(path), "%s/%s", argv[1], argv[2]);
    size_t len = 0; char *raw = rosie_fs_read_file(path, &len);
    if (!raw) return 4;
    uint8_t *pt = NULL; size_t pt_len = 0;
    bool ok = rosie_pqc_open_envelope(key, (const uint8_t *)argv[2], strlen(argv[2]),
                                      (const uint8_t *)raw, len, &pt, &pt_len);
    free(raw);
    if (!ok) return 5;
    printf("%.*s\n", (int)pt_len, (const char *)pt);
    free(pt);
    return 0;
}
CEOF
    gcc -std=c17 -D_POSIX_C_SOURCE=200809L -Isrc /tmp/rosie_e2e_verify.c \
        src/core/rosie_base.c src/core/rosie_pqc.c src/core/rosie_authz.c \
        src/core/rosie_privacy.c src/core/rosie_chat_store.c \
        -o /tmp/rosie_e2e_verify -lm -lpthread
    DECRYPTED=$(/tmp/rosie_e2e_verify "$DATA_DIR" "$REL_KEY" || true)
    rm -f /tmp/rosie_e2e_verify.c /tmp/rosie_e2e_verify

    if echo "$DECRYPTED" | grep -q "CPU " && echo "$DECRYPTED" | grep -q "RAM "; then
        ok "live turn 1 returned real host CPU/RAM telemetry"
    else
        fail "live turn 1 missing real CPU/RAM telemetry: $DECRYPTED"
    fi

    if echo "$DECRYPTED" | grep -qi "$OWNER_NAME" && ! echo "$DECRYPTED" | grep -qi "role sandbox"; then
        ok "live turn 2 recognized $OWNER_NAME as owner (zero 'role sandbox' bug!)"
    else
        fail "live turn 2 failed owner recognition: $DECRYPTED"
    fi
fi

# 5. Live Escape cancellation (`rosie pause cancel` — exact Escape key binding!)
"$ROSIE_BIN" pause cancel >/dev/null 2>&1
sleep 0.6

if [ ! -f "$RT_DIR/chat_state" ]; then
    ok "Escape (rosie pause cancel) cleanly dismissed chat_state"
else
    fail "Escape left stale chat_state on disk!"
fi

if command -v hyprctl >/dev/null 2>&1 && [ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]; then
    if hyprctl binds -j 2>/dev/null | grep -q "Rosie Chat ESC"; then
        fail "Escape bind LEAKED in hyprctl binds -j after closing Chat HUD!"
    else
        ok "Hyprland/Hyprlua Escape bind cleanly unbound on close (0 leaked binds)"
    fi
fi

# 6. Audit integrity & daemon stability
if "$ROSIE_BIN" audit verify >/dev/null 2>&1; then
    ok "hash-chained audit.jsonl verified intact"
else
    fail "audit.jsonl integrity check failed"
fi

if systemctl --user is-active --quiet rosie.service; then
    ok "rosie.service remained active and crash-free throughout live E2E"
else
    fail "rosie.service crashed during live E2E!"
fi

# Clean up synthetic E2E test session file so user's real history stays spotless
if [ -n "$FOUND_SESS" ] && [ -f "$FOUND_SESS" ]; then
    rm -f "$FOUND_SESS"
fi

echo "--------------------------------------------------------------------------------"
echo "  LIVE HUMAN E2E RESULT: $PASS passed, $FAIL failed"
echo "================================================================================"
[ "$FAIL" -eq 0 ]
