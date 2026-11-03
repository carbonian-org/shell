#!/bin/bash
# Regression net for carbonian-shell. See tests/README.md.
#   tests/run.sh quick            build (ASan+UBSan), start a headless test shell, smoke + churn, assert
#   tests/run.sh soak MINUTES     loop the churn cases for that long
#   tests/run.sh golden           screenshots against tests/golden/*.png
#   tests/run.sh update-golden    rewrite tests/golden/*.png from the current build
#   tests/run.sh windows          placement and size of windows, with tests/winclient (no sanitizers; pixman)
# Env: TEST_RENDERER (gles2; pixman for `windows`), BUILD_DIR (default ../../shell-build-asan), NO_BUILD=1 (skip the build step), SRC_DIR (another tree),
#      KEEP=1 (keep the work dir), LEAKS=1 (LeakSanitizer at exit), CYCLES=N (churn multiplier, default 1).
set -u
here=$(cd "$(dirname "$0")" && pwd)
src=${SRC_DIR:-$(dirname "$here")}
BUILD_DIR=${BUILD_DIR:-$src/../../shell-build-asan}
mode=${1:-quick}
CYCLES=${CYCLES:-1}
export SRC_DIR=$src

uid=$(id -u)
base=/run/user/$uid
[ -d "$base" ] || base=/tmp
work=$(mktemp -d "$base/ct.XXXXXX")     # short: unix socket paths are limited to 108 bytes
rt=$work/rt; mkdir -p "$rt" "$work/home" "$work/tmux" "$work/cfg"; chmod 700 "$rt"
log=$work/shell.log
shell_pid=""
fails=0
failed=""
pids=()

