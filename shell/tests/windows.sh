# Window placement and size tests, sourced by run.sh (`tests/run.sh windows [CASE-PREFIX]`). Uses ctl, fail, die,
# $work, $WINCLIENT, $rt. Every case starts tests/winclient against the test shell, reads the geometry with
# `carbonian-ctl windows` and the client's own log (configure sizes, popup positions), and asserts.
# A failing assertion whose id is in KNOWN is a bug of the compositor already written down in
# tests/windows-known-failures.md: it is printed as KNOWN and does not fail the run; one that passes again is
# printed as FIXED (take it off the list).

SCREEN_W=1280; SCREEN_H=720
KNOWN="
"
KNOWN_FILE=$here/windows-known.txt
[ -f "$KNOWN_FILE" ] && KNOWN=$(sed 's/#.*//' "$KNOWN_FILE")

cl_pids=()
case_id=""
wins=""
known_hit=0; fixed_hit=0; passed=0; failed_now=0

# cl_start TAG ARGS...: a client in the background, its stdout in $work/cl-TAG.out
cl_start() {
	local tag=$1; shift
	WAYLAND_DISPLAY=$rt/wayland-0 XDG_RUNTIME_DIR=$rt "$WINCLIENT" "$@" >"$work/cl-$tag.out" 2>"$work/cl-$tag.err" &
	cl_pids+=($!)
	eval "cl_pid_$tag=$!"
}
# cl_wait TAG REGEX [SECONDS]: until the client printed a line matching; false after the time
cl_wait() {
	local n=$(( ${3:-6} * 10 ))
	for _ in $(seq 1 "$n"); do
		grep -qE "$2" "$work/cl-$1.out" 2>/dev/null && return 0
		sleep 0.1
	done
	return 1
}
cl_stop_all() {
	local p
	for p in "${cl_pids[@]}"; do
		if [ -r "/proc/$p/cmdline" ] && tr '\0' ' ' <"/proc/$p/cmdline" | grep -q winclient; then kill -TERM "$p" 2>/dev/null; fi
	done
	cl_pids=()
	# the windows go from the compositor's list
	for _ in $(seq 1 50); do
		ctl windows
		[ "$(echo "$reply" | grep -c '^win ')" -le 1 ] && break
		sleep 0.1
	done
}
# the numbers of the client's last line: cl_last TAG PATTERN
cl_last() { grep -E "$2" "$work/cl-$1.out" | tail -n 1; }

# win_read: the compositor's list into $wins
win_read() { ctl windows; wins=$reply; }
# win_get APP FIELD: a number from the line of the window with that app_id
win_get() { echo "$wins" | grep -E " app_id=$1 " | head -n 1 | sed -n "s/.* $2=\([-0-9a-z,_]*\).*/\1/p"; }
win_title() { echo "$wins" | grep -E " app_id=$1 " | head -n 1 | sed -n 's/.* title=//p'; }
win_has() { win_get "$1" flags | tr ',' '\n' | grep -qx "$2"; }
# chk_flag APP ID FLAG 1|0: the flag is there (1) or not (0)
chk_flag() {
	local has=0; win_has "$1" "$3" && has=1
	chk "$2" "$3 = $4" "flags $(win_get "$1" flags)" "$has" -eq "$4"
}

# chk ID WHAT GOT TEST...: TEST is the arguments of `test`; prints and counts
chk() {
	local id=$case_id.$1 what=$2 got=$3; shift 3
	local known=0
	echo "$KNOWN" | grep -qx "$id" && known=1
	if test "$@"; then
		if [ $known -eq 1 ]; then echo "FIXED  $id: $what (got $got): take it off the known list"; fixed_hit=$((fixed_hit + 1))
		else passed=$((passed + 1)); [ -n "${VERBOSE:-}" ] && echo "ok     $id: $what (got $got)"; fi
	elif [ $known -eq 1 ]; then
		echo "KNOWN  $id: expected $what, got $got"; known_hit=$((known_hit + 1))
	else
		fail "$id: expected $what, got $got"; failed_now=$((failed_now + 1))
	fi
}

