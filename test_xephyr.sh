#!/bin/bash
# test_xephyr.sh — YutaniDE integration test pipeline using Xephyr
#
# Usage:  ./test_xephyr.sh
# Deps:   Xephyr (xserver-xephyr), xterm, xclock, flatpak (org.gimp.GIMP)
# Opt:    xdotool (window interaction tests), scrot or imagemagick (screenshot)
#
# The Xephyr session stays open after all tests finish.
# Press Enter (or Ctrl-C) to close it.

set -uo pipefail

DISPLAY_NUM=98
TEST_DISPLAY=":$DISPLAY_NUM"
SOCKET="/tmp/.X11-unix/X$DISPLAY_NUM"
LOCK="/tmp/.X$DISPLAY_NUM-lock"
SCREENSHOT="/tmp/yutani_test_$(date +%s).png"

XE_PID=""
WM_PID=""
PASS=0
FAIL=0
SKIP=0

# ── helpers ────────────────────────────────────────────────────────────────────

ts()   { date +"%H:%M:%S.%3N"; }
info() { echo "  $(ts)  $*"; }
pass() { PASS=$((PASS+1)); echo "  $(ts)  [PASS] $*"; }
fail() { FAIL=$((FAIL+1)); echo "  $(ts)  [FAIL] $*"; }
skip() { SKIP=$((SKIP+1)); echo "  $(ts)  [SKIP] $*"; }

# Full xwininfo tree with titles, classes, geometry
dump_tree() {
    local label="${1:-}"
    echo ""
    [ -n "$label" ] && echo "  ── X window tree — $label ($TEST_DISPLAY) ──────────────" \
                     || echo "  ── X window tree ($TEST_DISPLAY) ──────────────────────────────"
    DISPLAY="$TEST_DISPLAY" xwininfo -root -tree 2>/dev/null \
        | sed 's/^/    /' \
        || echo "    (xwininfo failed)"
    echo "  ───────────────────────────────────────────────────────────────"
    echo ""
}

# Count direct children of root that are WM frame windows.
# Frames are direct root children with no name and no WM_CLASS.
# We parse only lines at depth 2 (9 spaces of indent in xwininfo output).
count_framed() {
    # xwininfo indents direct root children with exactly 9 spaces ("         0x...")
    DISPLAY="$TEST_DISPLAY" xwininfo -root -tree 2>/dev/null \
        | grep -c '^         0x.*has no name' \
        || echo 0
}

# Window that currently holds input focus
dump_focus() {
    echo ""
    echo "  ── Input focus ──────────────────────────────────────────────"
    if command -v xdotool &>/dev/null; then
        # getactivewindow reads _NET_ACTIVE_WINDOW (EWMH — our WM doesn't set it).
        # getwindowfocus reads the real X focus via XGetInputFocus instead.
        local fid
        fid=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowfocus 2>/dev/null || true)
        if [ -n "$fid" ] && [ "$fid" != "0" ]; then
            local fname fgeom
            fname=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowname    "$fid" 2>/dev/null || echo "?")
            fgeom=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowgeometry "$fid" 2>/dev/null || echo "?")
            echo "    id=$fid  name=\"$fname\""
            echo "$fgeom" | sed 's/^/    /'
        else
            echo "    (no focused window)"
        fi
    else
        echo "    (xdotool not available)"
    fi
    echo "  ─────────────────────────────────────────────────────────────"
    echo ""
}

# wait_for <seconds> <condition>  — polls every 0.3 s
wait_for() {
    local timeout=$1; shift
    local waited=0
    while ! eval "$*" > /dev/null 2>&1; do
        sleep 0.3; waited=$((waited+1))
        [ "$waited" -ge "$((timeout * 10 / 3))" ] && return 1
    done
    return 0
}