cleanup() {
	# only the PIDs this script recorded: the test shell is its own session/process group (setsid)
	if [ -n "$shell_pid" ] && kill -0 "$shell_pid" 2>/dev/null; then
		kill -TERM "$shell_pid" 2>/dev/null
		for _ in $(seq 1 100); do kill -0 "$shell_pid" 2>/dev/null || break; sleep 0.1; done
		kill -KILL -- "-$shell_pid" 2>/dev/null
		kill -KILL "$shell_pid" 2>/dev/null
	fi
	for p in "${pids[@]}"; do kill -KILL "$p" 2>/dev/null; done
	# the tmux server of the test (its own TMUX_TMPDIR) is not a child of the shell's group
	env -u TMUX -u TMUX_PANE TMUX_TMPDIR="$work/tmux" tmux kill-server 2>/dev/null; sleep 0.5
	if [ -n "${KEEP:-}" ]; then echo "kept: $work"; return; fi
	if [ -n "$failed" ]; then   # keep the evidence in one fixed place, replaced by the next failure
		art=${TMPDIR:-/tmp}/carbonian-shell-tests-last
		rm -rf -- "$art"; mkdir -p "$art"; cp -- "$work"/*.log "$work"/*.png "$art"/ 2>/dev/null
		echo "evidence (log, pictures): $art"
	fi
	for _ in 1 2 3 4 5; do rm -rf -- "$work" 2>/dev/null && [ ! -e "$work" ] && break; sleep 1; done
}
trap cleanup EXIT
trap 'echo "interrupted"; exit 130' INT TERM

fail() { echo "FAIL: $*"; fails=$((fails + 1)); }
die() { echo "FAIL: $*"; echo "--- sanitizer / assertion lines in the log ---"; grep -nE -B1 -A12 -m1 "$sanitizer_re" "$log" 2>/dev/null | head -n 40
	echo "--- tail of the shell log ---"; tail -n 6 "$log" 2>/dev/null; failed=1; exit 1; }

CTL=$BUILD_DIR/carbonian-ctl
SHELLBIN=$BUILD_DIR/carbonian-shell
sanitizer_re='ERROR: AddressSanitizer|ERROR: LeakSanitizer|runtime error:|Assertion|Segmentation|SUMMARY: (Address|Undefined)Sanitizer|core dumped|Aborted'

scan_log() {
	local hits
	hits=$(grep -nE "$sanitizer_re" "$log" | head -n 8)
	if [ -n "$hits" ]; then
		echo "$hits"
		return 1
	fi
	return 0
}

# ctl VERB [ARG]: runs carbonian-ctl against the TEST instance; sets $reply and $rc. A dead shell or a hang is fatal.
ctl() {
	reply=$(XDG_RUNTIME_DIR=$rt CARBONIAN_SHELL_SOCK=$rt/carbonian-shell.sock timeout 15 "$CTL" "$@" 2>&1)
	rc=$?
	if [ $rc -eq 124 ]; then die "carbonian-ctl $* got no reply in 15 s (shell hung)"; fi
	if [ $rc -eq 3 ] || [ -z "$reply" ] || ! kill -0 "$shell_pid" 2>/dev/null; then
		sleep 1
		die "the shell is gone or gave no reply at 'carbonian-ctl $*' ($reply)"
	fi
}
# expect VERB...: the reply must start with ok (or "unavailable", for features the renderer lacks)
expect() {
	ctl "$@"
	case $reply in ok*|unavailable*) ;; *) die "carbonian-ctl $*: '$reply'";; esac
}
check_log() { scan_log || die "sanitizer or assertion report in the shell log (after: $*)"; }

start_shell() {
	[ -x "$SHELLBIN" ] || die "no $SHELLBIN (run tests/build-asan.sh)"
	local asan="detect_leaks=${LEAKS:-0}:abort_on_error=0:halt_on_error=0:strict_string_checks=1:handle_segv=1"
	setsid env -i HOME="$work/home" PATH="${TEST_PATH_FIRST:+$TEST_PATH_FIRST:}/usr/bin:/bin" XDG_RUNTIME_DIR="$rt" TMUX_TMPDIR="$work/tmux" \
		XDG_CONFIG_HOME="$work/cfg" LANG=C.UTF-8 WLR_BACKENDS=headless WLR_RENDERER=${TEST_RENDERER:-gles2} WLR_RENDERER_ALLOW_SOFTWARE=1 \
		ASAN_OPTIONS="$asan" LSAN_OPTIONS="suppressions=$here/lsan.supp:print_suppressions=0" \
		UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=0 \
		"$SHELLBIN" -t T -s "exec foot -c /usr/share/carbonian/foot/foot.ini sh -c 'tmux new-session -A -s T'" \
		>"$log" 2>&1 &
	shell_pid=$!
	# the "panels started" line only exists with /tmp/carbonian-debug-startup (a probe of the real session): wait
	# for the control socket to answer, then for the panels' warm-up (a few seconds in)
	for _ in $(seq 1 150); do
		kill -0 "$shell_pid" 2>/dev/null || die "the shell exited while starting"
		XDG_RUNTIME_DIR=$rt CARBONIAN_SHELL_SOCK=$rt/carbonian-shell.sock timeout 5 "$CTL" state 2>/dev/null | grep -q '^ok session' && break
		sleep 0.1
	done
	sleep 8   # let the terminal map and the panels start
	ctl state
	case $reply in "ok session"*) ;; *) die "unexpected state: $reply";; esac
	check_log "start"
}

stop_shell() {
	kill -TERM "$shell_pid" 2>/dev/null
	for _ in $(seq 1 150); do kill -0 "$shell_pid" 2>/dev/null || { shell_pid=""; return 0; }; sleep 0.1; done
	fail "the shell did not exit within 15 s of SIGTERM"
}

. "$here/cases.sh"

build() {
	if [ -z "${NO_BUILD:-}" ]; then
		"$here/build-asan.sh" "$BUILD_DIR" >"$work/build.log" 2>&1 || { cat "$work/build.log"; die "the sanitizer build failed"; }
		tail -n 1 "$work/build.log"
	fi
}

report() {
	if [ $fails -eq 0 ] && scan_log >/dev/null; then echo "PASS ($mode, $SECONDS s)"; exit 0; fi
	scan_log
	echo "FAILED ($mode, $fails failures, $SECONDS s)"; failed=1; exit 1
}

case $mode in
quick)
	build; start_shell
	case_smoke; case_panels 1; case_overview 1; case_overview_panels 1; case_looks 1; case_screens; case_screend; case_misc; case_panel_dies
	stop_shell; report ;;
screend)
	build; start_shell
	case_screend
	stop_shell; report ;;
usb)
	build; start_shell
	case_usb "${2:-120}"
	stop_shell; report ;;
panel-dies)   # only the case of a panel whose terminal exits at once
	build; start_shell
	case_panel_dies
	stop_shell; report ;;
soak)
	mins=${2:?usage: run.sh soak MINUTES}
	build; start_shell
	end=$((SECONDS + mins * 60)); n=0
	while [ $SECONDS -lt $end ]; do
		n=$((n + 1)); echo "soak round $n"
		case_panels 1; case_overview 2; case_overview_panels 2; case_looks 1; case_misc
	done
	stop_shell; report ;;
golden|update-golden)
	build; start_shell
	case_golden "$mode"
	stop_shell; report ;;
windows)
	# no sanitizers: the point is geometry; its own build (with winclient) and the software renderer
	BUILD_DIR=${WIN_BUILD_DIR:-$src/../../shell-build-wintest}
	SHELLBIN=$BUILD_DIR/carbonian-shell; CTL=$BUILD_DIR/carbonian-ctl; WINCLIENT=$BUILD_DIR/tests/winclient
	export TEST_RENDERER=${TEST_RENDERER:-pixman}
	if [ -z "${NO_BUILD:-}" ]; then
		[ -f "$BUILD_DIR/build.ninja" ] || meson setup "$BUILD_DIR" "$src" -Dtests=true >/dev/null || die "meson setup failed"
		ninja -C "$BUILD_DIR" carbonian-shell carbonian-ctl tests/winclient >"$work/build.log" 2>&1 || { cat "$work/build.log"; die "the build failed"; }
	fi
	. "$here/windows.sh"
	# the monitor panel is a winclient here (case panel_suspend): its command, first in the test shell's PATH
	mkdir -p "$work/bin"
	printf '#!/bin/sh\nexec %s --app-id panel --title panel --color 203040 >%s/cl-panel.out 2>%s/cl-panel.err\n' \
		"$WINCLIENT" "$work" "$work" >"$work/bin/carbonian-monitor"
	chmod +x "$work/bin/carbonian-monitor"
	TEST_PATH_FIRST=$work/bin
	start_shell
	run_windows "${2:-}"
	stop_shell; report ;;
*) echo "usage: run.sh quick | soak MINUTES | golden | update-golden | windows [CASE-PREFIX]"; exit 2 ;;
esac
