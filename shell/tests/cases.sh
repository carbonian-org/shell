# Test cases, sourced by run.sh (uses ctl, expect, check_log, fail, die, $reply).
# Only verbs that act on the compositor itself. Never used here (they act on the machine or the user's
# files): palette, lock, idle, power, display, scale, shot, hotspot reload, night. See README.

PANELS="drawer widgets quick launcher hotspot monitor"

state_of() { ctl state; echo "$reply" | tr ' ' '\n' | sed -n "s/^$1=//p"; }
nap() { sleep "${1:-0.05}"; }

case_smoke() {
	echo "case smoke"
	ctl state
	case $reply in "ok session drawer=0 widgets=0 quick=0 launcher=0 overview=0 hotspot=0 monitor=0") ;; *) fail "state at start: $reply";; esac
	ctl caps
	case $reply in "ok renderer=gles2"*) ;; *) fail "caps: $reply";; esac
	# an unknown verb must be answered, with an error
	ctl nosuchverb
	case $reply in error*) ;; *) fail "unknown verb answered '$reply'";; esac
	check_log smoke
}

# each panel alone: open, see it open, close, see it closed
case_panels() {
	echo "case panels"
	local p i v n=$((15 * CYCLES))
	for p in $PANELS; do
		for i in $(seq 1 "$n"); do
			expect "$p" open; nap 0.15
			v=$(state_of "$p"); [ "$v" = 1 ] || fail "$p did not report open (state $p=$v, round $i)"
			expect "$p" close; nap 0.15
			v=$(state_of "$p"); [ "$v" = 0 ] || fail "$p did not report closed (state $p=$v, round $i)"
		done
		check_log "panel $p alone"
	done
	# toggle form, no waiting
	for i in $(seq 1 $((10 * CYCLES))); do for p in $PANELS; do expect "$p"; done; done
	for p in $PANELS; do expect "$p" close; done
	# one after another quickly: each opened before the previous one has finished closing
	for i in $(seq 1 $((10 * CYCLES))); do
		for p in $PANELS; do expect "$p" open; expect "$p" close; done
		for p in $PANELS; do expect "$p" open; done
		for p in $PANELS; do expect "$p" close; done
	done
	check_log "panels in a row"
	nap 0.5
	ctl state
	case $reply in "ok session drawer=0 widgets=0 quick=0 launcher=0 overview=0 hotspot=0 monitor=0") ;; *) fail "state after panels: $reply";; esac
}

# the overview alone, 100+ times (the double unlock showed on the second opening)
case_overview() {
	echo "case overview"
	local i n=$((110 * CYCLES))
	for i in $(seq 1 "$n"); do
		expect overview open; [ $((i % 3)) -eq 0 ] && nap 0.1
		expect overview close; [ $((i % 4)) -eq 0 ] && nap 0.1
	done
	check_log "overview alone"
	for i in $(seq 1 $((60 * CYCLES))); do expect overview; done   # toggled, no waiting
	expect overview close
	check_log "overview toggled"
}

# the overview with panels opened and closed in between: the sequence of the double unlock
case_overview_panels() {
	echo "case overview+panels"
	local i p n=$((12 * CYCLES))
	for p in $PANELS; do
		for i in $(seq 1 "$n"); do
			expect "$p" open; nap 0.1
			expect overview open; nap 0.1
			expect "$p" close; nap 0.1
			expect overview close; nap 0.1
			expect overview open
			expect overview close
		done
		check_log "overview and $p"
	done
	for i in $(seq 1 $((30 * CYCLES))); do
		expect hotspot open; expect monitor open; expect widgets open
		expect overview open; expect overview close
		expect overview open; expect overview close
		expect hotspot close; expect monitor close; expect widgets close
	done
	check_log "overview with all panels"
}

# looks: style, filter, animations, hints, dnd, toasts
case_looks() {
	echo "case looks"
	local i s f
	for i in $(seq 1 $((3 * CYCLES))); do
		for s in off scanlines soft crt aperture phosphor tube off; do expect style "$s"; nap 0.05; done
		for f in off grayscale eink sepia invert off; do expect filter "$f"; nap 0.05; done
		for s in 1 2 3 4 5 6 7 8; do expect style next; done
		expect style off
		for s in 1 2 3 4 5 6; do expect filter next; done
		expect filter off
		expect style toggle; expect style toggle; expect filter toggle; expect filter toggle
		expect style reload; expect filter reload
		for s in fast reduced off normal; do expect animations "$s"; done
		expect hints on; expect hints off
		expect dnd on; expect dnd off
		expect toasts next; expect toasts pile
	done
	# looks while the overview and a panel are up
	expect widgets open; expect overview open
	for s in scanlines crt off; do expect style "$s"; done
	for f in sepia off; do expect filter "$f"; done
	expect overview close; expect widgets close
	check_log looks
}