# Print summary, leave Xephyr running, wait for Enter
finish() {
    echo ""
    echo "════════════════════════════════════════════════════════════════"
    echo "  Test run complete"
    printf "  PASS: %d  FAIL: %d  SKIP: %d\n" "$PASS" "$FAIL" "$SKIP"
    echo "════════════════════════════════════════════════════════════════"
    echo ""
    if [ -n "$XE_PID" ] && ps -p "$XE_PID" > /dev/null 2>&1; then
        echo "  Xephyr is still running (PID $XE_PID) — session left open."
        echo "  WM PID: ${WM_PID:-gone}"
        echo ""
        echo "  Press Enter to close Xephyr and exit, or Ctrl-C to leave it."
        read -r _
        kill "$WM_PID" 2>/dev/null || true
        sleep 0.2
        kill "$XE_PID" 2>/dev/null || true
        sleep 0.3
        if [ -f "$LOCK" ]; then
            LPID=$(tr -d '[:space:]' < "$LOCK")
            ps -p "$LPID" > /dev/null 2>&1 || rm -f "$LOCK" "$SOCKET"
        fi
    fi
    [ "$FAIL" -eq 0 ] && exit 0 || exit 1
}

# Ctrl-C: print summary and leave Xephyr open (user can kill it themselves)
on_interrupt() {
    echo ""
    echo "  Interrupted — Xephyr (PID $XE_PID) left running."
    echo "  Kill with:  kill $XE_PID"
    printf "\n  PASS: %d  FAIL: %d  SKIP: %d\n" "$PASS" "$FAIL" "$SKIP"
    exit 130
}

wait_for_socket() {
    local waited=0
    while [ ! -S "$SOCKET" ]; do
        sleep 0.2; waited=$((waited+1))
        if [ "$waited" -ge 30 ]; then
            fail "Xephyr socket did not appear within 6 s"; exit 1
        fi
    done
}

# ── pre-flight ─────────────────────────────────────────────────────────────────

echo "=== YutaniDE Xephyr Test Suite ==="
echo ""

command -v Xephyr &>/dev/null \
    || { echo "ERROR: Xephyr not found (sudo apt install xserver-xephyr)"; exit 1; }

if [ -f "$LOCK" ]; then
    LPID=$(tr -d '[:space:]' < "$LOCK")
    if ps -p "$LPID" > /dev/null 2>&1; then
        echo "ERROR: display $TEST_DISPLAY already in use by PID $LPID"; exit 1
    else
        info "Removing stale lock (dead PID $LPID)..."
        rm -f "$LOCK" "$SOCKET"
    fi
fi

trap on_interrupt INT

# ── 1. Build ───────────────────────────────────────────────────────────────────

echo "[1/6] Building..."
mkdir -p build
if (cd build \
        && cmake .. -DCMAKE_BUILD_TYPE=Debug -DYUTANI_TESTS=ON > /dev/null 2>&1 \
        && make -j"$(nproc)" 2>&1 \
        && cp yutani ../); then
    pass "Build succeeded"
else
    fail "Build failed — aborting"; exit 1
fi

# ── 2. Start Xephyr ────────────────────────────────────────────────────────────

echo ""
echo "[2/6] Starting Xephyr on $TEST_DISPLAY (1920x1080)..."
Xephyr -br -ac -noreset -screen 1920x1080 -dpi 96 "$TEST_DISPLAY" 2>/dev/null &
XE_PID=$!
wait_for_socket
pass "Xephyr running  (PID $XE_PID)"

# ── 3. Start WM ───────────────────────────────────────────────────────────────

echo ""
echo "[3/6] Starting YutaniDE..."
DISPLAY="$TEST_DISPLAY" ./yutani 2>&1 | sed 's/^/  [wm] /' &
WM_PID=$!
sleep 0.5

if ps -p "$WM_PID" > /dev/null 2>&1; then
    pass "WM started  (PID $WM_PID)"
else
    fail "WM crashed on startup — aborting"; finish
fi

dump_tree "startup — taskbar only"

# ── 4. Basic window tests ─────────────────────────────────────────────────────

echo "[4/6] Basic window tests..."

