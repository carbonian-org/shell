// What the control socket understands (ctl.c), one line per verb: carbonian-ctl describe prints it as JSON
// (carbonian-mcp makes its tools from it, so they never drift from the shell). A verb added to ctl_run gets
// a line here too (tests/ctl-verbs.sh checks).
//   tier:  "read"    only tells (state, windows, caps)
//          "change"  changes something that the same verb puts back (dnd, night, a panel)
//          "confirm" a person should say yes first (lock, power off, display)
//   bare:  what the verb does with no argument: "reads" (answers how it is) or "acts" (opens, toggles, starts)
//   internal: for the shell's own programs (the XR runtime's hook, the notification daemon), not for a person
#ifndef CTL_VERBS_H
#define CTL_VERBS_H

struct ctl_verb {
	const char *verb, *args, *help, *tier, *bare;
	int internal;
};

static const struct ctl_verb ctl_verbs[] = {
	{"state", "", "What is open: ok session drawer=0 widgets=0 quick=0 launcher=0 overview=0 hotspot=0 monitor=0 (login instead of session on the login screen)", "read", "reads", 0},
	{"windows", "", "One line per mapped window: pid, id, geometry, flags (floating, docked, minimized, maximized, fullscreen, dialog...), app_id, title; then one line per panel", "read", "reads", 0},
	{"caps", "", "What this machine gives the shell: the renderer, explicit sync, colour transform, and each screen (name, mode, scale, gamma, VRR, internal or external, on or off)", "read", "reads", 0},
	{"drawer", "[open|close|reload]", "The drawer (the app list) panel: open, close, or open/close in turn with no argument; reload starts its programs again", "change", "acts", 0},
	{"widgets", "[open|close|reload]", "The widgets panel (clock, calendar, weather, now playing, to-do): open, close, toggle; reload starts the widgets again", "change", "acts", 0},
	{"quick", "[open|close|reload]", "The quick settings panel: open, close, toggle; reload starts it again", "change", "acts", 0},
	{"launcher", "[open|close|reload]", "The launcher (type to run an app): open, close, toggle", "change", "acts", 0},
	{"hotspot", "[open|close|reload]", "The hotspot panel: open, close, toggle; reload reads hotspot.conf again", "change", "acts", 0},
	{"monitor", "[open|close|reload]", "The system monitor panel: open, close, toggle", "change", "acts", 0},
	{"overview", "[open|close]", "The overview of every window: open, close, toggle", "change", "acts", 0},
	{"palette", "", "Read the colour palette again (carbonian-palette set NAME changes it and then does this)", "change", "acts", 0},
	{"filter", "[NAME|next|toggle|reload]", "The colour filter of the screens: off, grayscale, eink, sepia, invert or one of filters.conf; toggle is off/grayscale", "change", "reads", 0},
	{"style", "[NAME|next|toggle|reload]", "The screen style: off, scanlines, soft, crt, aperture, phosphor or one of style.conf; toggle is off/crt", "change", "reads", 0},
	{"night", "[on|off|auto|toggle|next] [KELVIN]", "The night light (warmer colours); KELVIN from 1500 to 6500; auto follows sunset and sunrise", "change", "reads", 0},
	{"animations", "[normal|fast|reduced|off|next]", "How much animation there is", "change", "reads", 0},
	{"hints", "[on|off]", "The key hints shown while Super is held alone", "change", "reads", 0},
	{"dnd", "[on|off|toggle]", "Do not disturb: notifications are not shown as toasts (critical ones still are)", "change", "reads", 0},
	{"toasts", "[top|bottom|pile|queue|next]", "Where notifications appear and whether they pile up or wait their turn", "change", "reads", 0},
	{"touchpad", "[on|off|toggle]", "The touchpad on or off", "change", "reads", 0},
	{"pointer", "", "Where the pointer is, in the layout's pixels (read-only: for tests and for checking a touch screen)", "read", "reads", 0},
	{"idle", "[on|off|toggle]", "Idle actions (lock, screens off after a while): off means stay awake", "change", "reads", 0},
	{"scale", "[SCREEN] [1|1.25|1.5|1.75|2|next]", "The scale of a screen (the one in use if none is named)", "change", "reads", 0},
	{"display", "[extend|mirror|internal|external|next] | primary NAME|auto | layout | place NAME X Y|auto", "How several screens are used, and which is the main one (layout tells where each is; place NAME X Y puts one there, auto forgets it); a wrong choice can leave no screen lit", "confirm", "reads", 0},
	{"screen", "[add NAME WxH [right-of|left-of|above|below OUTPUT] [scale S] [replace]|remove NAME|list]", "Virtual screens, for a phone or a tablet used as one more screen: add makes an output of that size beside the others (right-of, left-of, above or below picks the place; screens.conf remembers a name's place and scale), remove takes it away, list (or no argument) tells how they are", "change", "reads", 0},
	{"power", "[on|off]", "Turn the screens off (dark, nothing locked) and on again, the layout kept; any key or the mouse does not wake them, power on does. To lock the screen, lock", "confirm", "reads", 0},
	{"lock", "", "Lock the screen: the session locked, the password needed to come back", "confirm", "acts", 0},
	{"shot", "", "Start the area picker of the Print key (a screenshot of a part of the screen, chosen with the mouse)", "change", "acts", 0},
	{"space", "", "The docked app that has the keyboard to a space of its own, or back to its pane (Super+M)", "change", "acts", 0},
	{"rename", "[NAME]", "Rename the current tab (a tmux window); with no name, the prompt asks", "change", "acts", 0},
	{"rules", "[reload]", "The window rules: how many there are; reload reads them again", "read", "reads", 0},
	{"tabs", "reload", "Read tabs.conf again (what names the tabs)", "change", "acts", 0},
	{"vr home", "[on|off|recenter|floor|reload|pin|unpin|stop|scale WIDTH|mode [hybrid|exclusive|auto|toggle]|mouse [on|off|toggle]|play [auto|flat|panel|360|360tb|180|180mono] FILE|view [--real] FILE|animate WORDS|open COMMAND]",
		"The shell in VR: on/off; recenter; play a video in the headset; view a 3D file (OBJ, STL, PLY) as an object; animate the last model (spin 30deg/s, bob 5cm 4s, move DX DY DZ 6s, pulse 10% 2s, orbit, path, stop); open COMMAND shows its window in VR", "change", "reads", 0},
	{"vr", "[on|off]", "VR mode, set by the XR runtime's session hook: the desktop drawn at a low rate while a VR session runs", "change", "reads", 1},
	{"toast", "\tID\tURGENCY\tAPP\tSUMMARY\tBODY", "A notification shown as a toast (the notification daemon's; tabs between the fields)", "change", "acts", 1},
	{"watch", "", "The state line now and again at each change, on a connection that stays open", "read", "reads", 1},
};

#endif