# virtual screens (screens.c): add beside the screen, list, a duplicate and bad input refused, remove, add again
case_screens() {
	echo "case screens"
	local i w first
	ctl display; first=$(echo "$reply" | tr ' ' '\n' | sed -n 's/^\*\([^:]*\):.*/\1/p')
	[ -n "$first" ] || fail "screens: no main screen in '$reply'"
	for i in $(seq 1 $((3 * CYCLES))); do
		expect screen add tab 800x600 right-of "$first"
		ctl screen list
		case $reply in *"screen tab 800x600@"*"right-of=$first"*" on"*) ;; *) fail "screens: list: $reply";; esac
		ctl screen add tab 800x600
		case $reply in "error:"*) ;; *) fail "screens: a second 'tab' was accepted: $reply";; esac
		ctl screen add p2 1024x768
		case $reply in "ok added"*) ;; *) fail "screens: add p2: $reply";; esac
		ctl display
		case $reply in *"tab:on@800x600"*"p2:on@1024x768"*|*"p2:on@1024x768"*"tab:on@800x600"*) ;; *) fail "screens: display: $reply";; esac
		nap 0.5
		expect screen remove tab
		expect screen remove p2
		ctl screen list
		case $reply in "ok screens=0") ;; *) fail "screens: list after remove: $reply";; esac
	done
	expect screen add pa 800x600
	expect screen add pb 800x600
	local fx fy fw
	ctl display layout
	fx=$(echo "$reply" | sed -n "s/.*screen $first \([-0-9]*\) \([-0-9]*\) \([0-9]*\) .*/\1/p"); fy=$(echo "$reply" | sed -n "s/.*screen $first \([-0-9]*\) \([-0-9]*\) \([0-9]*\) .*/\2/p"); fw=$(echo "$reply" | sed -n "s/.*screen $first \([-0-9]*\) \([-0-9]*\) \([0-9]*\) .*/\3/p")
	ctl display place pa $((fx + fw + 800)) $fy   # past pb's place: pb is beside the main screen, pa joins its far side
	ctl display layout
	case $reply in *"screen pb "*) ;; *) fail "screens: layout lists no pb: $reply";; esac
	ctl display place pa 9000 9000
	case $reply in "error: that would leave a screen the mouse cannot reach"*) ;; *) fail "screens: a place that disconnects was accepted: $reply";; esac
	ctl display place pa auto
	[ "$reply" = ok ] || fail "screens: place auto: $reply"
	expect screen remove pa
	expect screen remove pb
	# the display modes are for the monitors: in mirror a virtual screen keeps its size and its place
	expect screen add mir 800x600
	ctl display mirror
	ctl display layout
	case $reply in *"screen mir 0 "*) fail "screens: a virtual screen was mirrored to 0,0: $reply";; esac
	case $reply in *"screen mir "*" 800 600"*) ;; *) fail "screens: a virtual screen was resized by mirror: $reply";; esac
	ctl display
	case $reply in *"virtual=1"*) ;; *) fail "screens: display does not count the virtual screens: $reply";; esac
	expect display extend
	expect screen remove mir
	expect screen add rep 800x600
	ctl screen add rep 800x600
	case $reply in "error:"*) ;; *) fail "screens: a duplicate was accepted: $reply";; esac
	ctl screen add rep 640x480 replace
	case $reply in "ok added rep 640x480"*) ;; *) fail "screens: replace: $reply";; esac
	expect screen remove rep
	expect screen add west 800x600 left-of "$first"
	ctl screen list
	case $reply in *"screen west 800x600@-800,0 left-of=$first"*) ;; *) fail "screens: left-of: $reply";; esac
	expect screen remove west
	for w in "add" "add x" "add x 5x5" "add x 800x600 right-of nowhere" "add bad/name 800x600" "add x 800x600 scale 9" "remove nothing" "frob"; do
		ctl screen $w
		case $reply in "error:"*) ;; *) fail "screens: 'screen $w' gave '$reply'";; esac
	done
	expect screen add last 640x480
	ctl state
	check_log screens
}