# inside_screen APP ID: the frame lies inside the screen
chk_inside() {
	local a=$1 fx fy fw fh
	fx=$(win_get "$a" fx); fy=$(win_get "$a" fy); fw=$(win_get "$a" fw); fh=$(win_get "$a" fh)
	[ -n "$fx" ] || { chk "${2:-inside}" "window $a listed" "not listed" 1 -eq 0; return; }
	chk "${2:-inside}" "frame inside ${SCREEN_W}x$SCREEN_H" "$fw x $fh at $fx,$fy" \
		"$fx" -ge 0 -a "$fy" -ge 0 -a $((fx + fw)) -le $SCREEN_W -a $((fy + fh)) -le $SCREEN_H
}
# reachable APP ID: at least the top-left corner (the title bar) is on screen, for windows bigger than it
chk_reachable() {
	local a=$1 fx fy
	fx=$(win_get "$a" fx); fy=$(win_get "$a" fy)
	chk "${2:-reachable}" "top-left corner on screen" "at $fx,$fy" "$fx" -ge 0 -a "$fy" -ge 0 -a "$fx" -lt $SCREEN_W -a "$fy" -lt $SCREEN_H
}
# chk_size APP ID W H
chk_size() {
	local a=$1 w h
	w=$(win_get "$a" w); h=$(win_get "$a" h)
	chk "$2" "size $3x$4" "${w}x$h" "$w" = "$3" -a "$h" = "$4"
}
# chk_centred APP ID: the frame's centre within 40 px of the screen's
chk_centred() {
	local a=$1 fx fy fw fh dx dy
	fx=$(win_get "$a" fx); fy=$(win_get "$a" fy); fw=$(win_get "$a" fw); fh=$(win_get "$a" fh)
	dx=$(( fx + fw / 2 - SCREEN_W / 2 )); dy=$(( fy + fh / 2 - SCREEN_H / 2 )); [ $dx -lt 0 ] && dx=$((-dx)); [ $dy -lt 0 ] && dy=$((-dy))
	chk "$2" "centred on the screen (40 px)" "centre off by $dx,$dy" $dx -le 40 -a $dy -le 40
}
# configures of a client for window N: every non-zero size within the limits
chk_configures() {   # TAG N MINW MINH MAXW MAXH (0 = none)
	local line w h bad=""
	while read -r _ _ size _; do
		w=${size%x*}; h=${size#*x}
		[ "$w" -gt 0 ] && { [ "$3" -gt 0 ] && [ "$w" -lt "$3" ] && bad="$bad $size(<min)"; [ "$5" -gt 0 ] && [ "$w" -gt "$5" ] && bad="$bad $size(>max)"; }
		[ "$h" -gt 0 ] && { [ "$4" -gt 0 ] && [ "$h" -lt "$4" ] && bad="$bad $size(<min)"; [ "$6" -gt 0 ] && [ "$h" -gt "$6" ] && bad="$bad $size(>max)"; }
	done < <(grep -E "^w$2 configure" "$work/cl-$1.out")
	chk configures "no configure outside min ${3}x$4 / max ${5}x$6" "${bad:-none}" -z "$bad"
}

# holder: the first window of the app takes the pane, so the next ones float (an app's second window)
hold() { cl_start holder --app-id holder --title holder --color 404040; cl_wait holder 'w1 map' || die "the holder did not map"; sleep 0.5; }
settle() { sleep "${1:-0.6}"; win_read; }

# a case: begin ID "text"; the body; end
begin() { case_id=$1; echo "case $1: $2"; }
finish() { cl_stop_all; check_log "windows $case_id"; }

# ---- the cases ----

case_win_float_plain() {   # a second window of an app floats: inside the screen
	begin float_plain "second window of an app, plain 500x300 request"
	hold
	cl_start a --app-id a --size 500x300 --title plain; cl_wait a 'w1 map' || fail "float_plain: no map"; settle
	chk_flag a flag_floating floating 1
	chk_inside a inside
	chk_configures a 1 0 0 0 0
	finish
}
case_win_float_fixed() {
	begin float_fixed "--fixed 320x200 (min = max)"
	hold
	cl_start a --app-id a --size 320x200 --fixed --title fixed; cl_wait a 'w1 map' || fail "no map"; settle
	chk_size a size 320 200
	chk_inside a inside
	chk_centred a centred
	chk_configures a 1 320 200 320 200
	finish
}
case_win_float_min() {
	begin float_min "--min 900x600 (bigger than the half-screen default)"
	hold
	cl_start a --app-id a --size 400x300 --min 900x600 --title min; cl_wait a 'w1 map' || fail "no map"; settle
	local w h; w=$(win_get a w); h=$(win_get a h)
	chk atleast "size >= 900x600" "${w}x$h" "$w" -ge 900 -a "$h" -ge 600
	chk_inside a inside
	chk_configures a 1 900 600 0 0
	finish
}
case_win_float_max() {
	begin float_max "--max 300x200"
	hold
	cl_start a --app-id a --size 400x300 --max 300x200 --title max; cl_wait a 'w1 map' || fail "no map"; settle
	local w h; w=$(win_get a w); h=$(win_get a h)
	chk atmost "size <= 300x200" "${w}x$h" "$w" -le 300 -a "$h" -le 200
	chk_inside a inside
	chk_configures a 1 0 0 300 200
	finish
}
case_win_float_minmax() {
	begin float_minmax "--min 500x400 --max 700x500"
	hold
	cl_start a --app-id a --size 400x300 --min 500x400 --max 700x500 --title mm; cl_wait a 'w1 map' || fail "no map"; settle
	local w h; w=$(win_get a w); h=$(win_get a h)
	chk within "size between 500x400 and 700x500" "${w}x$h" "$w" -ge 500 -a "$h" -ge 400 -a "$w" -le 700 -a "$h" -le 500
	chk_inside a inside
	chk_configures a 1 500 400 700 500
	finish
}
case_win_float_bigmin() {
	begin float_bigmin "--min 1500x900, bigger than the screen"
	hold
	cl_start a --app-id a --size 400x300 --min 1500x900 --title big; cl_wait a 'w1 map' || fail "no map"; settle
	chk_reachable a reachable
	finish
}
case_win_dialog_parent() {
	begin dialog_parent "a dialog: set_parent + xdg_dialog, 360x200"
	hold
	cl_start a --app-id a1 --size 500x300 --title main --next --app-id a2 --size 360x200 --parent 1 --dialog --title dlg
	cl_wait a 'w2 map' || fail "no map of the dialog"; settle
	chk_flag a2 flag_dialog dialog 1
	chk_flag a2 flag_parent parent 1
	chk_size a2 size 360 200
	chk_inside a2 inside
	chk_centred a2 centred
	chk_inside a1 parent_inside
	finish
}
case_win_dialog_plain() {
	begin dialog_plain "xdg_dialog without a parent, 360x200"
	hold
	cl_start a --app-id a --size 360x200 --dialog --title dlg; cl_wait a 'w1 map' || fail "no map"; settle
	chk_size a size 360 200
	chk_inside a inside
	chk_centred a centred
	finish
}
case_win_parent_only() {
	begin parent_only "set_parent only (no xdg_dialog), 360x200"
	hold
	cl_start a --app-id a1 --size 500x300 --title main --next --app-id a2 --size 360x200 --parent 1 --title child
	cl_wait a 'w2 map' || fail "no map"; settle
	chk_size a2 size 360 200
	chk_inside a2 inside
	chk_centred a2 centred
	finish
}
case_win_dialog_huge() {
	begin dialog_huge "a dialog of 1500x900, bigger than the screen"
	hold
	cl_start a --app-id a --size 1500x900 --dialog --title huge; cl_wait a 'w1 map' || fail "no map"; settle
	chk_reachable a reachable
	finish
}
case_win_dialog_docked() {   # alone in the pane: a fixed-size window must not stay docked
	begin dialog_alone "a fixed 320x200 window, the first of its app (nothing holds the pane)"
	cl_start a --app-id a --size 320x200 --fixed --title fixed; cl_wait a 'w1 map' || fail "no map"; settle 1
	chk_size a size 320 200
	chk_inside a inside
	chk_flag a not_docked docked 0
	finish
}
case_win_title_late() {
	begin title_late "title set 600 ms after the first commit, floating"
	hold
	cl_start a --app-id a --size 500x300 --title "" --title-late 600 "late title"; cl_wait a 'title' || fail "title not sent"; settle 0.8
	chk title "title 'late title'" "'$(win_title a)'" "$(win_title a)" = "late title"
	chk_inside a inside
	finish
}
case_win_rule_late() {
	begin rule_late "rule title:... console, title set late (docked, the pane is free)"
	mkdir -p "$work/cfg/carbonian"; printf 'rule title:Sharing* console\n' >"$work/cfg/carbonian/rules.conf"
	ctl rules reload
	cl_start a --app-id a --size 500x300 --title "" --title-late 500 "Sharing your screen"; cl_wait a 'title' || fail "title not sent"; settle 1
	chk_flag a flag_console console 1
	finish
	# the control: the same title from the start
	begin rule_early "the same rule with the title set from the start"
	cl_start a --app-id a --size 500x300 --title "Sharing your screen"; cl_wait a 'w1 map' || fail "no map"; settle 1
	chk_flag a flag_console console 1
	finish
	rm -f "$work/cfg/carbonian/rules.conf"; ctl rules reload
}
case_win_resize_later() {
	begin resize_later "the client resizes itself to 800x500, 600 ms after mapping (floating)"
	hold
	cl_start a --app-id a --size 500x300 --title rs --resize-after 600 800x500; cl_wait a 'resized' || fail "no resize"; settle 0.8
	chk_size a size 800 500
	chk_inside a inside
	chk_centred a centred
	finish
	begin resize_big "the client resizes itself to 1600x900, bigger than the screen"
	hold
	cl_start a --app-id a --size 500x300 --title rs --resize-after 600 1600x900; cl_wait a 'resized' || fail "no resize"; settle 0.8
	chk_reachable a reachable
	finish
	begin resize_small "the client shrinks itself to 200x150"
	hold
	cl_start a --app-id a --size 500x300 --title rs --resize-after 600 200x150; cl_wait a 'resized' || fail "no resize"; settle 0.8
	chk_size a size 200 150
	chk_inside a inside
	chk_centred a centred
	finish
}
case_win_shadow() {
	begin shadow "a CSD window with a 24 px shadow, floating"
	hold
	cl_start a --app-id a --size 500x300 --shadow 24 --title csd; cl_wait a 'w1 map' || fail "no map"; settle
	chk_inside a inside
	local w h; w=$(win_get a w); h=$(win_get a h)
	local cfg; cfg=$(grep -E '^w1 configure [1-9]' "$work/cl-a.out" | tail -n 1 | sed 's/^w1 configure \([0-9x]*\).*/\1/')
	chk geometry "the configured size ($cfg), not the buffer's 48 px more" "${w}x$h" "${w}x$h" = "$cfg"
	finish
}
case_win_fullscreen() {
	begin fullscreen "a floating window asks for full screen"
	hold
	cl_start a --app-id a --size 500x300 --fullscreen --title fs; cl_wait a 'w1 map' || fail "no map"; settle
	chk_flag a flag_fullscreen fullscreen 1
	chk_size a size $SCREEN_W $SCREEN_H
	local x y; x=$(win_get a x); y=$(win_get a y)
	chk origin "at 0,0" "$x,$y" "$x" -eq 0 -a "$y" -eq 0
	finish
}
# the test's tmux (the session T the shell's terminal runs)
tmx() { env -u TMUX -u TMUX_PANE TMUX_TMPDIR="$work/tmux" tmux "$@"; }
# every window of the session with its layout (pane ids, sizes, places): what full screen must give back
tmux_layout() { tmx list-windows -t T -F '#{window_layout}' | tr '\n' ' '; }
# fs_round TAG "WINCLIENT TIMES" [mid]: a docked guest goes full screen and comes back; the session's windows and
# panes after it are the ones before it, and the guest is where it was. mid: while full screen (the first second),
# the guest covers the screen from a space of its own
fs_round() {
	local tag=$1 times=$2 before after g0 g1 n
	before=$(tmux_layout)
	cl_start a --app-id a --size 500x300 --title fsd $times; cl_wait a 'w1 map' || fail "$tag: no map"; settle 0.8
	chk_flag a docked docked 1
	g0="$(win_get a x),$(win_get a y) $(win_get a w)x$(win_get a h)"
	cl_wait a 'w1 fullscreen' 6 || fail "$tag: full screen not asked"
	if [ -n "${3:-}" ]; then
		for n in $(seq 1 20); do sleep 0.1; win_read; [ "$(tmx list-windows -t T | wc -l)" -ge 2 ] && [ "$(win_get a w)" = "$SCREEN_W" ] && break; done
		settle 0.3
		chk_flag a fullscreen fullscreen 1
		n=$(tmx list-windows -t T | wc -l)
		chk spaced "a space of its own (2 windows)" "$n" "$n" -eq 2
		chk_size a size $SCREEN_W $SCREEN_H
	fi
	local want; want=$(echo "$times" | grep -o -- '--unfullscreen-after' | wc -l)
	for n in $(seq 1 80); do [ "$(grep -c '^w1 unfullscreen' "$work/cl-a.out")" -ge "$want" ] && break; sleep 0.1; done
	[ "$(grep -c '^w1 unfullscreen' "$work/cl-a.out")" -ge "$want" ] || fail "$tag: the way back not asked"
	for n in $(seq 1 30); do   # tmux has moved the pane back and the guest has its pane's size again
		sleep 0.2; win_read
		after=$(tmux_layout)
		[ "$after" = "$before" ] && ! win_has a fullscreen && [ "$(win_get a w)" != "$SCREEN_W" ] && break
	done
	settle 0.4; after=$(tmux_layout)
	chk_flag a not_fullscreen fullscreen 0
	chk_flag a still_docked docked 1
	chk layout "the session's windows and panes as before ($before)" "$after" "$after" = "$before"
	g1="$(win_get a x),$(win_get a y) $(win_get a w)x$(win_get a h)"
	chk place "the guest over its pane again ($g0)" "$g1" "$g1" = "$g0"
	finish
}
case_win_fullscreen_docked() {
	begin fs_alone "a docked guest, alone in its window, goes full screen (a space of its own) and comes back (a video)"
	fs_round fs_alone "--fullscreen-after 1500 --unfullscreen-after 3500" mid
	begin fs_toggle "full screen and back within 30 ms, twice (a quick double toggle)"
	fs_round fs_toggle "--fullscreen-after 1500 --unfullscreen-after 1530 --fullscreen-after 1560 --unfullscreen-after 1590"
	begin fs_split "two panes side by side: the guest comes back to its own, left of the other"
	local p; p=$(tmx split-window -h -d -t T:0 -P -F '#{pane_id}'); sleep 0.5
	fs_round fs_split "--fullscreen-after 1500 --unfullscreen-after 3500" mid
	tmx kill-pane -t "$p" 2>/dev/null; sleep 0.5
}
# space_back TAG BEFORE G0 [APP]: the session's tmux windows become BEFORE again (and the guest, app_id APP or a, is
# over its pane, at G0 unless empty)
space_back() {
	local after g1 n app=${4:-a}
	for n in $(seq 1 30); do sleep 0.2; after=$(tmux_layout); [ "$after" = "$2" ] && break; done
	settle 0.6; after=$(tmux_layout)
	chk_flag "$app" still_docked docked 1
	chk layout "the session's windows and panes as before ($2)" "$after" "$after" = "$2"
	g1="$(win_get "$app" x),$(win_get "$app" y) $(win_get "$app" w)x$(win_get "$app" h)"
	[ -n "$3" ] && chk place "the guest over its pane again ($3)" "$g1" "$g1" = "$3"
}
space_count() { tmx list-windows -t T | wc -l; }
case_win_space() {
	begin space_rule "a 'space' rule sends a docked guest to a space of its own; carbonian-ctl space brings it back"
	local before g0 n
	mkdir -p "$work/cfg/carbonian"; printf 'rule sp space\n' >"$work/cfg/carbonian/rules.conf"
	ctl rules reload
	before=$(tmux_layout)
	cl_start a --app-id sp --size 500x300 --title sp; cl_wait a 'w1 map' || fail "no map"
	for n in $(seq 1 30); do sleep 0.2; [ "$(space_count)" -ge 2 ] && break; done
	n=$(space_count); chk spaced "a space of its own (2 windows)" "$n" "$n" -eq 2
	settle 0.6
	ctl space; chk ctl "carbonian-ctl space answers ok" "$reply" "$reply" = ok
	space_back space_rule "$before" "" sp
	finish
	rm -f "$work/cfg/carbonian/rules.conf"; ctl rules reload
	begin space_toggle "carbonian-ctl space (Super+M) there and back, then twice in a row"
	before=$(tmux_layout)
	cl_start a --app-id a --size 500x300 --title sp; cl_wait a 'w1 map' || fail "no map"; settle 0.8
	g0="$(win_get a x),$(win_get a y) $(win_get a w)x$(win_get a h)"
	ctl space
	for n in $(seq 1 30); do sleep 0.2; [ "$(space_count)" -ge 2 ] && break; done
	n=$(space_count); chk spaced "a space of its own (2 windows)" "$n" "$n" -eq 2
	settle 0.6; ctl space
	space_back space_toggle "$before" "$g0"
	ctl space; ctl space   # there and back before tmux has answered the first
	space_back space_twice "$before" "$g0"
	finish
}
case_win_maximize() {
	begin maximize "a floating window asks to be maximized"
	hold
	cl_start a --app-id a --size 500x300 --maximize --title mx; cl_wait a 'w1 map' || fail "no map"; settle
	chk_inside a inside
	finish
}

# the app_id of the window that has the keyboard: `carbonian-ctl windows` lists them in focus order, the first on top
# (the headless shell has no keyboard, so the clients' activated state does not tell)
win_focused() { echo "$wins" | grep -m1 '^win ' | sed -n 's/.* app_id=\([^ ]*\) .*/\1/p'; }

case_win_minimized_flag() {
	begin minimized_flag "carbonian-ctl windows: minimized after a minimize, gone after an activate"
	hold
	cl_start a --app-id a --size 400x300 --title mf --minimize-after 500 --activate-after 1500
	cl_wait a 'w1 minimize' || fail "minimized_flag: no minimize"; settle
	chk_flag a after_minimize minimized 1
	cl_wait a 'w1 activate' || fail "minimized_flag: no activate"; settle
	chk_flag a after_activate minimized 0
	finish
}
case_win_minimize_focus() {   # closing a window gives the keyboard to the next one down, never to a minimized one
	begin minimize_focus "minimize a window, close another: the keyboard does not go to the minimized one"
	hold
	cl_start a --app-id a --size 400x300 --title mina --minimize-after 1500; cl_wait a 'w1 map' || fail "minimize_focus: no map"
	sleep 0.3
	cl_start b --app-id b --size 400x300 --title minb; cl_wait b 'w1 map' || fail "minimize_focus: no map of b"
	cl_wait a 'w1 minimize' || fail "minimize_focus: no minimize"; settle
	chk_flag a minimized minimized 1
	chk focus_b "b has the keyboard before it closes" "$(win_focused)" "$(win_focused)" = b
	kill -TERM "$cl_pid_b"
	for _ in $(seq 1 30); do win_read; echo "$wins" | grep -q ' app_id=b ' || break; sleep 0.1; done
	settle
	chk not_focused "the keyboard not on the minimized window after b closed" "$(win_focused)" "$(win_focused)" != a
	chk_flag a still_minimized minimized 1
	finish
}
case_win_rule_once() {   # a console rule applies once per window: a later title that still matches leaves it restored
	mkdir -p "$work/cfg/carbonian"; printf 'rule title:Sharing* console\n' >"$work/cfg/carbonian/rules.conf"
	ctl rules reload
	begin rule_once "rule title:... console matched at the map (docked), restored, then a matching title change"
	cl_start a --app-id a --size 500x300 --title "Sharing your screen" --activate-after 800 --title-late 1600 "Sharing a window"
	cl_wait a 'w1 map' || fail "rule_once: no map"; settle 0.3
	chk_flag a ruled console 1
	cl_wait a 'w1 activate' || fail "rule_once: no activate"; settle
	chk_flag a restored console 0
	cl_wait a 'title' || fail "rule_once: title not sent"; settle 0.8
	chk_flag a stays_restored console 0
	finish
	begin rule_once_float "the same for a guest of its own (floating: minimized)"
	hold
	cl_start a --app-id a --size 500x300 --title "Sharing your screen" --activate-after 800 --title-late 1600 "Sharing a window"
	cl_wait a 'w1 map' || fail "rule_once_float: no map"; settle 0.3
	chk_flag a ruled minimized 1
	chk not_focused "the keyboard not on it while minimized" "$(win_focused)" "$(win_focused)" != a
	cl_wait a 'w1 activate' || fail "rule_once_float: no activate"; settle
	chk_flag a restored minimized 0
	cl_wait a 'title' || fail "rule_once_float: title not sent"; settle 0.8
	chk_flag a stays_restored minimized 0
	chk focused "the keyboard on it after the restore" "$(win_focused)" "$(win_focused)" = a
	finish
	rm -f "$work/cfg/carbonian/rules.conf"; ctl rules reload
}

# popups: the client prints the position the compositor gave (relative to the window's geometry); the
# absolute one is the window's x,y plus it. cl_popup_abs TAG APP -> "X Y W H"
popup_abs() {
	local l x y wh; l=$(cl_last "$1" '^p1 configure' | tail -n 1)
	x=$(echo "$l" | sed -n 's/.* x=\([-0-9]*\).*/\1/p'); y=$(echo "$l" | sed -n 's/.* y=\([-0-9]*\).*/\1/p'); wh=$(echo "$l" | sed 's/.* y=[-0-9]* //')
	echo "$(( $(win_get "$2" x) + x )) $(( $(win_get "$2" y) + y )) ${wh%x*} ${wh#*x}"
}
chk_popup_on_screen() {   # TAG APP
	local x y w h; read -r x y w h < <(popup_abs "$1" "$2")
	chk "${3:-popup}" "popup ${w}x$h inside the screen" "at $x,$y ${w}x$h" "$x" -ge 0 -a "$y" -ge 0 -a $((x + w)) -le $SCREEN_W -a $((y + h)) -le $SCREEN_H
}
case_win_popup() {
	begin popup_corner "a menu 300x300 below-right of the bottom-right corner of a floating window, slide+flip allowed"
	hold
	cl_start a --app-id a --size 500x300 --title pw --popup 300x300 --popup-rect 490,290,1,1 --popup-anchor bottom_right --popup-gravity bottom_right --popup-adjust slide_x,slide_y,flip_x,flip_y
	cl_wait a '^p1 map' || fail "popup did not map"; settle
	chk_popup_on_screen a a on_screen
	finish
	begin popup_slide "the same, slide only"
	hold
	cl_start a --app-id a --size 500x300 --title pw --popup 400x500 --popup-rect 490,290,1,1 --popup-anchor bottom_right --popup-gravity bottom_right --popup-adjust slide_x,slide_y
	cl_wait a '^p1 map' || fail "popup did not map"; settle
	chk_popup_on_screen a a on_screen
	finish
	begin popup_tall "a 200x900 popup (taller than the screen), slide+resize allowed"
	hold
	cl_start a --app-id a --size 500x300 --title pw --popup 200x900 --popup-rect 10,10,100,20 --popup-anchor bottom_left --popup-gravity bottom_right --popup-adjust slide_x,slide_y,resize_x,resize_y
	cl_wait a '^p1 map' || fail "popup did not map"; settle
	chk_popup_on_screen a a on_screen
	finish
	begin popup_docked "a menu from a docked window (alone in the pane), slide+flip"
	cl_start a --app-id a --size 500x300 --title pw --popup 300x300 --popup-rect 1200,640,1,1 --popup-anchor bottom_right --popup-gravity bottom_right --popup-adjust slide_x,slide_y,flip_x,flip_y
	cl_wait a '^p1 map' || fail "popup did not map"; settle
	chk_popup_on_screen a a on_screen
	finish
}
case_win_yad() {   # a real toolkit: GTK's own dialog
	command -v yad >/dev/null || { echo "case yad: skipped (no yad)"; return; }
	begin yad "yad --text (GTK3 dialog), floating"
	hold
	WAYLAND_DISPLAY=$rt/wayland-0 XDG_RUNTIME_DIR=$rt GDK_BACKEND=wayland timeout 20 yad --title yadtest --text "hello" --button=ok:0 >"$work/yad.out" 2>&1 &
	cl_pids+=($!)
	for _ in $(seq 1 60); do win_read; echo "$wins" | grep -q 'title=yadtest' && break; sleep 0.2; done
	settle 0.8
	local app; app=$(echo "$wins" | grep 'title=yadtest' | sed -n 's/.* app_id=\([^ ]*\) .*/\1/p')
	chk listed "yad window listed" "app_id '$app'" -n "$app"
	[ -n "$app" ] && { chk_inside "$app" inside; chk_centred "$app" centred; }
	finish
}

# a panel's line of `carbonian-ctl windows`: sheet_get NAME FIELD (open, shown, suspended, pid)
sheet_get() { echo "$wins" | grep -E "^sheet name=$1 " | head -n 1 | sed -n "s/.* $2=\([-0-9]*\).*/\1/p"; }
case_win_panel_suspend() {   # xdg_toplevel suspended: set on a hidden panel, cleared before it shows
	begin panel_suspend "a hidden panel's toplevel is suspended, and unsuspended before it slides in (the monitor is a winclient)"
	[ -x "$work/bin/carbonian-monitor" ] || { echo "case panel_suspend: skipped (no fake panel)"; return; }
	expect monitor open
	cl_wait panel 'w1 map' 10 || { fail "panel_suspend: the panel did not map"; return; }
	settle 0.8
	chk open_shown "open: shown, not suspended" "shown=$(sheet_get monitor shown) suspended=$(sheet_get monitor suspended)" \
		"$(sheet_get monitor shown)" = 1 -a "$(sheet_get monitor suspended)" = 0
	local pid; pid=$(sheet_get monitor pid)
	expect monitor close
	settle 0.8   # the slide (280 ms) is over: wholly off screen
	chk closed_suspended "closed: hidden and suspended" "shown=$(sheet_get monitor shown) suspended=$(sheet_get monitor suspended)" \
		"$(sheet_get monitor shown)" = 0 -a "$(sheet_get monitor suspended)" = 1
	cl_wait panel '^w1 configure .*suspended' 3
	chk client_suspended "the client was told suspended" "$(cl_last panel '^w1 configure')" -n "$(cl_last panel '^w1 configure' | grep suspended)"
	local before; before=$(wc -l <"$work/cl-panel.out")
	expect monitor open
	win_read   # in the same turn as the opening: the state is already cleared when its tree is shown
	chk reopen_unsuspended "reopened: unsuspended as it is shown" "shown=$(sheet_get monitor shown) suspended=$(sheet_get monitor suspended)" \
		"$(sheet_get monitor shown)" = 1 -a "$(sheet_get monitor suspended)" = 0
	local cfg="" i
	for i in $(seq 1 30); do
		cfg=$(tail -n +"$((before + 1))" "$work/cl-panel.out" | grep -E '^w1 configure' | tail -n 1)
		[ -n "$cfg" ] && break; sleep 0.1
	done
	chk client_unsuspended "the client was told it is no longer suspended" "${cfg:-no configure}" -n "$cfg" -a -z "$(echo "$cfg" | grep suspended)"
	expect monitor close; settle 0.8
	[ -n "$pid" ] && [ "$pid" -gt 0 ] && kill -TERM "$pid" 2>/dev/null
	finish
}

run_windows() {
	local only=${1:-} c
	ctl windows
	[ "$(echo "$reply" | grep -c '^win ')" -ge 1 ] || die "carbonian-ctl windows does not list the session terminal"
	for c in $(declare -F | sed -n 's/^declare -f case_win_//p'); do
		case "$c" in "$only"*) "case_win_$c" ;; esac
	done
	echo "windows: $passed passed, $failed_now failed, $known_hit known failures, $fixed_hit fixed (see tests/windows-known-failures.md)"
}