# xclock — stable title, simple single window
echo ""
info "Launching xclock..."
DISPLAY="$TEST_DISPLAY" xclock -title "YutaniClock" 2>/dev/null &
XCLOCK_PID=$!

if wait_for 4 "DISPLAY=$TEST_DISPLAY xwininfo -root -tree 2>/dev/null | grep -q 'xclock\|XClock\|YutaniClock'"; then
    pass "xclock appeared in X tree  (PID=$XCLOCK_PID)"
else
    fail "xclock not found in X tree after 4 s"
fi
ps -p "$WM_PID" > /dev/null 2>&1 && pass "WM stable after xclock" \
                                  || { fail "WM crashed after xclock"; finish; }
dump_tree "after xclock"

# xterm — slower to map, title gets overridden by shell; match by class
echo ""
info "Launching xterm..."
DISPLAY="$TEST_DISPLAY" xterm 2>/dev/null &
XTERM_PID=$!

if wait_for 6 "DISPLAY=$TEST_DISPLAY xwininfo -root -tree 2>/dev/null | grep -q '\"XTerm\"'"; then
    pass "xterm appeared in X tree  (PID=$XTERM_PID)"
else
    fail "xterm (class XTerm) not found in X tree after 6 s"
fi
ps -p "$WM_PID" > /dev/null 2>&1 && pass "WM stable after xterm" \
                                  || { fail "WM crashed after xterm"; finish; }
dump_tree "after xterm"

# xdotool interaction
echo ""
if command -v xdotool &>/dev/null; then
    info "xdotool available — running interaction tests"

    ALL_XTERM=$(DISPLAY="$TEST_DISPLAY"  xdotool search --class XTerm  2>/dev/null || true)
    ALL_XCLOCK=$(DISPLAY="$TEST_DISPLAY" xdotool search --class XClock 2>/dev/null || true)
    info "XTerm  IDs: $(echo "$ALL_XTERM"  | tr '\n' ' ')"
    info "XClock IDs: $(echo "$ALL_XCLOCK" | tr '\n' ' ')"

    WIN_ID=$(echo "$ALL_XTERM" | head -1)
    if [ -n "$WIN_ID" ]; then
        WIN_NAME=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowname    "$WIN_ID" 2>/dev/null || echo "?")
        WIN_GEOM=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowgeometry "$WIN_ID" 2>/dev/null || echo "?")
        pass "xdotool found XTerm  id=$WIN_ID  name=\"$WIN_NAME\""
        info "  geometry: $WIN_GEOM"

        if DISPLAY="$TEST_DISPLAY" xdotool windowfocus --sync "$WIN_ID" 2>/dev/null; then
            # getwindowfocus reads XGetInputFocus — works without EWMH
            FOCUSED=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowfocus 2>/dev/null || echo "?")
            FNAME=$(DISPLAY="$TEST_DISPLAY"   xdotool getwindowname "$FOCUSED" 2>/dev/null || echo "?")
            pass "xdotool windowfocus  focused=$FOCUSED  name=\"$FNAME\""
        else
            fail "xdotool windowfocus failed"
        fi
        dump_focus
    else
        fail "xdotool: no XTerm window found"
    fi

    CLOCK_ID=$(echo "$ALL_XCLOCK" | head -1)
    if [ -n "$CLOCK_ID" ]; then
        CLOCK_GEOM=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowgeometry "$CLOCK_ID" 2>/dev/null || echo "?")
        pass "xdotool found XClock  id=$CLOCK_ID"
        info "  geometry: $CLOCK_GEOM"
    else
        fail "xdotool: no XClock window found"
    fi
else
    skip "xdotool not installed (sudo apt install xdotool) — interaction tests skipped"
fi

# ── 5. GIMP (flatpak) — multi-window stress test ──────────────────────────────

echo ""
echo "[5/6] GIMP (flatpak) multi-window test..."

if ! command -v flatpak &>/dev/null; then
    skip "flatpak not installed — GIMP tests skipped"