# carbonian-screend against a stand-in for carbonian-linkd (tests/fake-linkd.py): the device is seen, the screen made, the picture encoded and sent through the
# daemon's socket, the touches come back, and the screen is taken away when the daemon ends. Needs an encoder that opens (NVENC, or the Pi's V4L2): else skipped.
case_screend() {
	echo "case screend"
	local sd=${SCREEND:-} res=$work/fake.out pid app wl
	if [ -z "$sd" ]; then
		sd=$work/screend-build/carbonian-screend
		meson setup "$work/screend-build" "$src" >/dev/null 2>&1 && ninja -C "$work/screend-build" carbonian-screend >/dev/null 2>&1
	fi
	[ -x "$sd" ] || { echo "  (no carbonian-screend: skipped)"; return 0; }
	[ -e /usr/lib/x86_64-linux-gnu/libnvidia-encode.so.1 ] || [ -e /dev/video11 ] || { echo "  (no encoder here: skipped)"; return 0; }
	ctl screen remove last   # case_screens leaves one for the shell's exit; it comes back at the end
	python3 "$here/fake-linkd.py" "$work/link.sock" "$res" & app=$!
	pids+=("$app")
	sleep 0.5
	wl=$(cd "$rt" && ls wayland-* 2>/dev/null | grep -v lock | head -n 1)
	XDG_RUNTIME_DIR=$rt WAYLAND_DISPLAY=${wl:-wayland-0} CARBONIAN_SHELL_SOCK=$rt/carbonian-shell.sock CARBONIAN_LINK_SOCK=$work/link.sock PATH="$(dirname "$CTL"):$PATH" \
		ASAN_OPTIONS=detect_leaks=0 "$sd" --debug >"$work/screend.log" 2>&1 & pid=$!
	pids+=("$pid")
	sleep 6
	ctl screen list
	case $reply in *"screen "*"800x600"*) ;; *) fail "screend: no screen made: $reply / $(tail -n 5 "$work/screend.log")";; esac
	nap 2
	kill -TERM "$pid" 2>/dev/null; wait "$pid" 2>/dev/null
	kill -TERM "$app" 2>/dev/null; wait "$app" 2>/dev/null
	ctl screen list
	case $reply in "ok screens=0") ;; *) fail "screend: the screen stayed after the daemon ended: $reply";; esac
	local msgs idr
	msgs=$(sed -n 's/.*msgs=\([0-9]*\).*/\1/p' "$res" 2>/dev/null); idr=$(sed -n 's/.*idr=\([0-9]*\).*/\1/p' "$res" 2>/dev/null)
	[ "${msgs:-0}" -ge 1 ] || fail "screend: no picture reached the device: $(cat "$res" 2>/dev/null) / $(tail -n 8 "$work/screend.log")"
	[ "${idr:-0}" -ge 1 ] || fail "screend: no key frame arrived: $(cat "$res" 2>/dev/null)"
	grep -q "codec=h264" "$res" 2>/dev/null || fail "screend: the codec was not negotiated: $(cat "$res" 2>/dev/null)"
	echo "  $(cat "$res" 2>/dev/null)"
	expect screen add last 640x480
	check_log screend
}

# carbonian-screend and carbonian-linkd on the real USB accessory (tests/run.sh usb [SECONDS], LINKD=/path/to/carbonian-linkd): the test shell's virtual screen on an
# Android device on the cable. Not part of quick: it needs a phone or tablet with the Carbonian app open. Watch the device; touch it; it stops after SECONDS.
case_usb() {
	echo "case usb"
	local secs=${1:-120} sd=${SCREEND:-} wl
	[ -x "${LINKD:-}" ] || { fail "usb: LINKD=the path of carbonian-linkd (carbonian devtools/link, cargo build --release)"; return 1; }
	if [ -z "$sd" ]; then
		sd=$work/screend-build/carbonian-screend
		meson setup "$work/screend-build" "$src" >/dev/null 2>&1 && ninja -C "$work/screend-build" carbonian-screend >/dev/null 2>&1
	fi
	[ -x "$sd" ] || { fail "usb: no carbonian-screend (an encoder? wayland-client?)"; return 1; }
	wl=$(cd "$rt" && ls wayland-* 2>/dev/null | grep -v lock | head -n 1)
	echo "  running $secs s; the logs are $work/linkd.log and $work/screend.log"
	"$LINKD" --socket "$work/link.sock" >"$work/linkd.log" 2>&1 & pids+=("$!")
	XDG_RUNTIME_DIR=$rt WAYLAND_DISPLAY=${wl:-wayland-0} CARBONIAN_SHELL_SOCK=$rt/carbonian-shell.sock CARBONIAN_LINK_SOCK=$work/link.sock PATH="$(dirname "$CTL"):$PATH" \
		ASAN_OPTIONS=detect_leaks=0 timeout -s TERM "$secs" "$sd" --debug >"$work/screend.log" 2>&1
	ctl screen list
	tail -n 25 "$work/screend.log"
	check_log usb
}

