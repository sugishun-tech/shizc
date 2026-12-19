#!/bin/sh
# SPDX-License-Identifier: BSD-3-Clause
# Optional headless integration test against a real private ibus-daemon.
# No display server is needed: the client implements the IBus input-context API.
# Exit 77 means an unavailable prerequisite, never a passing input test.
set -eu

if [ "${1-}" = --inside ]; then
    shift
    test_root=$1
    daemon=$2
    client=$3
    daemon_pid=
    cleanup_daemon() {
        trap '' HUP INT TERM
        if [ -n "$daemon_pid" ]; then
            # ibus-daemon creates its own process group (including its engines).
            kill -TERM "-$daemon_pid" 2>/dev/null || kill -TERM "$daemon_pid" 2>/dev/null || :
            remaining=20
            while kill -0 "$daemon_pid" 2>/dev/null && [ "$remaining" -gt 0 ]; do
                sleep 0.05
                remaining=$((remaining-1))
            done
            kill -KILL "-$daemon_pid" 2>/dev/null || :
            kill -KILL "$daemon_pid" 2>/dev/null || :
            wait "$daemon_pid" 2>/dev/null || :
        fi
    }
    trap cleanup_daemon 0
    trap 'exit 1' HUP INT TERM
    "$daemon" --single --emoji-extension=disable --cache=none --timeout=5000 --verbose \
        --address="unix:path=$test_root/runtime/ibus.sock" >"$test_root/daemon.log" 2>&1 &
    daemon_pid=$!
    remaining=100
    while [ ! -s "$IBUS_ADDRESS_FILE" ]; do
        if ! kill -0 "$daemon_pid" 2>/dev/null; then
            printf '%s\n' 'FAIL: private ibus-daemon exited before publishing its address' >&2
            exit 1
        fi
        if [ "$remaining" -eq 0 ]; then
            printf '%s\n' 'FAIL: private ibus-daemon did not publish its address within 5 seconds' >&2
            exit 1
        fi
        sleep 0.05
        remaining=$((remaining-1))
    done
    "$client"
    exit 0
fi

if [ "$#" -ne 3 ]; then
    printf '%s\n' 'Usage: test_desktop.sh TEST_CLIENT ENGINE DICTIONARY' >&2
    exit 2
fi
for tool in dbus-run-session dbus-daemon timeout mktemp realpath; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'SKIP: required test program is unavailable: %s\n' "$tool" >&2
        exit 77
    fi
done
daemon=${SHIZC_TEST_IBUS_DAEMON:-ibus-daemon}
if ! daemon=$(command -v "$daemon"); then
    printf '%s\n' 'SKIP: ibus-daemon is unavailable (set SHIZC_TEST_IBUS_DAEMON for a staged build)' >&2
    exit 77
fi
if [ ! -x "$1" ] || [ ! -x "$2" ] || [ ! -r "$3" ]; then
    printf '%s\n' 'FAIL: build the test client, production engine and dictionary before running this test' >&2
    exit 1
fi
client=$(realpath "$1")
engine=$(realpath "$2")
dictionary=$(realpath "$3")
runner=$(realpath "$0")
daemon=$(realpath "$daemon")
# Use a short, mode-0700 path suitable for sockaddr_un and D-Bus address syntax.
test_root=$(mktemp -d /tmp/shizc-desktop.XXXXXXXX)
trap 'rm -rf "$test_root"' 0
trap 'exit 1' HUP INT TERM
mkdir -m 700 "$test_root/home" "$test_root/config" "$test_root/data" \
    "$test_root/cache" "$test_root/runtime" "$test_root/component"
"$client" --preflight "$test_root/runtime/preflight.sock"
if [ -n "${SHIZC_TEST_COMPONENT:-}" ]; then
    cp "$SHIZC_TEST_COMPONENT" "$test_root/component/shizc.xml"
else
    "$client" --write-component "$engine" "$dictionary" "$test_root/component/shizc.xml"
fi

# These environment variables and daemon flags are supported by IBus itself.
# IBUS_COMPONENT_PATH replaces the default component directories. The daemon
# writes IBUS_ADDRESS_FILE; the client AND the spawned engine must discover it.
# Never export IBUS_ADDRESS, which would hide the original startup regression.
unset IBUS_ADDRESS IBUS_USE_PORTAL DISPLAY WAYLAND_DISPLAY DBUS_STARTER_ADDRESS DBUS_STARTER_BUS_TYPE
status=0
env HOME="$test_root/home" XDG_CONFIG_HOME="$test_root/config" \
    XDG_DATA_HOME="$test_root/data" XDG_CACHE_HOME="$test_root/cache" \
    XDG_RUNTIME_DIR="$test_root/runtime" IBUS_COMPONENT_PATH="$test_root/component" \
    IBUS_ADDRESS_FILE="$test_root/address" GSETTINGS_BACKEND=memory \
    timeout --signal=TERM --kill-after=5s 40s \
    dbus-run-session -- sh "$runner" --inside "$test_root" "$daemon" "$client" || status=$?
if [ "$status" -ne 0 ]; then
    printf 'FAIL: private real-daemon test exited with status %s\n' "$status" >&2
    if [ -f "$test_root/daemon.log" ]; then cat "$test_root/daemon.log" >&2; fi
    exit 1
fi