elif ! flatpak info org.gimp.GIMP &>/dev/null 2>&1; then
    skip "org.gimp.GIMP not installed — run: flatpak install flathub org.gimp.GIMP"
else
    # Use the existing user D-Bus session (not dbus-run-session).
    # dbus-run-session creates a fresh bus; xdg-document-portal then tries to
    # FUSE-mount /run/user/1000/doc — which is already mounted by the real
    # session — and fails with EPERM.
    #
    # GDK_BACKEND=x11  — force X11 path; avoids Wayland-only monitor APIs
    # GDK_DPI_SCALE / GDK_SCALE = 1  — prevent fractional-scaling assertions
    # --new-instance   — skip single-instance D-Bus handshake
    #
    # xrandr --auto must run FIRST.  Xephyr creates a virtual RandR output but
    # leaves it unconfigured (no mode, 0×0 size).  GTK3 uses RandR to enumerate
    # monitors; if the output has no mode it reports 0 monitors and
    # gdk_display_get_monitor_at_point() returns NULL, causing the
    # "GDK_IS_MONITOR (monitor)" assertion chain that crashes GIMP.
    info "Configuring Xephyr RandR output before GIMP launch..."
    RANDR_BEFORE=$(DISPLAY="$TEST_DISPLAY" xrandr 2>/dev/null || echo "(xrandr failed)")
    info "  xrandr before: $(echo "$RANDR_BEFORE" | head -3 | tr '\n' '|')"
    DISPLAY="$TEST_DISPLAY" xrandr --auto 2>/dev/null || true
    RANDR_AFTER=$(DISPLAY="$TEST_DISPLAY" xrandr 2>/dev/null || echo "(xrandr failed)")
    info "  xrandr after:  $(echo "$RANDR_AFTER"  | head -3 | tr '\n' '|')"

    info "Launching GIMP via flatpak (this can take 15-30 s)..."
    GIMP_LOG=$(mktemp /tmp/yutani_gimp_XXXXXX.log)
    DISPLAY="$TEST_DISPLAY" \
    GDK_BACKEND=x11 \
    GDK_DPI_SCALE=1 \
    GDK_SCALE=1 \
    flatpak run org.gimp.GIMP --new-instance 2>&1 \
        | tee "$GIMP_LOG" \
        | sed 's/^/  [gimp] /' &
    GIMP_PID=$!

    # ── wait for GIMP to appear ────────────────────────────────────────────────
    info "Waiting for GIMP windows to appear (up to 30 s)..."
    GIMP_APPEARED=0
    if wait_for 30 "DISPLAY=$TEST_DISPLAY xwininfo -root -tree 2>/dev/null | grep -qi 'gimp'"; then
        GIMP_APPEARED=1
        info "Something GIMP-related appeared — waiting 5 s for sub-windows..."
        sleep 5
    fi

    # ── crash detection ───────────────────────────────────────────────────────
    # Check three independent signals — any one is enough to call it a crash:
    #   1. Process is no longer running
    #   2. Log contains a fatal-error keyword
    #   3. A "GIMP Crash Debug" window appeared in the X tree
    GIMP_TREE=$(DISPLAY="$TEST_DISPLAY" xwininfo -root -tree 2>/dev/null || true)
    GIMP_ALIVE=0
    ps -p "$GIMP_PID" > /dev/null 2>&1 && GIMP_ALIVE=1

    CRASH_IN_LOG=0
    grep -qi 'fatal error\|segmentation fault\|gimp crashed\|Aborted' "$GIMP_LOG" 2>/dev/null \
        && CRASH_IN_LOG=1

    CRASH_WINDOW=0
    echo "$GIMP_TREE" | grep -qi 'gimp.*crash\|gimp-debug-tool' \
        && CRASH_WINDOW=1

    if [ "$GIMP_APPEARED" -eq 0 ]; then
        fail "GIMP did not appear in X tree after 30 s"
    elif [ "$CRASH_IN_LOG" -eq 1 ] || [ "$CRASH_WINDOW" -eq 1 ] || [ "$GIMP_ALIVE" -eq 0 ]; then
        fail "GIMP crashed  (alive=$GIMP_ALIVE  log_crash=$CRASH_IN_LOG  crash_win=$CRASH_WINDOW)"
        grep -i 'fatal\|critical\|segfault\|crash\|abort' "$GIMP_LOG" 2>/dev/null \
            | head -5 | sed 's/^/    /'
    else
        pass "GIMP loaded without crash  (PID=$GIMP_PID)"
    fi
    rm -f "$GIMP_LOG"

    ps -p "$WM_PID" > /dev/null 2>&1 && pass "WM stable during GIMP load" \
                                      || { fail "WM crashed during GIMP load"; finish; }

    dump_tree "after GIMP launch"

    ps -p "$WM_PID" > /dev/null 2>&1 && pass "WM stable after GIMP open" \
                                      || { fail "WM crashed after GIMP open"; finish; }

    # ── classify GIMP windows ─────────────────────────────────────────────────
    # Use xwininfo -root -children (not -tree) so we only see direct root
    # children — no nested unnamed widgets skewing the count.
    DIRECT_CHILDREN=$(DISPLAY="$TEST_DISPLAY" xwininfo -root -children 2>/dev/null || true)
    FRAMED_COUNT=$(echo "$DIRECT_CHILDREN" | grep '(has no name)' | wc -l)
    FRAMED_COUNT=$((FRAMED_COUNT - 1))   # subtract the taskbar
    info "Framed application windows (excl. taskbar): $FRAMED_COUNT"

    GIMP_WINS=$(echo "$GIMP_TREE" | grep -i 'gimp' || true)
    if [ -n "$GIMP_WINS" ]; then
        GIMP_WIN_COUNT=$(echo "$GIMP_WINS" | wc -l)
        info "GIMP-related entries in tree: $GIMP_WIN_COUNT"
        echo "$GIMP_WINS" | sed 's/^/    /'
    else
        info "GIMP-related entries in tree: 0"
    fi

    if command -v xdotool &>/dev/null; then
        GIMP_IDS=$(DISPLAY="$TEST_DISPLAY" xdotool search --class Gimp 2>/dev/null || true)
        if [ -n "$GIMP_IDS" ]; then
            GIMP_ID_COUNT=$(echo "$GIMP_IDS" | wc -l)
            info "xdotool found $GIMP_ID_COUNT Gimp-class window(s)"
            for gid in $GIMP_IDS; do
                GNAME=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowname    "$gid" 2>/dev/null || echo "?")
                GGEOM=$(DISPLAY="$TEST_DISPLAY" xdotool getwindowgeometry "$gid" 2>/dev/null | tr '\n' ' ' || echo "?")
                info "  id=$gid  name=\"$GNAME\"  $GGEOM"
            done
        else
            info "xdotool found 0 Gimp-class window(s)"
        fi
    fi

    sleep 2
    ps -p "$WM_PID" > /dev/null 2>&1 && pass "WM stable after GIMP 2-second soak" \
                                      || fail "WM crashed during GIMP soak"
fi

# ── 6. Screenshot + session hold ─────────────────────────────────────────────

echo ""
echo "[6/6] Screenshot..."
TOOK_SCREENSHOT=0
if command -v scrot &>/dev/null; then
    DISPLAY="$TEST_DISPLAY" scrot "$SCREENSHOT" 2>/dev/null && TOOK_SCREENSHOT=1
elif command -v import &>/dev/null; then
    DISPLAY="$TEST_DISPLAY" import -window root "$SCREENSHOT" 2>/dev/null && TOOK_SCREENSHOT=1
fi

if [ "$TOOK_SCREENSHOT" -eq 1 ]; then
    pass "Screenshot saved: $SCREENSHOT"
else
    skip "No screenshot tool (sudo apt install scrot)"
fi

dump_tree "final"

finish