case_misc() {
	echo "case misc"
	local i w
	for i in $(seq 1 $((10 * CYCLES))); do expect rules reload; done
	ctl rules reload
	case $reply in "ok "*" rules") ;; *) fail "rules reload: $reply";; esac
	# odd input on the socket must not take the shell down
	for w in "" " " "widgets open extra words here" "$(printf 'x%.0s' $(seq 1 300))" "style ../../etc/passwd" 'filter $(true)'; do
		ctl $w
	done
	ctl state
	check_log misc
}

# a panel whose terminal exits at once (a widgets.conf with "enabled yes" and no widget: carbonian-widgets builds no
# session, foot's tmux attach fails): opening it again and again must not take the shell down. On the Pi 2 (0.24.81)
# the second opening was a SIGSEGV in libwlroots.
case_panel_dies() {
	echo "case panel dies"
	local i cfg="$work/cfg/carbonian/widgets.conf" saved=""
	mkdir -p "$work/cfg/carbonian"
	[ -f "$cfg" ] && saved=$(cat "$cfg")
	printf 'enabled yes\n' >"$cfg"
	expect widgets reload
	for i in $(seq 1 $((4 * CYCLES))); do
		expect widgets open; nap 1.5
		expect widgets close; nap 0.5
		check_log "a panel whose terminal exits (round $i)"
	done
	if [ -n "$saved" ]; then printf '%s\n' "$saved" >"$cfg"; else rm -f "$cfg"; fi
	expect widgets reload
}

# golden screenshots: see README. The status line's clock is masked.
GOLDEN_THRESHOLD=${GOLDEN_THRESHOLD:-1.0}
GOLDEN_MASKS=${GOLDEN_MASKS:-}   # extra "--mask X,Y,W,H" arguments
shot() {   # shot NAME
	WAYLAND_DISPLAY=$rt/wayland-0 XDG_RUNTIME_DIR=$rt timeout 20 grim "$work/$1.png" || die "grim failed for $1"
}
golden_state() {  # golden_state NAME COMMAND...
	local name=$1 out; shift
	"$@"; nap 1.5; shot "$name"
	if [ "$gmode" = update-golden ]; then
		mkdir -p "$here/golden"
		python3 -I -c "
import sys
from PIL import Image
Image.open(sys.argv[1]).convert('RGB').save(sys.argv[2], optimize=True)" "$work/$name.png" "$here/golden/$name.png"
		echo "wrote golden/$name.png"
	else
		[ -f "$here/golden/$name.png" ] || { fail "no golden/$name.png (run update-golden)"; return; }
		out=$(python3 -I "$here/compare.py" "$here/golden/$name.png" "$work/$name.png" --threshold "$GOLDEN_THRESHOLD" \
			--diff "$work/$name.diff.png" --mask 0,0,1280,40 $GOLDEN_MASKS)
		if [ $? -ne 0 ]; then
			fail "golden $name: $out (diff: $work/$name.diff.png, new: $work/$name.png)"; failed=1
		else echo "golden $name: $out"; fi
	fi
}
case_golden() {
	gmode=$1
	echo "case golden ($gmode)"
	expect animations off
	golden_state empty true
	golden_state scanlines expect style scanlines
	golden_state crt expect style crt
	expect style off
	golden_state sepia expect filter sepia
	golden_state grayscale expect filter grayscale
	golden_state invert expect filter invert
	expect filter off
	check_log golden
}
