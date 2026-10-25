// carbonian-shell: the Carbonian Wayland compositor ("the house"; foot is who lives in it).
//
// -g: the login screen (greetd's greeter), drawn by the compositor itself (greeter.c).
//
// Phase 0: one terminal, the whole screen. The startup command (-s, normally foot running
// the login shell) is mapped full screen over the Carbonian background, without client-side
// decorations; when it exits, the session ends. Ctrl+Alt+F1..F12 switch virtual terminals.
// Screen capture (wlr-screencopy) is available to clients such as grim, and virtual
// keyboards (wtype) can type into the session: scripted QA and demo recordings.
//
// Built on wlroots 0.18 (lean Carbonian build: pixman rendering, KMS + libinput). Derived from
// tinywl (CC0); see LICENSE for this file's MIT terms.
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <math.h>
#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <ctype.h>
#include <dirent.h>
#include <fnmatch.h>
#include <dlfcn.h>
#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <wlr/backend.h>
#include <wlr/render/gles2.h>
#include <wlr/render/pixman.h>
#include <wlr/backend/session.h>
#include <drm_fourcc.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_texture.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <xf86drm.h>
#include <wlr/render/pass.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <libinput.h>
#include <wlr/backend/libinput.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_switch.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_xdg_foreign_registry.h>
#include <wlr/types/wlr_xdg_foreign_v1.h>
#include <wlr/types/wlr_xdg_foreign_v2.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/util/region.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/render/color.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_keyboard_shortcuts_inhibit_v1.h>
#include <wlr/types/wlr_tearing_control_v1.h>
#include <wlr/types/wlr_security_context_v1.h>
#include <wlr/types/wlr_content_type_v1.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_xdg_dialog_v1.h>
#include <wlr/types/wlr_xdg_system_bell_v1.h>
#include <wlr/types/wlr_xdg_toplevel_icon_v1.h>
#include <wlr/types/wlr_xdg_toplevel_tag_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_tablet_v2.h>
#include <wlr/types/wlr_tablet_tool.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <xkbcommon/xkbcommon.h>

#include "anim.h"
#include "canvas.h"
#include "dock.h"
#include "ime.h"
#include "frame.h"
#include "greeter.h"
#include "handoff.h"
#include "overview.h"
#include "panes.h"
#include "shutdown.h"
#include "palette.h"
#include "controls.h"

// A sheet: a terminal on a tmux session of its own (built by a script from its .conf: one pane per
// slot, terminal apps or graphical ones docked in them), sliding in over the spaces and staying
// running when it slides out. The drawer comes in from the right (notifications, calendar); the
// widgets come down from the top, over the whole space.
struct sheet {
	struct shell *shell;
	const char *name;                  // "drawer", "widgets": the session, and its script
	const char *command;               // what starts its terminal
	char edge;                         // 'r': in from the right; 't': down from the top; 'q': a card
	                                   // over the status line's right end, rising as it fades in
	pid_t pid;                         // its terminal, once started
	struct toplevel *top;
	bool open;                         // wanted open (it may still be sliding)
	long start;                        // sliding since (0: still)
	float from;                        // how far out it was when this slide began (0..1)
	float held;                        // following the fingers: how far out (0..1); < 0: not
	struct wl_event_source *timer;
	struct toplevel *back;             // who had the keyboard before it opened
	struct wlr_scene_rect *edges[4];   // its lilac edge (one rect, or four for a card)
	int nedges;
	int bw;                            // the edge's thickness (2 px; 4 for the hot spot)
	struct wlr_scene_rect *dim;        // the hot spot: the screen under it, dimmed (a sibling, under it)
	struct wlr_scene_rect *shadow[3];  // the hot spot's shadow: three layers, each wider and fainter
};

// a window rule (rules.conf): which windows (app_id or title glob), and what happens to them
enum rule_action { RULE_SPACE, RULE_FULLSCREEN, RULE_CONSOLE, RULE_KEYS };
#define MAX_RULES 64
struct window_rule {
	char pat[96];
	bool title;      // the pattern is for the title, not the app_id
	int action;
};

struct shell {
	struct wl_display *display;
	struct wlr_backend *backend;
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_scene_rect *background;
	struct wlr_scene_rect *bar_fill;   // under the terminal's last whole row: the status bar's colour to the screen's edge
	int term_h, term_y;                // the session terminal's height now (whole rows) and where it starts: what is left of the screen goes above it, so the bar sits at the bottom, margin only under it

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_toplevel;
	struct wl_listener new_popup;
	struct wl_list toplevels;

	struct wlr_xdg_decoration_manager_v1 *decorations;
	struct wl_listener new_decoration;
	struct wlr_server_decoration_manager *server_decorations;   // the KDE one GTK 3 uses

	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	bool cursor_ours;       // our image (or none, on the login screen) is set, not a client's
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;
	// touchpad gestures: three fingers are the shell's (spaces); the rest go to the client
	struct wlr_pointer_gestures_v1 *gestures;
	struct wl_listener swipe_begin, swipe_update, swipe_end;
	struct wl_listener pinch_begin, pinch_update, pinch_end;
	struct wl_listener hold_begin, hold_end;
	bool swipe_ours;                   // this swipe is a shell gesture
	bool tap3;                         // a three-finger tap's press went to the drawer: so does its release
	char swipe_axis;                   // 'h' or 'v' once it is clear; 0 before
	double swipe_dx, swipe_dy;         // how far the fingers went, px
	int swipe_to;                      // the space it is heading to: -1, 0 (none: rubber band), +1
	int swipe_dir;                     // the way the space is dragged once it is clear: +1 next, -1 previous, 0 not yet
	double swipe_sx;                   // where the dragged space is, smoothed (px)
	uint32_t swipe_ms;                 // time of the last update, for the smoothing
	struct wl_event_source *swipe_timer;   // the space springs back when the swipe falls short
	int swipe_back_from;
	struct canvas *swipe_new;          // "new space", in the gap past the last space
	struct wlr_scene_buffer *swipe_peek;   // the next space as it was left, coming in behind the dragged one
	int swipe_peek_dir;
	bool swipe_new_armed;              // far enough: letting go makes the space
	long swipe_back_start;

	struct wlr_seat *seat;
	struct wl_listener new_input;
	struct wlr_output_manager_v1 *output_manager;   // wlr-output-management: wlr-randr, kanshi
	struct wlr_cursor_shape_manager_v1 *cursor_shape;   // apps name a cursor, the theme draws it
	struct wl_listener request_set_shape;
	struct wlr_idle_notifier_v1 *idle;                 // ext-idle-notify: lock and blank on idle
	struct wlr_idle_inhibit_manager_v1 *idle_inhibit;  // a video playing keeps the screen on
	struct wl_listener new_idle_inhibitor;
	struct wlr_relative_pointer_manager_v1 *relative_pointer;   // games, Blender, VM clients
	struct wlr_pointer_constraints_v1 *constraints;    // the pointer locked or kept in a window
	struct wlr_pointer_constraint_v1 *constraint;      // the one active now (the focused surface's)
	struct wl_listener new_constraint, constraint_destroy, focus_change;
	struct ime *ime;                   // input methods (fcitx5, IBus): ime.c
	// the Print key: an area picked on the screen (shot_*), then carbonian-shot takes it
	bool shot_selecting, shot_dragging;
	double shot_x0, shot_y0;
	struct wlr_scene_tree *shot_tree;
	struct wlr_scene_rect *shot_dim[4], *shot_edge[4];
	struct wl_event_source *shot_timer;
	char shot_cmd[160];
	// the screen being shared or recorded (wlr-screencopy asked frame after frame): the status line says
	struct wlr_screencopy_manager_v1 *screencopy;
	int ext_captures;                  // ext-image-copy-capture sessions open (a screencast, a recorder)
	struct wl_listener new_capture;
	// an app holding the keyboard shortcuts (a VM, a remote desktop): keyboard-shortcuts-inhibit
	struct wlr_keyboard_shortcuts_inhibit_manager_v1 *kbd_inhibit;
	struct wl_listener new_kbd_inhibitor;
	struct wlr_surface *kbd_inhibit_told, *kbd_inhibit_revoked;
	struct wlr_tearing_control_manager_v1 *tearing;   // full-screen games may ask for no vsync
	struct wlr_security_context_manager_v1 *security; // sandboxed apps (Flatpak): fewer protocols
	bool explicit_sync;                // linux-drm-syncobj offered (the renderer and display can)
	struct wl_listener new_virtual_pointer, power_set_mode, bell_ring;
	struct wlr_scene_tree *bell;       // the visual bell, a moment
	struct wl_event_source *bell_timer;
	struct wl_event_source *share_timer;
	int share_streak;
	long share_seen;
	bool sharing;
	// night light: warmer colours through the screens' gamma tables (night_*)
	int night_mode;                    // 0 off, 1 on, 2 auto (between night_from and night_to)
	int night_temp;                    // kelvin at night (4000)
	int night_from, night_to;          // minutes of the day (20:00, 06:30)
	double night_cur, night_start_k, night_goal;   // kelvin on the screens now, and the fade to the goal
	long night_fade_start;
	struct wl_event_source *night_timer;
	// colour filter (grey, e-ink, ...): the GLES2 renderer's colour matrix (a wlroots patch), faded
	int filter;                        // the one wanted (FILTERS index; 0 is none)
	float filter_from_m[9], filter_from_s[3], filter_cur_m[9], filter_cur_s[3];
	long filter_start;
	struct wl_event_source *filter_timer;
	void (*filter_set)(struct wlr_renderer *, const float *, const float *);
	void (*crt_set)(struct wlr_renderer *, float, float, float, float, float, float);   // the CRT look (wlroots patch)
	void (*curve_set)(struct wlr_renderer *, float);   // the curved screen (wlroots patch)
	float crt_curve;                   // the curve of the style on (0: flat): set around each output frame
	void (*post_on_set)(struct wlr_renderer *, bool);
	void (*post_shader_set)(struct wlr_renderer *, const char *);
	const char *(*post_error_get)(struct wlr_renderer *);
	bool post_user;                    // a shader of the user's is the second drawing
	struct wl_event_source *post_timer;   // frames for a shader that moves (it uses `time`)
	char post_shader[40];              // its name, for the reply of carbonian-ctl style
	int crt;                           // the look wanted (CRTS index; 0 is none)
	void (*scanout_set)(struct wlr_scene *, bool);   // wlr_scene_set_direct_scanout (same patch)
	struct wlr_foreign_toplevel_manager_v1 *ftl_manager;   // other programs' bars and switchers see the windows
	struct window_rule rules[MAX_RULES];
	int nrules;
	struct wlr_tablet_manager_v2 *tablets;   // pens: pressure and tilt to apps that ask (tablet-v2)
	struct wl_listener tool_axis, tool_proximity, tool_tip, tool_button;
	bool awake;                        // "stay awake": idle never comes (~/.config/carbonian/idle)
	struct wlr_session_lock_manager_v1 *lock_manager;   // ext-session-lock: the locker draws, we hold
	struct wlr_session_lock_v1 *lock;  // the locker's lock (NULL once it is gone)
	bool locked;                       // locked: stays so when the locker dies, until one unlocks
	long lock_respawned;               // when a dead locker was started again
	struct wlr_scene_tree *lock_tree;  // over everything while locked: the background, the locker
	struct wl_listener new_lock, lock_new_surface, lock_unlock, lock_destroy;
	struct wl_listener output_apply, output_test;
	bool lid_closed;                 // the laptop's lid: closed with a screen plugged in, the panel goes off
	struct wl_listener request_cursor;
	struct wl_listener request_set_selection;
	struct wl_listener request_set_primary_selection;
	struct wlr_xdg_activation_v1 *activation;
	struct wl_listener request_activate;
	struct wl_list keyboards;
	struct wlr_virtual_keyboard_manager_v1 *virtual_keyboards;
	struct wl_listener new_virtual_keyboard;

	struct wlr_output_layout *output_layout;
	struct wl_list outputs;
	struct output *primary;   // the screen the terminal, the panels and the login screen live on
	struct wlr_scene_tree *covers;   // the background over the other screens (see screen_covers)
	struct wlr_scene_tree *others;   // the other screens' terminals, over their covers
	char tmux_session[64];           // the session the main screen shows (-t), once it exists
	struct output *panel_screen;     // where the panels open: the screen in use when one opened
	struct output *swipe_screen;
	bool swipe_fired;                 // an up or down swipe already did what it does     // a swipe begun over a screen beside the main one
	struct output *pointer_screen;   // the screen the pointer is on (NULL: the main one): the screen in use
	struct wlr_scene_tree *slides;   // the other screens' slides (pictures), over their terminals
	struct canvas *osd;              // a word on the main screen for a moment (Super+P: the mode)
	struct canvas *hints;            // the Super shortcuts, while Super alone is held (keyhints_*)
	struct toast *toasts;            // notifications on screen for a moment (toast_*), newest first
	struct wl_event_source *toast_timer;
	bool toast_bottom;               // ~/.config/carbonian/toasts: "bottom" (else top)
	bool toast_queue;                // ... "queue": one at a time (else "pile": several at once)
	bool dnd;                        // do not disturb: no toasts (a critical one still shows)
	struct wl_event_source *hints_timer;
	bool hints_off;                  // ~/.config/carbonian/key-hints says "off"
	bool hints_armed;
	struct wl_event_source *osd_timer;
	int display_mode;         // DISPLAY_* (screens_apply)
	bool powered_off;         // carbonian-ctl power off (idle): the screens dark, the layout kept
	char primary_key[200];    // the main screen chosen (output_key), empty: the laptop's panel
	bool stopping;            // past the main loop: outputs go away, nothing to lay out
	struct wl_listener new_output;

	bool greeter_mode;      // -g
	bool handoff;           // -g at the first start: the boot left its shards on screen
	struct greeter *greeter;
	struct text_font *frame_font;   // window titles
	struct shutdown_watch *shutdown;   // the curtain at shutdown/reboot
	struct dock *dock;                 // the tmux panes guests are docked to
	struct pane_handles *handles;      // split and resize the panes with the mouse (panes.h)
	struct wlr_scene_tree *handles_tree;   // over the terminal
	const char *handles_cursor;        // the cursor the handles show, or NULL (the client's)
	struct toplevel *hover_top;        // the guest whose frame the pointer is over or near
	const char *our_cursor;            // the image we set last (with cursor_ours)
	long dock_hold_until;              // keys on their way to tmux: foot keeps the keyboard

	// spaces: the tmux windows of the session, side by side; switching slides between them
	struct wlr_scene_tree *live;       // the terminal and the docked guests: the space on screen
	struct wlr_scene_tree *leaving;    // what slides out: a picture of the terminal, its guests
	struct wlr_scene_tree *above;      // guests of their own (not docked), the dots
	struct wlr_scene_buffer *snap;     // the picture of the outgoing space (the terminal's buffer, held)
	struct canvas *dots;               // one dot per space, while sliding
	struct wl_event_source *slide_timer;
	bool slide_pending;                // picture taken; which way to go comes with tmux's answer
	long slide_deadline;               // no answer by then: no slide
	long slide_start;                  // sliding since (0: not)
	int slide_dir;                     // +1: the new space comes in from the right
	int slide_from;                    // where the outgoing space was when the slide began (a swipe)
	int window_index;                  // the window on screen as tmux last said (-1: not known)
	long dots_start, dots_until;
	struct canvas *status;             // the status line held still while the spaces slide
	int status_row_y;                  // its row in the terminal's buffer
	unsigned term_commits;             // the terminal's commits, counted...
	unsigned status_seen;              // ...and the one the still status row was copied from
	bool slide_hold;                   // a guest coming in is still taking its new size
	long slide_hold_until;
	int frames;                        // frames shown while sliding, and their spacing (debug)
	long frame_last, frame_sum, frame_worst;

	struct sheet drawer;               // from the right: notifications, calendar (carbonian-drawer)
	struct sheet widgets;              // from the top: the widgets (carbonian-widgets)
	struct sheet quick;                // the quick settings card (carbonian-quick)
	struct sheet launcher;             // the launcher card, in the middle (carbonian-launch)
	struct sheet hotspot;              // the hot spot: 80% of the screen over a shadow, from the lower left corner (carbonian-hotspot)
	struct sheet monitor;              // the hardware monitor, the same style (carbonian-monitor): a click on the system figures
	struct wl_event_source *hotcorner_timer;   // the pointer rested in the screen's lower left corner this long
	bool hotcorner_in;               // it is in the corner now (it opens the hot spot once per visit)
	struct canvas *corner_glow;      // the faint glow in that corner, brighter as the pointer nears it
	int hotcorner_corner;            // hotspot.conf "corner": 0 bottom-left, 1 bottom-right, 2 top-left, 3 top-right, -1 none
	int hotcorner_ms;                // "dwell": how long the pointer rests in it
	bool corner_glow_off;            // "glow off"
	int hotspot_size_pct;            // "size": the panels' share of the screen (the hot spot and the monitor)
	struct overview *overview;         // every space at once (three fingers up, Super+Up)
	struct wlr_scene_rect *widgets_strip, *widgets_grip;   // under the widgets panel: a strip of its own, and in it the pill: click it or pull it up to put them away
	bool grip_press;                   // pressed on it
	double grip_y0;                    // where
	int ov_press;                      // a space pressed in the overview (window index), -1: none
	double ov_px, ov_py;               // where it was pressed
	bool ov_drag;                      // dragged far enough to reorder
	struct wlr_buffer *widgets_picture;   // the widgets as they last closed, small (for it)
	struct wlr_buffer *hotspot_picture, *monitor_picture;   // the hot spot and the monitor, the same
	// the overview live: the spaces not on screen drawn from their panes' text, once a second
	struct wl_event_source *overview_timer;
	struct text_font *preview_font;    // small: a space's whole grid at a fraction of the size
	struct { int space; int waiting; struct text_grid *grid; } previews[16];
	int npreviews;

	pid_t child;            // the startup command; the session ends with it
	int child_status;
};

// the screens' modes (screens_apply)
enum { DISPLAY_EXTEND, DISPLAY_MIRROR, DISPLAY_INTERNAL, DISPLAY_EXTERNAL };

struct output {
	struct wl_list link;
	struct shell *shell;
	struct wlr_output *wlr_output;
	float scale;               // the scale wanted for this monitor (~/.config/carbonian/scales; 1)
	struct wlr_color_transform *night;   // night light's warmer colours (or NULL)
	bool night_dirty;          // ... changed: into the screen's gamma table with the next frame
	bool gamma_refused;        // the driver turned the gamma table down (NVIDIA's HDMI): the renderer's way
	pid_t term_pid;            // extend, beside the main screen: the terminal started for this screen
	struct toplevel *term;     // ... once it has a window
	// a change of space on this screen, slid like the main screen's (screen_slide_*): pictures of
	// the terminal before and after, cut to the screen, while the terminal itself is hidden
	struct wlr_scene_buffer *slide_old, *slide_new;
	struct wl_event_source *slide_timer;
	long slide_start;
	int slide_dir;            // +1: the next space comes in from the right
	bool slide_waiting;       // the command is sent: waiting for the terminal's new frame
	struct wl_listener frame;
	struct wl_listener request_state;
	struct wl_listener destroy;
};

// a notification for a moment, drawn by the shell (carbonian-notify sends it: "toast" on the
// control socket)
struct toast {
	struct toast *next;
	uint32_t id;
	int urgency;              // 0 low, 1 normal, 2 critical
	char app[64], summary[200], body[400];
	int count;                // the same one again while on screen: one card, "x N"
	struct canvas *c;
	long shown;               // when it came on screen (0: waiting, queue style)
	long until;               // when it goes
	long leaving;             // when it started to go (0: not yet)
	float y, y_from, y_to;    // where it is, where its move started, and where it is going
	long moved;               // when its move started
	int w, h;
};

struct toplevel {
	struct wl_list link;
	struct shell *shell;
	struct wlr_xdg_toplevel *xdg_toplevel;
	struct wlr_scene_tree *frame_tree;   // the frame (guests only) and the window
	struct wlr_scene_tree *scene_tree;   // the window's surfaces, inside frame_tree
	bool floating;          // not the session's own terminal: a guest, centred over it
	struct output *screen;  // the terminal of a screen beside the main one (extend): see screens_terms
	bool screen_term;       // ... for its whole life, also while it closes (its screen gone or off)
	struct output *out;     // a guest on a screen beside the main one (NULL: the main screen)
	struct sheet *sheet;    // a sheet's terminal (neither the session's nor a guest)
	struct frame *frame;
	bool maximized;
	int restore_width, restore_height;
	bool docked;            // lives in a tmux pane: see dock.h
	char pane[16];
	int dock_w, dock_h;     // the content size last asked for
	char home_window[16];   // in a space of its own: the tmux window it came from ("" = home)
	bool leaving;           // sliding out with the picture of its space
	bool console;           // docked, and its pane's console shows instead of it
	bool fullscreen;        // the whole screen, no frame (docked: in a space of its own)
	bool fs_spaced;         // full screen moved its pane to a space of its own: back home after
	struct wlr_scene_tree *fs_from;   // a guest of its own: where it was before (above)
	bool arriving;          // its pane went to the space coming in: waits there for its new size
	uint32_t arrive_serial; // the configure with that size
	struct wl_event_source *fade;   // the session's terminal fades in from the background
	long fade_start;
	struct wl_listener set_title;
	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_maximize;
	struct wl_listener request_fullscreen;
	struct wl_listener request_minimize;
	struct wl_listener set_app_id;
	struct wlr_foreign_toplevel_handle_v1 *ftl;   // its handle for foreign toplevel management
	struct wl_listener ftl_activate, ftl_close, ftl_minimize;
};

struct popup {
	struct wlr_xdg_popup *xdg_popup;
	struct wl_listener commit;
	struct wl_listener destroy;
};

struct decoration {
	struct wlr_xdg_toplevel_decoration_v1 *wlr;
	struct wl_listener request_mode;
	struct wl_listener destroy;
};

struct keyboard {
	struct wl_list link;
	struct shell *shell;
	struct wlr_keyboard *wlr_keyboard;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
};

// ---- layout: everything is full screen ----

// the main screen (several screens: the one the terminal and the panels live on, see screens_apply)
static struct wlr_box screen_box(struct shell *shell) {
	struct wlr_box box = {0};
	wlr_output_layout_get_box(shell->output_layout,
		shell->primary != NULL ? shell->primary->wlr_output : NULL, &box);
	if (wlr_box_empty(&box)) wlr_output_layout_get_box(shell->output_layout, NULL, &box);
	return box;
}

// layout.conf (/etc/carbonian, then ~/.config/carbonian, which wins), "key Npx" per line:
//   margin-bottom 8px   that much of the screen's bottom edge under the terminal (the status line rises;
//                       the palette's background shows below it)
//   guest-padding 4px   a docked guest sits that far inside its pane, all round
// Read once.
static int layout_value(const char *name) {
	static int margin = -1, padding = -1;
	if (margin < 0) {
		margin = padding = 0;
		char user[512] = "";
		const char *home = getenv("HOME");
		if (home) snprintf(user, sizeof user, "%s/.config/carbonian/layout.conf", home);
		const char *files[] = {"/etc/carbonian/layout.conf", user};
		for (int i = 0; i < 2; i++) {
			FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
			if (f == NULL) continue;
			char line[256], key[64];
			int v;
			while (fgets(line, sizeof line, f)) {
				if (line[0] == '#' || sscanf(line, "%63s %d", key, &v) != 2 || v < 0 || v > 200) continue;
				if (strcmp(key, "margin-bottom") == 0) margin = v;
				else if (strcmp(key, "guest-padding") == 0) padding = v;
			}
			fclose(f);
		}
	}
	return strcmp(name, "margin-bottom") == 0 ? margin : padding;
}

static int margin_bottom(void) {
	return layout_value("margin-bottom");
}

// the session terminal's height: the screen less the margin, cut down to whole rows (what is left
// under the last row would be the background's colour, not the status bar's)
static int terminal_height(struct shell *shell) {
	return shell->term_h > 0 ? shell->term_h : screen_box(shell).height - margin_bottom();
}

// the background: under every screen
static void fit_background(struct shell *shell) {
	struct wlr_box box = {0};
	wlr_output_layout_get_box(shell->output_layout, NULL, &box);
	wlr_scene_rect_set_size(shell->background, box.width, box.height);
	wlr_scene_node_set_position(&shell->background->node, box.x, box.y);
}

static pid_t spawn(const char *cmd);
static struct wlr_scene_buffer *picture_of(struct toplevel *term, struct wlr_scene_tree *parent);
static bool overview_up(struct shell *shell);
static bool rules_keep_prefix(struct toplevel *toplevel);
static void overview_reorder(struct shell *shell, int dx);
static void focus_toplevel(struct toplevel *toplevel);
static void idle_activity(struct shell *shell);
static struct wlr_keyboard_shortcuts_inhibitor_v1 *kbd_inhibitor_active(struct shell *shell);
static void kbd_inhibit_refresh(struct shell *shell);
static bool output_turn_on(struct shell *shell, struct wlr_output *o, struct wlr_output_mode *mode);
static void shot_begin(struct shell *shell);
static void shot_end(struct shell *shell, const struct wlr_box *box);
static void shot_screen_at(struct shell *shell, struct output *o);
static void shot_place(struct shell *shell);
static bool node_in_tree(struct wlr_scene_node *node, struct wlr_scene_tree *tree);
static long now_ms(void);
#ifndef SLIDE_MS
#define SLIDE_MS 560
#endif

// ---- a curved screen: where the pointer is on the picture is not where it is in the layout. The renderer
// shows, at a position c of an output (-1..1 on each axis), what is at s = c * (1 + k * (cy^2, cx^2)) of the
// layout; the pointer sits where the user sees it (the cursor's position), and acts on what is there ----
static void ptr_map(struct shell *shell, double *x, double *y) {
	*x = shell->cursor->x;
	*y = shell->cursor->y;
	if (shell->crt_curve <= 0) return;
	struct wlr_output *wo = wlr_output_layout_output_at(shell->output_layout, *x, *y);
	if (wo == NULL) return;
	struct wlr_box b = {0};
	wlr_output_layout_get_box(shell->output_layout, wo, &b);
	if (b.width <= 0 || b.height <= 0) return;
	double cx = (*x - b.x) / b.width * 2 - 1, cy = (*y - b.y) / b.height * 2 - 1, k = shell->crt_curve;
	double sx = cx * (1 + k * cy * cy), sy = cy * (1 + k * cx * cx);
	sx = sx < -1 ? -1 : (sx > 1 ? 1 : sx);
	sy = sy < -1 ? -1 : (sy > 1 ? 1 : sy);
	*x = b.x + (sx + 1) / 2 * (b.width - 1);
	*y = b.y + (sy + 1) / 2 * (b.height - 1);
}

static double ptr_x(struct shell *shell) { double x, y; ptr_map(shell, &x, &y); return x; }
static double ptr_y(struct shell *shell) { double x, y; ptr_map(shell, &x, &y); return y; }

// the screen under a point (NULL: none, or the main one)
static struct output *output_at(struct shell *shell, double x, double y) {
	struct wlr_output *o = wlr_output_layout_output_at(shell->output_layout, x, y);
	struct output *out;
	wl_list_for_each(out, &shell->outputs, link) {
		if (out->wlr_output == o) return out == shell->primary ? NULL : out;
	}
	return NULL;
}

// a screen's box; the main screen's for NULL, or for a screen that is off or not laid out
static struct wlr_box output_box(struct shell *shell, struct output *o) {
	struct wlr_box b = {0};
	if (o != NULL && o->wlr_output->enabled) wlr_output_layout_get_box(shell->output_layout, o->wlr_output, &b);
	if (wlr_box_empty(&b)) b = screen_box(shell);
	return b;
}

// The screen in use is the one the pointer is on (NULL: the main one). One rule for everything that
// goes "where I am": the keyboard follows the pointer from screen to screen, and the gestures,
// Super+Left/Right/Return, the panels, new guests, the hints and Super+P's word go there.
static struct output *focus_screen(struct shell *shell) {
	return shell->pointer_screen;
}

// the screen a window lives on
static struct wlr_box toplevel_box(struct toplevel *t) {
	return output_box(t->shell, t->screen != NULL ? t->screen : t->out);
}

// A word on the main screen for a moment, over everything: what a key just changed (Super+P)
static int osd_hide(void *data) {
	struct shell *shell = data;
	if (shell->osd != NULL) canvas_destroy(shell->osd);
	shell->osd = NULL;
	return 0;
}

static void osd_show(struct shell *shell, const char *msg) {
	if (shell->frame_font == NULL || shell->greeter_mode) return;
	osd_hide(shell);
	int len = (int)strlen(msg);
	struct text_grid *g = text_grid_create(len + 4, 1);
	if (g == NULL) return;
	text_grid_move(g, 0, 2);
	text_grid_style(g, 15, 0, true);
	text_grid_puts(g, msg);
	int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
	int w = g->cols * cw, h = ch * 2;
	struct canvas *c = canvas_create(shell->above, w, h);
	if (c == NULL) {
		text_grid_destroy(g);
		return;
	}
	const uint32_t *palette = pal.ansi;
	float a = 0.92f;
	pixman_color_t bg = {
		.red = (uint16_t)(((palette[0] >> 16) & 0xff) * 257 * a), .green = (uint16_t)(((palette[0] >> 8) & 0xff) * 257 * a),
		.blue = (uint16_t)((palette[0] & 0xff) * 257 * a), .alpha = (uint16_t)(0xffff * a),
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, c->image, &bg, 1, &(pixman_rectangle16_t){0, 0, (uint16_t)w, (uint16_t)h});
	text_render(g, shell->frame_font, palette, c->image, 0, ch / 2, 0, 0, 0, g->cols - 1, 1);
	text_grid_destroy(g);
	canvas_commit(c);
	struct wlr_box b = output_box(shell, focus_screen(shell));
	canvas_set_position(c, b.x + (b.width - w) / 2, b.y + b.height * 2 / 3);
	shell->osd = c;
	if (shell->osd_timer == NULL) shell->osd_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), osd_hide, shell);
	wl_event_source_timer_update(shell->osd_timer, 1400);
}


// ---- animation speed (anim.h): normal, fast, off ----
float anim_factor = 1;
bool anim_reduced = false;
static int anim_mode = 0;   // index in anim_names
static const char *const anim_names[] = {"normal", "fast", "reduced", "off"};
static const float anim_factors[] = {1, 0.5f, 0.6f, 0};
#define ANIM_MODES 4

static void anim_set(int mode) {
	anim_mode = mode;
	anim_factor = anim_factors[mode];
	anim_reduced = mode == 2;
}

// GTK and the apps that read GNOME's settings (and the settings portal) animate less too
static void anim_tell_apps(void) {
	char cmd[160];
	snprintf(cmd, sizeof cmd, "gsettings set org.gnome.desktop.interface enable-animations %s >/dev/null 2>&1",
		anim_mode >= 2 ? "false" : "true");
	spawn(cmd);
}

static void anim_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/animations", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/animations", home);
	else path[0] = 0;
}

static int anim_index(void) {
	return anim_mode;
}

// the curve every animation follows (animations.conf: /etc/carbonian, then ~/.config/carbonian):
//   curve ease-out | ease-in-out | snappy | soft | linear | bezier X1 Y1 X2 Y2   (CSS's cubic-bezier)
static struct { bool bezier; float x1, y1, x2, y2; } anim_curve;   // not bezier: the cubic ease-out

static void anim_curve_set(const char *name, const float *p) {
	anim_curve.bezier = true;
	if (strcmp(name, "ease-out") == 0) anim_curve.bezier = false;
	else if (strcmp(name, "linear") == 0) { anim_curve.x1 = 0; anim_curve.y1 = 0; anim_curve.x2 = 1; anim_curve.y2 = 1; }
	else if (strcmp(name, "ease-in-out") == 0) { anim_curve.x1 = 0.65f; anim_curve.y1 = 0; anim_curve.x2 = 0.35f; anim_curve.y2 = 1; }
	else if (strcmp(name, "snappy") == 0) { anim_curve.x1 = 0.2f; anim_curve.y1 = 0.9f; anim_curve.x2 = 0.1f; anim_curve.y2 = 1; }
	else if (strcmp(name, "soft") == 0) { anim_curve.x1 = 0.25f; anim_curve.y1 = 0.1f; anim_curve.x2 = 0.25f; anim_curve.y2 = 1; }
	else if (strcmp(name, "bezier") == 0 && p != NULL) {
		anim_curve.x1 = fminf(fmaxf(p[0], 0), 1); anim_curve.x2 = fminf(fmaxf(p[2], 0), 1);   // time stays monotonic
		anim_curve.y1 = fminf(fmaxf(p[1], 0), 1); anim_curve.y2 = fminf(fmaxf(p[3], 0), 1);   // no overshoot past the edges
	}
}

static void anim_curve_load(void) {
	anim_curve.bezier = false;
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[512] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/animations.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/animations.conf", home);
	const char *files[] = {"/etc/carbonian/animations.conf", user};   // the user's last: it wins
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[200];
		while (fgets(line, sizeof line, f)) {
			char key[32], name[32];
			float p[4] = {0};
			if (line[0] == '#' || sscanf(line, "%31s %31s %f %f %f %f", key, name, &p[0], &p[1], &p[2], &p[3]) < 2) continue;
			if (strcmp(key, "curve") == 0) anim_curve_set(name, p);
		}
		fclose(f);
	}
}

static void anim_load(struct shell *shell) {
	anim_set(0);
	anim_curve_load();
	if (shell->greeter_mode) return;   // the login screen: always its own pace
	char path[512], word[16] = "";
	anim_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	if (fscanf(f, "%15s", word) == 1) {
		for (int i = 0; i < ANIM_MODES; i++) if (strcmp(word, anim_names[i]) == 0) anim_set(i);
	}
	fclose(f);
}

static void anim_save(void) {
	char path[512];
	anim_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", anim_names[anim_index()]);
	fclose(f);
}

// ---- key hints: hold Super alone and the Super shortcuts show, on the screen in use ----
//
// On by default; the quick settings (or carbonian-ctl hints on|off) turn it off, kept in
// ~/.config/carbonian/key-hints. Any other key before the moment passes (a shortcut being
// typed) and nothing shows; Super let go, they go.
#define HINTS_HOLD_MS 900

static const char *const hint_keys[][2] = {
	{"Space", "launcher"}, {"Enter", "new space"},
	{"← →", "previous / next space"}, {"↑", "every space"},
	{"A", "quick settings"}, {"W  ↓", "widgets"},
	{"N", "notifications"}, {"P", "screens"},
	{"F", "maximize"}, {"Q", "close"},
#if CARBONIAN_FLOATING
	{"T", "float / tile"},
#endif
	{"M", "a space of its own"},
	{"`", "app / its console"}, {"Shift ← →", "space to the other screen"},
	{"Alt ← →", "the other screen"},
	{"L", "lock"},
	{"Ctrl Alt ⌫", "rescue (hold)"},
};

static void hints_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/key-hints", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/key-hints", home);
	else path[0] = 0;
}

static void hints_load(struct shell *shell) {
	char path[512], word[16] = "";
	hints_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	shell->hints_off = false;
	if (f == NULL) return;
	if (fscanf(f, "%15s", word) == 1) shell->hints_off = strcmp(word, "off") == 0;
	fclose(f);
}

static void hints_save(struct shell *shell) {
	char path[512];
	hints_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", shell->hints_off ? "off" : "on");
	fclose(f);
}

static void hints_hide(struct shell *shell) {
	shell->hints_armed = false;
	if (shell->hints_timer != NULL) wl_event_source_timer_update(shell->hints_timer, 0);
	if (shell->hints != NULL) canvas_destroy(shell->hints);
	shell->hints = NULL;
}

static int hints_show(void *data) {
	struct shell *shell = data;
	if (!shell->hints_armed || shell->frame_font == NULL || shell->hints != NULL) return 0;
	int n = (int)(sizeof hint_keys / sizeof hint_keys[0]), rows = (n + 1) / 2;
	const int KEYW = 14, LABW = 24, GAP = 4, PAD = 3;
	int cols = PAD + 2 * (KEYW + LABW) + GAP + PAD;
	struct text_grid *g = text_grid_create(cols, rows + 7);   // the keys, then two lines for what is not a Super key
	if (g == NULL) return 0;
	text_grid_move(g, 1, PAD);
	text_grid_style(g, 5, 0, true);   // the accent
	text_grid_puts(g, "Super +");
	for (int i = 0; i < n; i++) {
		int r = 3 + i / 2, c = PAD + (i % 2) * (KEYW + LABW + GAP);
		text_grid_move(g, r, c);
		text_grid_style(g, 15, 0, true);
		text_grid_puts(g, hint_keys[i][0]);
		text_grid_move(g, r, c + KEYW);
		text_grid_style(g, 7, 0, false);
		text_grid_puts(g, hint_keys[i][1]);
	}
	// what is not a Super key: the screenshots, and the pointer's two places
	text_grid_move(g, 3 + rows + 1, PAD);
	text_grid_style(g, 15, 0, true);
	text_grid_puts(g, "Print");
	text_grid_style(g, 7, 0, false);
	text_grid_puts(g, "  screenshot of an area  \xc2\xb7  ");
	text_grid_style(g, 15, 0, true);
	text_grid_puts(g, "Shift Print");
	text_grid_style(g, 7, 0, false);
	text_grid_puts(g, "  of the screen");
	text_grid_move(g, 3 + rows + 2, PAD);
	text_grid_style(g, 7, 0, false);
	text_grid_puts(g, "lower left corner: hot spot  \xc2\xb7  click cpu / mem in the status line: monitor");
	int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
	int w = cols * cw, h = (rows + 7) * ch;
	struct canvas *c = canvas_create(shell->above, w, h);
	if (c == NULL) {
		text_grid_destroy(g);
		return 0;
	}
	const uint32_t *palette = pal.ansi;
	float a = 0.94f;
	pixman_color_t bg = {
		.red = (uint16_t)(((palette[0] >> 16) & 0xff) * 257 * a), .green = (uint16_t)(((palette[0] >> 8) & 0xff) * 257 * a),
		.blue = (uint16_t)((palette[0] & 0xff) * 257 * a), .alpha = (uint16_t)(0xffff * a),
	};
	pixman_color_t edge = {   // the palette's accent (ANSI magenta), as the panels' edges: not green
		.red = ((palette[5] >> 16) & 0xff) * 257, .green = ((palette[5] >> 8) & 0xff) * 257,
		.blue = (palette[5] & 0xff) * 257, .alpha = 0xffff,
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, c->image, &bg, 1, &(pixman_rectangle16_t){0, 0, (uint16_t)w, (uint16_t)h});
	pixman_rectangle16_t edges[4] = {{0, 0, (uint16_t)w, 2}, {0, (int16_t)(h - 2), (uint16_t)w, 2},
		{0, 0, 2, (uint16_t)h}, {(int16_t)(w - 2), 0, 2, (uint16_t)h}};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, c->image, &edge, 4, edges);
	text_render(g, shell->frame_font, palette, c->image, 0, 0, 0, 0, g->rows - 1, g->cols - 1, 1);
	text_grid_destroy(g);
	canvas_commit(c);
	struct wlr_box b = output_box(shell, focus_screen(shell));
	canvas_set_position(c, b.x + (b.width - w) / 2, b.y + (b.height - h) / 2);
	shell->hints = c;
	return 0;
}

// every key: Super alone arms the hints; anything else, or Super let go, puts them away
static void keyhints_key(struct shell *shell, const xkb_keysym_t *syms, int nsyms, bool pressed) {
	if (shell->hints_off || shell->greeter_mode || shell->greeter != NULL) return;
	bool super = false;
	for (int i = 0; i < nsyms; i++) super |= syms[i] == XKB_KEY_Super_L || syms[i] == XKB_KEY_Super_R;
	if (pressed && super && !shell->hints_armed && shell->hints == NULL) {
		shell->hints_armed = true;
		if (shell->hints_timer == NULL) {
			shell->hints_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), hints_show, shell);
		}
		wl_event_source_timer_update(shell->hints_timer, HINTS_HOLD_MS);
		return;
	}
	if (pressed && super) return;   // its repeat
	hints_hide(shell);
}

static void sheet_set(struct sheet *sheet, bool open);

// ---- toasts: a notification for a moment, in a corner of the screen in use ----
//
// carbonian-notify sends each new notification ("toast\tid\turgency\tapp\tsummary\tbody" on the
// control socket). It comes in from the right edge, at the top or the bottom right corner, and
// goes after 5 s (a critical one: 12 s); a click opens the drawer. Two styles
// (~/.config/carbonian/toasts, carbonian-ctl toasts, the quick settings): pile, several on screen at
// once, the newest by the edge pushing the others along; queue, one at a time, the next when it
// goes. Not while the drawer is open (it shows them all) nor on the login screen.
#define TOAST_MS 5000
#define TOAST_CRITICAL_MS (24L * 3600 * 1000)   // critical: until clicked (the spec: no expiry)
#define TOAST_MOVE_MS 260
#define TOAST_PILE 5          // a deck of at most this many cards (a sixth sends the oldest away)
#define TOAST_COLS 44

static void toasts_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/toasts", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/toasts", home);
	else path[0] = 0;
}

static void toasts_load(struct shell *shell) {
	char path[512], a[16] = "", b[16] = "";
	toasts_path(path, sizeof path);
	shell->toast_bottom = shell->toast_queue = false;
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	int k = fscanf(f, "%15s %15s", a, b);
	fclose(f);
	for (int i = 0; i < k; i++) {
		const char *w = i == 0 ? a : b;
		if (strcmp(w, "bottom") == 0) shell->toast_bottom = true;
		if (strcmp(w, "queue") == 0) shell->toast_queue = true;
	}
}

// Do not disturb (~/.config/carbonian/dnd, carbonian-ctl dnd, the quick settings): no toasts but
// critical ones; the notifications still go to the drawer, and the bell by the date shows it
// crossed (tmux's @carbonian-dnd)
static void dnd_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/dnd", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/dnd", home);
	else path[0] = 0;
}

static void dnd_tell(struct shell *shell) {
	char cmd[128];
	snprintf(cmd, sizeof cmd, "tmux set-option -g @carbonian-dnd %d 2>/dev/null; tmux refresh-client -S 2>/dev/null", shell->dnd ? 1 : 0);
	spawn(cmd);
}

static void dnd_load(struct shell *shell) {
	char path[512], word[8] = "";
	dnd_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	shell->dnd = false;
	if (f != NULL) {
		if (fscanf(f, "%7s", word) == 1) shell->dnd = strcmp(word, "on") == 0;
		fclose(f);
	}
}

static void dnd_save(struct shell *shell) {
	char path[512];
	dnd_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", shell->dnd ? "on" : "off");
	fclose(f);
}

static void toasts_save(struct shell *shell) {
	char path[512];
	toasts_path(path, sizeof path);
	if (!path[0]) return;
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s %s\n", shell->toast_bottom ? "bottom" : "top", shell->toast_queue ? "queue" : "pile");
	fclose(f);
}

static void toast_free(struct toast *t) {
	if (t->c) canvas_destroy(t->c);
	free(t);
}

// the card: the app (the accent), the summary (bold), the body (up to two lines, muted)
static void toast_draw(struct shell *shell, struct toast *t) {
	if (shell->frame_font == NULL) return;
	const int cols = TOAST_COLS, pad = 2;
	struct text_grid *g = text_grid_create(cols, 5);
	if (g == NULL) return;
	if (t->c != NULL) {   // drawn again (a count): a new card in its place
		canvas_destroy(t->c);
		t->c = NULL;
	}
	char line[TOAST_COLS * 4 + 1], times[16] = "";
	if (t->count > 1) snprintf(times, sizeof times, "  ×%d", t->count);
	text_grid_move(g, 0, pad);
	text_grid_style(g, t->urgency == 2 ? 1 : 5, 0, true);   // red when critical, else the palette's accent (not green)
	snprintf(line, sizeof line, "%s%.*s%s", t->urgency == 2 ? "! " : "", cols - 2 * pad - 2 - (int)strlen(times),
		t->app[0] ? t->app : "notification", times);
	text_grid_puts(g, line);
	text_grid_move(g, 1, pad);
	text_grid_style(g, 15, 0, true);
	snprintf(line, sizeof line, "%.*s", cols - 2 * pad, t->summary);
	text_grid_puts(g, line);
	// the body: words to two lines of the card's width (widths in characters, not bytes)
	int row = 2, col = 0, width = cols - 2 * pad, last = 1;
	text_grid_style(g, 7, 0, false);
	const char *w = t->body;
	while (*w && row < 4) {
		while (*w == ' ') w++;
		int bytes = 0, chars = 0;
		while (w[bytes] && w[bytes] != ' ') {
			if (((unsigned char)w[bytes] & 0xc0) != 0x80) chars++;
			bytes++;
		}
		if (bytes == 0) break;
		if (col > 0 && col + 1 + chars > width) { row++; col = 0; if (row >= 4) break; }
		if (chars > width) { chars = width; bytes = 0; for (int c = 0; w[bytes] && c <= width; bytes++) if (((unsigned char)w[bytes] & 0xc0) != 0x80 && ++c > width) break; }
		text_grid_move(g, row, pad + col + (col > 0));
		snprintf(line, sizeof line, "%.*s", bytes, w);
		text_grid_puts(g, line);
		col += chars + (col > 0);
		last = row;
		w += bytes;
		while (*w && *w != ' ') w++;   // a word cut to the width: the rest of it is skipped
	}
	int rows = last + 1;
	int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
	t->w = cols * cw;
	t->h = rows * ch + ch;   // half a line above and below
	t->c = canvas_create(shell->above, t->w, t->h);
	if (t->c == NULL) {
		text_grid_destroy(g);
		return;
	}
	const uint32_t *palette = pal.ansi;
	float a = 1.0f;   // opaque: in the deck, the text of the cards underneath must not show through
	pixman_color_t bg = {
		.red = (uint16_t)(((palette[0] >> 16) & 0xff) * 257 * a), .green = (uint16_t)(((palette[0] >> 8) & 0xff) * 257 * a),
		.blue = (uint16_t)((palette[0] & 0xff) * 257 * a), .alpha = (uint16_t)(0xffff * a),
	};
	uint32_t ec = palette[t->urgency == 2 ? 1 : 5];   // the edge: red when critical, else the accent
	pixman_color_t edge = {
		.red = ((ec >> 16) & 0xff) * 257, .green = ((ec >> 8) & 0xff) * 257, .blue = (ec & 0xff) * 257, .alpha = 0xffff,
	};
	int W = t->w, H = t->h;
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, t->c->image, &bg, 1, &(pixman_rectangle16_t){0, 0, (uint16_t)W, (uint16_t)H});
	pixman_rectangle16_t edges[4] = {{0, 0, (uint16_t)W, 2}, {0, (int16_t)(H - 2), (uint16_t)W, 2},
		{0, 0, 2, (uint16_t)H}, {(int16_t)(W - 2), 0, 2, (uint16_t)H}};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, t->c->image, &edge, 4, edges);
	text_render(g, shell->frame_font, palette, t->c->image, 0, ch / 2, 0, 0, rows - 1, cols - 1, 1);
	text_grid_destroy(g);
	canvas_commit(t->c);
}

static float ease_out(float t) {
	if (t > 1) t = 1;
	if (t < 0) t = 0;
	if (!anim_curve.bezier) return 1 - (1 - t) * (1 - t) * (1 - t);
	// a cubic Bezier from (0,0) to (1,1): find the parameter whose x is t, answer its y
	float s = t;
	for (int i = 0; i < 8; i++) {
		float u = 1 - s;
		float x = 3 * u * u * s * anim_curve.x1 + 3 * u * s * s * anim_curve.x2 + s * s * s - t;
		float dx = 3 * u * u * anim_curve.x1 + 6 * u * s * (anim_curve.x2 - anim_curve.x1) + 3 * s * s * (1 - anim_curve.x2);
		if (fabsf(x) < 1e-4f || fabsf(dx) < 1e-6f) break;
		s -= x / dx;
		s = fminf(fmaxf(s, 0), 1);
	}
	float u = 1 - s;
	return 3 * u * u * s * anim_curve.y1 + 3 * u * s * s * anim_curve.y2 + s * s * s;
}

// where each one is now; true while something moves (the timer runs at the frame rate).
// A deck of cards: the oldest at the corner and on top, each newer one a row lower (towards the middle
// of the screen) and tucked underneath, only the black end of it peeking out (no text, so reading the
// top one is not disturbed); when the top one goes, the next moves up. A card leaving keeps its place and slides away.
static bool toasts_layout(struct shell *shell, long now) {
	struct wlr_box b = output_box(shell, focus_screen(shell));
	int margin = shell->frame_font ? text_font_cell_height(shell->frame_font) : 16;
	int step = margin / 2 + 2;   // half a row and the edge: only the black end of the card underneath shows, no text
	int bar = margin * 2;   // the status line and a gap, at the bottom
	bool moving = false;
	int active = 0;
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->c != NULL && t->shown != 0 && !t->leaving) active++;
	}
	struct toast *order[32];   // newest first, for the stacking at the end
	int n_order = 0;
	int rank = active;   // the newest takes the last place
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->c == NULL || t->shown == 0) continue;
		float want;
		if (t->leaving) {
			want = t->y;   // it keeps its place while it goes
		} else {
			rank--;
			want = shell->toast_bottom ? b.y + b.height - bar - t->h - rank * step : b.y + margin + rank * step;
		}
		// a move starts when the place it should be at changes (compared with where the last move was
		// going, not with where the card is now: it would start again at every frame and never get there)
		if (t->moved == 0) {
			t->y = t->y_from = t->y_to = want;
			t->moved = now;
		} else if (fabsf(want - t->y_to) > 0.5f) {
			t->y_from = t->y;
			t->y_to = want;
			t->moved = now;
		}
		float k = ease_out(anim_t(now - t->moved, TOAST_MOVE_MS));
		float y = t->y_from + (t->y_to - t->y_from) * k;
		t->y = y;
		if (k < 1) moving = true;
		// in from the right edge; out to it, fading
		float in = ease_out(anim_t(now - t->shown, TOAST_MOVE_MS));
		float out = t->leaving ? ease_out(anim_t(now - t->leaving, TOAST_MOVE_MS)) : 0;
		if (in < 1 || (t->leaving && out < 1)) moving = true;
		int x_rest = b.x + b.width - t->w - margin, x_off = b.x + b.width;
		int x = (int)lroundf(x_off + (x_rest - x_off) * in + (x_off - x_rest) * out);
		canvas_set_position(t->c, x, (int)lroundf(y));
		canvas_set_opacity(t->c, 1 - out);
		if (n_order < 32) order[n_order++] = t;
	}
	// the stacking: the oldest on top, each newer one tucked underneath it (raised newest first)
	for (int i = 0; i < n_order; i++) wlr_scene_node_raise_to_top(&order[i]->c->node->node);
	return moving;
}

static void toast_probe(const char *what, const struct toast *t, int live);

static int toast_tick(void *data) {
	struct shell *shell = data;
	long now = now_ms();
	// those that are gone, gone; those whose time came, going
	for (struct toast **pp = &shell->toasts; *pp;) {
		struct toast *t = *pp;
		if (t->leaving && anim_t(now - t->leaving, TOAST_MOVE_MS) >= 1) {
			*pp = t->next;
			toast_free(t);
			continue;
		}
		if (t->shown && !t->leaving && now >= t->until) {
			toast_probe("expired", t, 0);
			t->leaving = now;
		}
		pp = &t->next;
	}
	// queue: the oldest waiting one comes on when nothing else shows; pile: the newest few
	int showing = 0;
	struct toast *oldest_waiting = NULL;
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->shown && !t->leaving) showing++;
		if (!t->shown) oldest_waiting = t;
	}
	int room = shell->toast_queue ? 1 : TOAST_PILE;
	if (oldest_waiting && showing < room) {
		struct toast *t = oldest_waiting;
		toast_draw(shell, t);
		t->shown = now;
		t->until = now + (t->urgency == 2 ? TOAST_CRITICAL_MS : TOAST_MS);
		toast_probe("on screen", t, showing);
	}
	bool moving = toasts_layout(shell, now);
	// the next moment anything changes
	long next = -1;
	if (moving) next = 16;
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->shown && !t->leaving) {
			long d = t->until - now;
			if (d < 1) d = 1;
			if (next < 0 || d < next) next = d;
		}
		if (!t->shown && (next < 0 || next > 50)) next = 50;
	}
	if (next > 0) wl_event_source_timer_update(shell->toast_timer, (int)next);
	return 0;
}

static void toast_text(char *out, size_t n, const char *in) {   // one line, no tabs
	size_t o = 0;
	for (; *in && o + 1 < n; in++) out[o++] = (*in == '\t' || *in == '\n' || *in == '\r') ? ' ' : *in;
	out[o] = 0;
}

static bool toasts_layout(struct shell *shell, long now);

static void toast_probe(const char *what, const struct toast *t, int live) {   // (debug: /tmp/carbonian-debug-toasts)
	if (access("/tmp/carbonian-debug-toasts", F_OK) != 0) return;
	fprintf(stderr, "toast %s id=%u urgency=%d shown=%d leaving=%d live=%d %.30s\n", what, t ? t->id : 0,
		t ? t->urgency : 0, t ? t->shown != 0 : 0, t ? t->leaving != 0 : 0, live, t ? t->summary : "");
}

static void toast_add(struct shell *shell, uint32_t id, int urgency, const char *app, const char *summary, const char *body) {
	if (shell->greeter_mode || shell->greeter != NULL || shell->drawer.open) return;
	if (shell->locked) return;   // nothing shows over the lock (the drawer keeps them)
	if (shell->dnd && urgency != 2) return;   // do not disturb: only a critical one
	// a guest full screen on the screen in use (a film, a game, a talk shared): quiet the same way,
	// for as long as it is (the notifications still reach the drawer)
	struct toplevel *fs;
	wl_list_for_each(fs, &shell->toplevels, link) {
		if (fs->fullscreen && urgency != 2 && fs->xdg_toplevel->base->surface->mapped &&
				fs->frame_tree->node.enabled && (fs->out == NULL || fs->out == focus_screen(shell))) return;
	}
	// the same notification again (an update): the old card goes
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (id != 0 && t->id == id && !t->leaving) {
			toast_probe("replaced by the same id", t, 0);
			t->leaving = t->shown ? now_ms() : 1;
		}
	}
	// the very same text while its card is up (a chat's repeated message, a script in a loop):
	// one card that counts, and stays its time again
	char a[64], su[200], bo[400];
	toast_text(a, sizeof a, app);
	toast_text(su, sizeof su, summary);
	toast_text(bo, sizeof bo, body);
	for (struct toast *u = shell->toasts; u; u = u->next) {
		if (!u->shown || u->leaving || u->urgency != urgency || strcmp(u->app, a) || strcmp(u->summary, su) || strcmp(u->body, bo)) continue;
		u->count = u->count ? u->count + 1 : 2;
		u->until = now_ms() + (urgency == 2 ? TOAST_CRITICAL_MS : TOAST_MS);
		toast_draw(shell, u);
		toasts_layout(shell, now_ms());   // the new card where the old one was, before a frame shows it
		if (shell->toast_timer) wl_event_source_timer_update(shell->toast_timer, 1);
		return;
	}
	struct toast *t = calloc(1, sizeof *t);
	if (t == NULL) return;
	t->id = id;
	t->urgency = urgency;
	toast_text(t->app, sizeof t->app, app);
	toast_text(t->summary, sizeof t->summary, summary);
	toast_text(t->body, sizeof t->body, body);
	t->next = shell->toasts;
	shell->toasts = t;
	// pile: the deck holds TOAST_PILE cards; with it full (counting the new one), the oldest go now
	if (!shell->toast_queue) {
		for (;;) {
			int live = 0;
			struct toast *oldest = NULL;
			for (struct toast *u = shell->toasts; u; u = u->next) {
				if (u->shown && !u->leaving) { live++; oldest = u; }   // the list is newest first: the last is the oldest
			}
			if (live < TOAST_PILE || oldest == NULL) break;
			toast_probe("evicted: the deck is full", oldest, live);
			oldest->leaving = now_ms();
		}
	}
	if (shell->toast_timer == NULL) {
		shell->toast_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), toast_tick, shell);
	}
	wl_event_source_timer_update(shell->toast_timer, 1);
}

// a click on a toast: the drawer, where the notification is; the toasts go
static bool toast_click(struct shell *shell, double x, double y) {
	for (struct toast *t = shell->toasts; t; t = t->next) {
		if (t->c == NULL || !t->shown || t->leaving) continue;
		int tx = t->c->node->node.x, ty = t->c->node->node.y;
		if (x >= tx && x < tx + t->w && y >= ty && y < ty + t->h) {
			for (struct toast *u = shell->toasts; u; u = u->next) if (!u->leaving) u->leaving = u->shown ? now_ms() : 1;
			sheet_set(&shell->drawer, true);
			wl_event_source_timer_update(shell->toast_timer, 1);
			return true;
		}
	}
	return false;
}

// a tmux command for the session a screen beside the main one shows ("<session>-<screen>")
static void screen_tmux(struct shell *shell, struct output *o, const char *what) {
	if (o == NULL || !shell->tmux_session[0]) return;
	char cmd[256];
	snprintf(cmd, sizeof cmd, "exec tmux %s -t '=%s-%s:'", what, shell->tmux_session, o->wlr_output->name);
	spawn(cmd);
}

// The pointer went to another screen: the keyboard goes with it, to the window on top there (a guest
// on that screen, else its terminal). Not while a panel is open (it has the keyboard until it
// closes) nor in the overview or on the login screen.
static void pointer_crossed(struct shell *shell) {
	if (shell->greeter_mode || shell->greeter != NULL || overview_up(shell)) return;
	if (shell->drawer.open || shell->widgets.open || shell->quick.open || shell->launcher.open || shell->hotspot.open || shell->monitor.open) return;
	struct output *o = shell->pointer_screen;
	struct toplevel *top, *pick = NULL;
	wl_list_for_each(top, &shell->toplevels, link) {   // the list is in focus order: the first is on top
		if (top->sheet || top->console) continue;
		if (o == NULL ? (!top->screen_term && top->out == NULL) : (top->screen == o || top->out == o)) {
			pick = top;
			break;
		}
	}
	if (pick != NULL) focus_toplevel(pick);
}

// the screens in extend, left to right as they are laid out (the main one first: x = 0)
static int screens_in_order(struct shell *shell, struct output **list, int max) {
	int n = 0;
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		if (!o->wlr_output->enabled || n == max) continue;
		if (o != shell->primary && o->term == NULL) continue;   // no spaces of its own (yet)
		list[n++] = o;
	}
	for (int i = 1; i < n; i++) {   // by x
		for (int j = i; j > 0; j--) {
			struct wlr_box a = output_box(shell, list[j - 1]), b = output_box(shell, list[j]);
			if (a.x <= b.x) break;
			struct output *t = list[j]; list[j] = list[j - 1]; list[j - 1] = t;
		}
	}
	return n;
}

static void screen_session(struct shell *shell, struct output *o, char *name, size_t n) {
	if (o == NULL || o == shell->primary) snprintf(name, n, "%s", shell->tmux_session);
	else snprintf(name, n, "%s-%s", shell->tmux_session, o->wlr_output->name);
}

// the space on the pointer's screen goes to the screen beside it (dir -1: left, +1: right) and is
// in front there; the screen it left keeps a space (a new one if it was its only one)
static void space_to_screen(struct shell *shell, int dir) {
	if (shell->display_mode != DISPLAY_EXTEND || !shell->tmux_session[0]) return;
	struct output *list[16];
	int n = screens_in_order(shell, list, 16), at = -1;
	struct output *here = shell->pointer_screen != NULL ? shell->pointer_screen : shell->primary;
	for (int i = 0; i < n; i++) if (list[i] == here) at = i;
	if (at < 0 || at + dir < 0 || at + dir >= n) return;
	char src[128], dst[128], cmd[600];
	screen_session(shell, list[at], src, sizeof src);
	screen_session(shell, list[at + dir], dst, sizeof dst);
	snprintf(cmd, sizeof cmd,
		"src='%s'; dst='%s'; "
		"[ \"$(tmux list-windows -t \"=$src\" | wc -l)\" -gt 1 ] || tmux new-window -d -t \"=$src:\"; "
		"tmux move-window -s \"=$src:\" -t \"=$dst:\"",
		src, dst);
	spawn(cmd);
}

static void process_cursor_motion(struct shell *shell, uint32_t time);

// Super+Alt+Left/Right: the screen beside becomes the one in use, for the keyboard alone: the
// pointer jumps to its middle (the rule stays "the screen in use is the pointer's")
static void screen_focus_step(struct shell *shell, int dir) {
	if (shell->display_mode != DISPLAY_EXTEND) return;
	struct output *list[16];
	int n = screens_in_order(shell, list, 16), at = -1;
	struct output *here = shell->pointer_screen != NULL ? shell->pointer_screen : shell->primary;
	for (int i = 0; i < n; i++) if (list[i] == here) at = i;
	if (at < 0 || at + dir < 0 || at + dir >= n) return;
	struct wlr_box b = output_box(shell, list[at + dir]);
	wlr_cursor_warp(shell->cursor, NULL, b.x + b.width / 2.0, b.y + b.height / 2.0);
	process_cursor_motion(shell, (uint32_t)now_ms());
}

// ---- a change of space on a screen beside the main one, slid like the main screen's ----

static void screen_slide_clip(struct wlr_scene_buffer *pic, struct wlr_box b, int x, int w, int h) {
	// the picture's left edge at x; only what is inside the screen [b.x, b.x + b.width) shows
	int x0 = x < b.x ? b.x : x, x1 = x + w > b.x + b.width ? b.x + b.width : x + w;
	if (x1 <= x0) {
		wlr_scene_node_set_enabled(&pic->node, false);
		return;
	}
	wlr_scene_node_set_enabled(&pic->node, true);
	wlr_scene_buffer_set_source_box(pic, &(struct wlr_fbox){x0 - x, 0, x1 - x0, h});
	wlr_scene_buffer_set_dest_size(pic, x1 - x0, h);
	wlr_scene_node_set_position(&pic->node, x0, b.y);
}

static void screen_slide_end(struct output *o) {
	if (o->slide_old) wlr_scene_node_destroy(&o->slide_old->node);
	if (o->slide_new) wlr_scene_node_destroy(&o->slide_new->node);
	o->slide_old = o->slide_new = NULL;
	o->slide_start = 0;
	o->slide_waiting = false;
	if (o->slide_timer) wl_event_source_timer_update(o->slide_timer, 0);
	if (o->term) wlr_scene_node_set_enabled(&o->term->frame_tree->node, true);
}

static int screen_slide_tick(void *data) {
	struct output *o = data;
	struct shell *shell = o->shell;
	if (o->term == NULL) {
		screen_slide_end(o);
		return 0;
	}
	if (o->slide_waiting) {   // the new frame never came (nothing changed): end here
		screen_slide_end(o);
		return 0;
	}
	struct wlr_box b = output_box(shell, o);
	float t = anim_t(now_ms() - o->slide_start, SLIDE_MS);
	if (t > 1) t = 1;
	float e = 1 - powf(1 - t, 3);   // ease out
	int W = b.width, H = b.height;
	if (anim_reduced) {   // in place: the new space fades in over the old one
		if (o->slide_old) screen_slide_clip(o->slide_old, b, b.x, W, H);
		if (o->slide_new) {
			screen_slide_clip(o->slide_new, b, b.x, W, H);
			wlr_scene_buffer_set_opacity(o->slide_new, e);
		}
	} else {
		if (o->slide_old) screen_slide_clip(o->slide_old, b, b.x - (int)lroundf(o->slide_dir * W * e), W, H);
		if (o->slide_new) screen_slide_clip(o->slide_new, b, b.x + (int)lroundf(o->slide_dir * W * (1 - e)), W, H);
	}
	if (t >= 1) {
		screen_slide_end(o);
		return 0;
	}
	wl_event_source_timer_update(o->slide_timer, 16);
	return 0;
}

// the terminal of a screen beside the main one drew its new space: the slide starts
static void screen_slide_frame(struct output *o) {
	if (!o->slide_waiting || o->term == NULL) return;
	o->slide_waiting = false;
	o->slide_new = picture_of(o->term, o->shell->slides);
	o->slide_start = now_ms();
	screen_slide_tick(o);
}

// switch that screen's space (a tmux command on its session), sliding: the picture of now goes out
// one way, the picture of the new space comes in from the other, both cut to the screen
static void screen_slide(struct shell *shell, struct output *o, const char *what, int dir) {
	if (o == NULL || o->term == NULL) return;
	if (o->slide_old || o->slide_waiting) screen_slide_end(o);
	if (o->slide_timer == NULL) {
		o->slide_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), screen_slide_tick, o);
	}
	o->slide_dir = dir;
	o->slide_old = picture_of(o->term, shell->slides);
	if (o->slide_old != NULL) {
		struct wlr_box b = output_box(shell, o);
		screen_slide_clip(o->slide_old, b, b.x, b.width, b.height);
		wlr_scene_node_set_enabled(&o->term->frame_tree->node, false);
		o->slide_waiting = true;
		wl_event_source_timer_update(o->slide_timer, 400);   // no new frame by then: just end
	}
	screen_tmux(shell, o, what);
}

static void focus_toplevel(struct toplevel *toplevel) {
	if (toplevel == NULL || toplevel->shell->locked) {
		return;
	}
	struct shell *shell = toplevel->shell;
	struct wlr_seat *seat = shell->seat;
	struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
	struct wlr_surface *prev = seat->keyboard_state.focused_surface;
	if (prev == surface) {
		return;
	}
	// Not mapped (a panel's terminal that is still starting, or has left): it is not in the list of windows
	// and has nothing to give the keyboard to. A panel opened this way slides in once it maps.
	if (!surface->mapped) {
		return;
	}
	if (prev) {
		struct wlr_xdg_toplevel *prev_toplevel = wlr_xdg_toplevel_try_from_wlr_surface(prev);
		if (prev_toplevel != NULL) {
			// the one that had the keyboard may have unmapped meanwhile: wlroots then resets its xdg surface, and a
			// configure on an uninitialized one is an assertion (the compositor aborts)
			if (prev_toplevel->base->initialized) wlr_xdg_toplevel_set_activated(prev_toplevel, false);
			struct wlr_scene_tree *prev_tree = prev_toplevel->base->data;
			struct toplevel *prev_top = prev_tree ? prev_tree->node.data : NULL;
			if (prev_top != NULL && prev_top->frame != NULL) {
				frame_set_focused(prev_top->frame, false);
			}
			if (prev_top != NULL && prev_top->ftl != NULL) wlr_foreign_toplevel_handle_v1_set_activated(prev_top->ftl, false);
		}
	}
	if (toplevel->frame != NULL) {
		frame_set_focused(toplevel->frame, true);
	}
	if (toplevel->floating) {   // guests come to the front; the terminal stays under them
		wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
	}
	wl_list_remove(&toplevel->link);
	wl_list_insert(&shell->toplevels, &toplevel->link);
	wlr_xdg_toplevel_set_activated(toplevel->xdg_toplevel, true);
	if (toplevel->ftl != NULL) wlr_foreign_toplevel_handle_v1_set_activated(toplevel->ftl, true);
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(seat);
	if (keyboard != NULL) {
		wlr_seat_keyboard_notify_enter(seat, surface,
			keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	}
}

// ---- the dock: a guest lives in the tmux pane it was started from ----

static long now_ms(void);
static pid_t spawn(const char *cmd);
static int title_height(struct toplevel *toplevel);

static struct toplevel *terminal_toplevel(struct shell *shell) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->floating && !top->sheet && !top->screen_term) return top;
	}
	return NULL;
}

// the guest's whole frame, in pixels, over its pane (the cell size comes from the client)
static void dock_rect(struct shell *shell, const struct dock_pane *pane, struct wlr_box *rect) {
	const struct dock_state *st = dock_get(shell->dock);
	struct wlr_box screen = screen_box(shell);
	int ox, oy;
	dock_grid_origin(shell->dock, screen.width, terminal_height(shell), &ox, &oy);
	int row0 = st->status_top ? st->rows - st->win_rows : 0;
	rect->x = screen.x + ox + pane->left * st->cell_w;
	rect->y = screen.y + shell->term_y + oy + (row0 + pane->top) * st->cell_h;
	rect->width = pane->width * st->cell_w;
	rect->height = pane->height * st->cell_h;
	int pad = layout_value("guest-padding");   // a guest sits a little inside its pane
	if (rect->width > 2 * pad + 160 && rect->height > 2 * pad + 100) {
		rect->x += pad;
		rect->y += pad;
		rect->width -= 2 * pad;
		rect->height -= 2 * pad;
	}
}

// Alt+key and the prefix are tmux's: the terminal gets the keyboard for them
static bool tmux_key(struct shell *shell, const xkb_keysym_t *syms, int nsyms, uint32_t mods, bool keep_prefix) {
	if (mods & WLR_MODIFIER_LOGO) return false;
	if ((mods & WLR_MODIFIER_ALT) && !(mods & WLR_MODIFIER_CTRL)) return true;
	char prefix = keep_prefix ? 0 : dock_get(shell->dock)->prefix_key;   // `rule APP keys`: the app keeps Ctrl+B
	if (prefix && (mods & WLR_MODIFIER_CTRL) && !(mods & WLR_MODIFIER_ALT)) {
		for (int i = 0; i < nsyms; i++) {
			if (xkb_keysym_to_lower(syms[i]) == (xkb_keysym_t)prefix) return true;
		}
	}
	return false;
}

// the keyboard follows tmux: the guest in the active pane gets it, any other pane means foot
static void dock_sync_focus(struct shell *shell, const struct dock_state *st) {
	struct toplevel *cur = wl_list_empty(&shell->toplevels) ? NULL :
		wl_container_of(shell->toplevels.next, cur, link);
	if (cur != NULL && ((cur->floating && !cur->docked) || cur->sheet)) return;   // a guest of its own, the drawer: leave it
	struct toplevel *want = NULL;
	if (st->valid && st->key_table_root && now_ms() >= shell->dock_hold_until) {
		struct toplevel *top;
		wl_list_for_each(top, &shell->toplevels, link) {
			const struct dock_pane *pane = top->docked ? dock_pane_by_id(shell->dock, top->pane) : NULL;
			if (pane != NULL && pane->window_active && pane->active && top->frame_tree->node.enabled) {
				want = top;
				break;
			}
		}
	}
	if (want == NULL) want = terminal_toplevel(shell);
	if (want != NULL && want != cur) focus_toplevel(want);
}

// ---- keyboard ----

static void keyboard_handle_modifiers(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, modifiers);
	if (!keyboard->shell->locked && ime_modifiers(keyboard->shell->ime, keyboard->wlr_keyboard)) return;
	wlr_seat_set_keyboard(keyboard->shell->seat, keyboard->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(keyboard->shell->seat, &keyboard->wlr_keyboard->modifiers);
}

static void toggle_maximize(struct toplevel *toplevel);
static void set_fullscreen(struct toplevel *toplevel, bool on);
static void dock_toggle_float(struct toplevel *toplevel);
static void dock_toggle_space(struct toplevel *toplevel);
static void set_console(struct toplevel *toplevel, bool console);
static void sheet_set(struct sheet *sheet, bool open);
static const char *screens_set(struct shell *shell, const char *what, const char *arg2, char *out, size_t n);
static struct sheet *sheet_of_pid(struct shell *shell, pid_t pid);
static void sheet_configure(struct sheet *sheet, struct toplevel *toplevel);
static void sheet_resize(struct sheet *sheet);
static void sheet_mapped(struct toplevel *toplevel);
static void sheet_gone(struct toplevel *toplevel);
static bool overview_up(struct shell *shell);
static bool rules_keep_prefix(struct toplevel *toplevel);
static void overview_open(struct shell *shell);
static void overview_close(struct shell *shell);
static void overview_go(struct shell *shell, int choice);
static void overview_hidden(void *data);
static pixman_image_t *texture_image(struct wlr_texture *tex);
struct thumb_part {   // see gpu_thumb
	struct wlr_texture *tex;
	int x, y;
};
static pixman_image_t *gpu_thumb(struct shell *shell, int full_w, int full_h,
	const struct thumb_part *parts, int n, int w, int h);
static pixman_image_t *scaled_image(pixman_image_t *src, int w);
static struct wlr_buffer *space_picture(struct shell *shell);

static struct toplevel *focused_guest(struct shell *shell) {
	if (wl_list_empty(&shell->toplevels)) return NULL;
	struct toplevel *top = wl_container_of(shell->toplevels.next, top, link);
	return top->floating && !top->console ? top : NULL;
}

// the docked guest behind the active pane's console, if one is there
static struct toplevel *guest_behind_console(struct shell *shell) {
	if (shell->dock == NULL) return NULL;
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->console) continue;
		const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
		if (pane != NULL && pane->active && pane->window_active) return top;
	}
	return NULL;
}

// Compositor bindings: xkb turns Ctrl+Alt+Fn into XF86Switch_VT_n (virtual terminals);
// Super+Q closes the focused guest window, Super+F maximizes or restores it.
static bool handle_keybinding(struct shell *shell, xkb_keysym_t sym, uint32_t mods) {
	if (sym == XKB_KEY_Print && !shell->greeter_mode && shell->greeter == NULL) {
		if (mods & WLR_MODIFIER_SHIFT) {   // the whole screen in use, at once
			struct output *o = focus_screen(shell) ? focus_screen(shell) : shell->primary;
			if (o != NULL) {
				shell->shot_selecting = true;
				shell->shot_tree = wlr_scene_tree_create(&shell->scene->tree);
				shot_screen_at(shell, o);
			}
		} else {
			shot_begin(shell);
		}
		return true;
	}
	// Ctrl+Alt is Super too: a remote desktop (RDP, VNC) keeps Super for the machine it runs on
	bool ctrl_alt = (mods & WLR_MODIFIER_CTRL) && (mods & WLR_MODIFIER_ALT);
	if ((mods & WLR_MODIFIER_LOGO) || ctrl_alt) {
		struct toplevel *guest = focused_guest(shell);
		if ((sym == XKB_KEY_l || sym == XKB_KEY_L) && !shell->greeter_mode && shell->greeter == NULL) {   // the lock
			spawn("exec carbonian-lock");
			return true;
		}
		if (sym == XKB_KEY_q || sym == XKB_KEY_Q) {
			if (guest) wlr_xdg_toplevel_send_close(guest->xdg_toplevel);
			return true;
		}
		if (sym == XKB_KEY_f || sym == XKB_KEY_F) {
			if (guest) toggle_maximize(guest);
			return true;
		}
		if (CARBONIAN_FLOATING && (sym == XKB_KEY_t || sym == XKB_KEY_T)) {   // docked guest: tmux float <-> tile
			if (guest && guest->docked) dock_toggle_float(guest);
			return true;
		}
		if (sym == XKB_KEY_m || sym == XKB_KEY_M) {   // docked guest: a space of its own <-> its pane
			if (guest && guest->docked) dock_toggle_space(guest);
			return true;
		}
		if (sym == XKB_KEY_n || sym == XKB_KEY_N) {   // the drawer: notifications, calendar
			sheet_set(&shell->drawer, !shell->drawer.open);
			return true;
		}
		if (sym == XKB_KEY_w || sym == XKB_KEY_W || sym == XKB_KEY_Down) {   // the widgets
			sheet_set(&shell->widgets, !shell->widgets.open);
			return true;
		}
		if (sym == XKB_KEY_space) {   // the launcher
			sheet_set(&shell->launcher, !shell->launcher.open);
			return true;
		}
		if (sym == XKB_KEY_p || sym == XKB_KEY_P) {   // the screens: the next mode
			// one step per press: a screen on the dedicated GPU takes a second or two to come on,
			// and the presses made meanwhile would run through the modes unseen
			static long last;
			if (now_ms() - last < 1500) return true;
			last = now_ms();
			char out[512];
			screens_set(shell, "next", NULL, out, sizeof out);
			static const char *const said[] = {"screens: extended", "screens: mirrored", "screens: laptop only",
				"screens: external only"};
			osd_show(shell, said[shell->display_mode]);
			return true;
		}
		if (sym == XKB_KEY_a || sym == XKB_KEY_A) {   // quick settings
			sheet_set(&shell->quick, !shell->quick.open);
			return true;
		}
		if (sym == XKB_KEY_Up) {   // every space at once
			if (overview_up(shell)) overview_close(shell);
			else overview_open(shell);
			return true;
		}
		if (sym == XKB_KEY_grave || sym == XKB_KEY_dead_grave) {   // the app <-> its pane's console
			if (guest && guest->docked) {
				set_console(guest, true);
			} else {
				struct toplevel *back = guest_behind_console(shell);
				if (back) set_console(back, false);
			}
			return true;
		}
		// Super+Alt+Left/Right: the screen beside is the one in use (the pointer goes there)
		if ((mods & WLR_MODIFIER_ALT) && (sym == XKB_KEY_Left || sym == XKB_KEY_Right)) {
			screen_focus_step(shell, sym == XKB_KEY_Left ? -1 : 1);
			return true;
		}
		// Super+Shift+Left/Right: the space on screen to the screen beside it
		if ((mods & WLR_MODIFIER_SHIFT) && (sym == XKB_KEY_Left || sym == XKB_KEY_Right)) {
			space_to_screen(shell, sym == XKB_KEY_Left ? -1 : 1);
			return true;
		}
		// spaces are the tmux windows: the previous, the next, a new one; on a screen beside the main
		// one, its own session's
		struct output *fs = focus_screen(shell);
		if (fs != NULL && fs->term != NULL && (sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Return)) {
			screen_slide(shell, fs, sym == XKB_KEY_Left ? "previous-window" : sym == XKB_KEY_Right ? "next-window" : "new-window",
				sym == XKB_KEY_Left ? -1 : 1);
			return true;
		}
		if (shell->dock != NULL && (sym == XKB_KEY_Left || sym == XKB_KEY_Right || sym == XKB_KEY_Return)) {
			dock_command(shell->dock, sym == XKB_KEY_Left ? "previous-window" :
				sym == XKB_KEY_Right ? "next-window" : "new-window", NULL);
			return true;
		}
	}
	if (sym >= XKB_KEY_XF86Switch_VT_1 && sym <= XKB_KEY_XF86Switch_VT_12) {
		if (shell->session != NULL) {
			wlr_session_change_vt(shell->session, sym - XKB_KEY_XF86Switch_VT_1 + 1);
		}
		return true;
	}
	return false;
}

static void keyboard_handle_key(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct shell *shell = keyboard->shell;
	struct wlr_keyboard_key_event *event = data;

	idle_activity(shell);
	uint32_t keycode = event->keycode + 8;  // libinput -> xkb
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(keyboard->wlr_keyboard->xkb_state, keycode, &syms);
	if (shell->shot_selecting) {   // picking an area: Escape, Enter; nothing else goes anywhere
		if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
			for (int i = 0; i < nsyms; i++) {
				if (syms[i] == XKB_KEY_Escape) shot_end(shell, NULL);
				else if (syms[i] == XKB_KEY_Return || syms[i] == XKB_KEY_KP_Enter) {
					struct output *o = focus_screen(shell) ? focus_screen(shell) : shell->primary;
					if (o != NULL) shot_screen_at(shell, o);
				}
			}
		}
		return;
	}
	if (shell->locked) {
		bool vt = false;
		for (int i = 0; i < nsyms; i++) {
			if (syms[i] >= XKB_KEY_XF86Switch_VT_1 && syms[i] <= XKB_KEY_XF86Switch_VT_12) vt = true;
		}
		if (vt && event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
			for (int i = 0; i < nsyms; i++) handle_keybinding(shell, syms[i], wlr_keyboard_get_modifiers(keyboard->wlr_keyboard));
			return;
		}
		wlr_seat_set_keyboard(shell->seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(shell->seat, event->time_msec, event->keycode, event->state);
		return;
	}
	keyhints_key(shell, syms, nsyms, event->state == WL_KEYBOARD_KEY_STATE_PRESSED);

	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED && shell->dock != NULL && shell->greeter == NULL) {
		struct toplevel *guest = focused_guest(shell);
		if (guest != NULL && guest->docked &&
				tmux_key(shell, syms, nsyms, wlr_keyboard_get_modifiers(keyboard->wlr_keyboard), rules_keep_prefix(guest))) {
			shell->dock_hold_until = now_ms() + 700;
			dock_hint(shell->dock, 120);   // the prefix arms a key table: ask again soon
			focus_toplevel(terminal_toplevel(shell));
		}
	}
	if (overview_up(shell)) {   // the overview's keys: arrows, Enter, Escape; nothing for the clients
		if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
			for (int i = 0; i < nsyms; i++) {
				bool searching = overview_searching(shell->overview);
				switch (syms[i]) {
				case XKB_KEY_Left: case XKB_KEY_Right: {
					if (searching) break;
					int dx = syms[i] == XKB_KEY_Left ? -1 : 1;
					if (wlr_keyboard_get_modifiers(keyboard->wlr_keyboard) & WLR_MODIFIER_SHIFT) {
						overview_reorder(shell, dx);   // reorder: Shift+arrow
					} else {
						overview_move(shell->overview, dx, 0);
					}
					break;
				}
				case XKB_KEY_Up:
					if (searching) overview_pick(shell->overview, -1);
					else overview_move(shell->overview, 0, -1);
					break;
				case XKB_KEY_Down:
					if (searching) overview_pick(shell->overview, 1);
					else overview_move(shell->overview, 0, 1);
					break;
				case XKB_KEY_Return: case XKB_KEY_KP_Enter:
					overview_go(shell, overview_choice(shell->overview));
					break;
				case XKB_KEY_BackSpace: overview_erase(shell->overview); break;
				case XKB_KEY_Escape:   // the search first, then the overview
					if (searching) overview_clear(shell->overview);
					else overview_close(shell);
					break;
				default: {
					// anything printable is typed into the search
					char utf8[8];
					int len = xkb_state_key_get_utf8(keyboard->wlr_keyboard->xkb_state, keycode, utf8, sizeof utf8);
					if (len > 0 && (unsigned char)utf8[0] >= 0x20 && utf8[0] != 0x7f) {
						overview_type(shell->overview, utf8);
					} else if (syms[i] == XKB_KEY_space && !searching) {
						overview_go(shell, overview_choice(shell->overview));
					}
					break;
				}
				}
			}
		}
		return;
	}
	bool handled = false;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *held = kbd_inhibitor_active(shell);
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		uint32_t mods = wlr_keyboard_get_modifiers(keyboard->wlr_keyboard);
		for (int i = 0; i < nsyms; i++) {
			if (held != NULL) {
				if (syms[i] == XKB_KEY_Escape && (mods & WLR_MODIFIER_LOGO)) {   // the shortcuts back
					shell->kbd_inhibit_revoked = held->surface;
					wlr_keyboard_shortcuts_inhibitor_v1_deactivate(held);
					handled = true;
				} else if (syms[i] >= XKB_KEY_XF86Switch_VT_1 && syms[i] <= XKB_KEY_XF86Switch_VT_12) {
					handled |= handle_keybinding(shell, syms[i], mods);
				}
				continue;
			}
			handled |= handle_keybinding(shell, syms[i], mods);
		}
	}
	if (!handled && shell->greeter != NULL) {
		// the login screen is the compositor's own: keys go to it, never to a client
		if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
			greeter_key(shell->greeter, xkb_state_key_get_utf32(keyboard->wlr_keyboard->xkb_state, keycode));
		}
		handled = true;
	}
	if (!handled && ime_key(shell->ime, keyboard->wlr_keyboard, event->time_msec, event->keycode, event->state)) {
		handled = true;   // the input method has the keyboard (composing)
	}
	if (!handled) {
		wlr_seat_set_keyboard(shell->seat, keyboard->wlr_keyboard);
		wlr_seat_keyboard_notify_key(shell->seat, event->time_msec, event->keycode, event->state);
	}
}

static void keyboard_handle_destroy(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

static bool input_setting(const char *name);

static void new_keyboard(struct shell *shell, struct wlr_input_device *device, bool virtual) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
	struct keyboard *keyboard = calloc(1, sizeof(*keyboard));
	keyboard->shell = shell;
	keyboard->wlr_keyboard = wlr_keyboard;

	if (!virtual) {
		// layout from XKB_DEFAULT_LAYOUT & co. (set by the session from /etc/default/keyboard)
		struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
		struct xkb_keymap *keymap =
			xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
		wlr_keyboard_set_keymap(wlr_keyboard, keymap);
		xkb_keymap_unref(keymap);
		xkb_context_unref(context);
		wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 600);
		// Num Lock on from the start (the keypad types digits, the LED lit): "numlock off" in
		// input.conf for a laptop whose letters double as a keypad
		xkb_mod_index_t num = xkb_keymap_mod_get_index(wlr_keyboard->keymap, XKB_MOD_NAME_NUM);
		if (num != XKB_MOD_INVALID && input_setting("numlock")) {
			wlr_keyboard_notify_modifiers(wlr_keyboard, 0, 0, 1u << num, 0);
		}
	}

	keyboard->modifiers.notify = keyboard_handle_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = keyboard_handle_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = keyboard_handle_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);

	wlr_seat_set_keyboard(shell->seat, keyboard->wlr_keyboard);
	wl_list_insert(&shell->keyboards, &keyboard->link);
}

// A touchpad as people expect one: a tap clicks (two fingers: the right button), content
// follows the fingers (natural scrolling), and it rests while you type. /etc/carbonian/input.conf
// (and ~/.config/carbonian/input.conf after it) can say otherwise: "tap off", "natural-scroll off",
// "disable-while-typing off", "drag-lock off"; and for the keyboard "numlock off".
static bool input_setting(const char *name) {
	bool on = true;
	char user[512] = "";
	const char *home = getenv("HOME");
	if (home) snprintf(user, sizeof user, "%s/.config/carbonian/input.conf", home);
	const char *files[] = {"/etc/carbonian/input.conf", user};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[256], key[64], value[64];
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#' || sscanf(line, "%63s %63s", key, value) != 2) continue;
			if (strcmp(key, name) == 0) on = strcmp(value, "off") != 0 && strcmp(value, "no") != 0;
		}
		fclose(f);
	}
	return on;
}

static void configure_pointer(struct wlr_input_device *device) {
	if (!wlr_input_device_is_libinput(device)) return;
	struct libinput_device *li = wlr_libinput_get_device_handle(device);
	if (libinput_device_config_tap_get_finger_count(li) > 0) {   // a touchpad
		bool tap = input_setting("tap");
		libinput_device_config_tap_set_enabled(li, tap ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
		libinput_device_config_tap_set_drag_enabled(li, tap ? LIBINPUT_CONFIG_DRAG_ENABLED : LIBINPUT_CONFIG_DRAG_DISABLED);
		// a drag (selecting text) goes on when the finger lifts for a moment to reach further:
		// it ends a little after the finger stays off, not the instant it lifts
		libinput_device_config_tap_set_drag_lock_enabled(li, tap && input_setting("drag-lock") ?
			LIBINPUT_CONFIG_DRAG_LOCK_ENABLED_TIMEOUT : LIBINPUT_CONFIG_DRAG_LOCK_DISABLED);
		if (libinput_device_config_dwt_is_available(li)) {
			libinput_device_config_dwt_set_enabled(li, input_setting("disable-while-typing") ?
				LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
		}
		if (libinput_device_config_scroll_has_natural_scroll(li)) {
			libinput_device_config_scroll_set_natural_scroll_enabled(li, input_setting("natural-scroll"));
		}
	}
}

static void screens_apply(struct shell *shell);

struct lid {
	struct shell *shell;
	struct wl_listener toggle, destroy;
};

static void lid_toggle(struct wl_listener *listener, void *data) {
	struct lid *lid = wl_container_of(listener, lid, toggle);
	struct wlr_switch_toggle_event *ev = data;
	if (ev->switch_type != WLR_SWITCH_TYPE_LID) return;
	bool closed = ev->switch_state == WLR_SWITCH_STATE_ON;
	if (closed == lid->shell->lid_closed) return;
	lid->shell->lid_closed = closed;
	wlr_log(WLR_INFO, "lid %s", closed ? "closed" : "open");
	screens_apply(lid->shell);
}

static void lid_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct lid *lid = wl_container_of(listener, lid, destroy);
	wl_list_remove(&lid->toggle.link);
	wl_list_remove(&lid->destroy.link);
	free(lid);
}

static void new_switch(struct shell *shell, struct wlr_input_device *device) {
	struct lid *lid = calloc(1, sizeof *lid);
	if (lid == NULL) return;
	lid->shell = shell;
	struct wlr_switch *sw = wlr_switch_from_input_device(device);
	lid->toggle.notify = lid_toggle;
	wl_signal_add(&sw->events.toggle, &lid->toggle);
	lid->destroy.notify = lid_destroy;
	wl_signal_add(&device->events.destroy, &lid->destroy);
}

// at start: libinput tells of a lid only when it moves, so read the state ACPI keeps
static bool lid_closed_now(void) {
	DIR *d = opendir("/proc/acpi/button/lid");
	if (d == NULL) return false;
	bool closed = false;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.') continue;
		char path[300], line[64] = "";
		snprintf(path, sizeof path, "/proc/acpi/button/lid/%s/state", e->d_name);
		FILE *f = fopen(path, "r");
		if (f == NULL) continue;
		if (fgets(line, sizeof line, f) && strstr(line, "closed")) closed = true;
		fclose(f);
	}
	closedir(d);
	return closed;
}

// ---- pens (tablet-v2): to an app that speaks tablet, the pen as it is (pressure, tilt, its
// buttons); to any other, a mouse (the tip is the left button) ----

static struct wlr_tablet_v2_tablet_tool *tool_v2(struct shell *shell, struct wlr_tablet_tool *tool) {
	if (tool->data == NULL) tool->data = wlr_tablet_tool_create(shell->tablets, shell->seat, tool);
	return tool->data;
}

// the surface under the pointer, and where on it
static struct wlr_surface *surface_under(struct shell *shell, double *sx, double *sy) {
	struct wlr_scene_node *node = wlr_scene_node_at(&shell->scene->tree.node, ptr_x(shell), ptr_y(shell), sx, sy);
	if (node == NULL || node->type != WLR_SCENE_NODE_BUFFER) return NULL;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
	if (ss == NULL) return NULL;
	if (shell->locked && (shell->lock_tree == NULL || !node_in_tree(node, shell->lock_tree))) return NULL;
	return ss->surface;
}

static void tool_axis(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_axis);
	struct wlr_tablet_tool_axis_event *ev = data;
	idle_activity(shell);
	double x = (ev->updated_axes & WLR_TABLET_TOOL_AXIS_X) ? ev->x : NAN;
	double y = (ev->updated_axes & WLR_TABLET_TOOL_AXIS_Y) ? ev->y : NAN;
	wlr_cursor_warp_absolute(shell->cursor, &ev->tablet->base, x, y);
	struct wlr_tablet_v2_tablet *tab = ev->tablet->base.data;
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	double sx, sy;
	struct wlr_surface *surface = surface_under(shell, &sx, &sy);
	if (tab != NULL && t != NULL && surface != NULL && wlr_surface_accepts_tablet_v2(surface, tab)) {
		if (t->focused_surface != surface) wlr_tablet_v2_tablet_tool_notify_proximity_in(t, tab, surface);
		wlr_tablet_v2_tablet_tool_notify_motion(t, sx, sy);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_PRESSURE) wlr_tablet_v2_tablet_tool_notify_pressure(t, ev->pressure);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_DISTANCE) wlr_tablet_v2_tablet_tool_notify_distance(t, ev->distance);
		if (ev->updated_axes & (WLR_TABLET_TOOL_AXIS_TILT_X | WLR_TABLET_TOOL_AXIS_TILT_Y)) {
			wlr_tablet_v2_tablet_tool_notify_tilt(t, ev->tilt_x, ev->tilt_y);
		}
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_ROTATION) wlr_tablet_v2_tablet_tool_notify_rotation(t, ev->rotation);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_SLIDER) wlr_tablet_v2_tablet_tool_notify_slider(t, ev->slider);
		if (ev->updated_axes & WLR_TABLET_TOOL_AXIS_WHEEL) wlr_tablet_v2_tablet_tool_notify_wheel(t, ev->wheel_delta, 0);
		return;
	}
	if (t != NULL && t->focused_surface != NULL) wlr_tablet_v2_tablet_tool_notify_proximity_out(t);
	process_cursor_motion(shell, ev->time_msec);
	wlr_seat_pointer_notify_frame(shell->seat);
}

static void tool_proximity(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_proximity);
	struct wlr_tablet_tool_proximity_event *ev = data;
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	if (ev->state == WLR_TABLET_TOOL_PROXIMITY_OUT) {
		if (t != NULL && t->focused_surface != NULL) wlr_tablet_v2_tablet_tool_notify_proximity_out(t);
		return;
	}
	wlr_cursor_warp_absolute(shell->cursor, &ev->tablet->base, ev->x, ev->y);
	process_cursor_motion(shell, ev->time_msec);
}

static void tool_tip(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_tip);
	struct wlr_tablet_tool_tip_event *ev = data;
	idle_activity(shell);
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	if (t != NULL && t->focused_surface != NULL) {
		if (ev->state == WLR_TABLET_TOOL_TIP_DOWN) wlr_tablet_v2_tablet_tool_notify_down(t);
		else wlr_tablet_v2_tablet_tool_notify_up(t);
		return;
	}
	// a mouse: the tip is the left button (through the same path as a click: frames, focus)
	struct wlr_pointer_button_event b = {
		.time_msec = ev->time_msec, .button = 0x110 /* BTN_LEFT */,
		.state = ev->state == WLR_TABLET_TOOL_TIP_DOWN ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED,
	};
	wl_signal_emit_mutable(&shell->cursor->events.button, &b);
}

static void tool_button(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, tool_button);
	struct wlr_tablet_tool_button_event *ev = data;
	struct wlr_tablet_v2_tablet_tool *t = tool_v2(shell, ev->tool);
	if (t != NULL && t->focused_surface != NULL) {
		wlr_tablet_v2_tablet_tool_notify_button(t, ev->button,
			ev->state == WLR_BUTTON_PRESSED ? ZWP_TABLET_PAD_V2_BUTTON_STATE_PRESSED : ZWP_TABLET_PAD_V2_BUTTON_STATE_RELEASED);
		return;
	}
	wlr_seat_pointer_notify_button(shell->seat, ev->time_msec, ev->button,
		ev->state == WLR_BUTTON_PRESSED ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
	wlr_seat_pointer_notify_frame(shell->seat);
}

// ---- the Print key: the screen dims, the pointer drags an area (a click: the whole screen it is on;
// Enter: the screen in use; Escape: nothing), then carbonian-shot takes it once a frame without the
// dimming is on screen ----

static void shot_place(struct shell *shell) {
	struct wlr_box all = {0};
	wlr_output_layout_get_box(shell->output_layout, NULL, &all);
	struct wlr_box sel = {0};
	if (shell->shot_dragging) {
		double x0 = fmin(shell->shot_x0, ptr_x(shell)), y0 = fmin(shell->shot_y0, ptr_y(shell));
		sel.x = (int)x0;
		sel.y = (int)y0;
		sel.width = (int)fabs(ptr_x(shell) - shell->shot_x0);
		sel.height = (int)fabs(ptr_y(shell) - shell->shot_y0);
	}
	// four dim bands around the area (all of it dim before the drag)
	struct { int x, y, w, h; } band[4] = {
		{all.x, all.y, all.width, sel.width ? sel.y - all.y : all.height},
		{all.x, sel.y + sel.height, all.width, sel.width ? all.y + all.height - sel.y - sel.height : 0},
		{all.x, sel.y, sel.width ? sel.x - all.x : 0, sel.height},
		{sel.x + sel.width, sel.y, sel.width ? all.x + all.width - sel.x - sel.width : 0, sel.height},
	};
	for (int i = 0; i < 4; i++) {
		wlr_scene_rect_set_size(shell->shot_dim[i], band[i].w > 0 ? band[i].w : 0, band[i].h > 0 ? band[i].h : 0);
		wlr_scene_node_set_position(&shell->shot_dim[i]->node, band[i].x, band[i].y);
	}
	struct { int x, y, w, h; } edge[4] = {
		{sel.x - 2, sel.y - 2, sel.width + 4, 2}, {sel.x - 2, sel.y + sel.height, sel.width + 4, 2},
		{sel.x - 2, sel.y, 2, sel.height}, {sel.x + sel.width, sel.y, 2, sel.height},
	};
	for (int i = 0; i < 4; i++) {
		wlr_scene_node_set_enabled(&shell->shot_edge[i]->node, sel.width > 0);
		wlr_scene_rect_set_size(shell->shot_edge[i], edge[i].w, edge[i].h);
		wlr_scene_node_set_position(&shell->shot_edge[i]->node, edge[i].x, edge[i].y);
	}
}

static void shot_begin(struct shell *shell) {
	if (shell->shot_selecting || shell->locked || shell->greeter_mode || shell->greeter != NULL) return;
	shell->shot_selecting = true;
	shell->shot_dragging = false;
	shell->shot_tree = wlr_scene_tree_create(&shell->scene->tree);
	float dim[4] = {0, 0, 0, 0.45f}, accent[4];
	palette_rgba(PAL_ACCENT, accent);
	for (int i = 0; i < 4; i++) {
		shell->shot_dim[i] = wlr_scene_rect_create(shell->shot_tree, 0, 0, dim);
		shell->shot_edge[i] = wlr_scene_rect_create(shell->shot_tree, 0, 0, accent);
	}
	shot_place(shell);
	wlr_seat_pointer_clear_focus(shell->seat);
	wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, "crosshair");
	shell->cursor_ours = true;
	shell->our_cursor = "crosshair";
}

static int shot_go(void *data) {
	struct shell *shell = data;
	if (shell->shot_cmd[0]) spawn(shell->shot_cmd);
	shell->shot_cmd[0] = 0;
	return 0;
}

static void shot_end(struct shell *shell, const struct wlr_box *box) {
	if (!shell->shot_selecting) return;
	shell->shot_selecting = false;
	shell->shot_dragging = false;
	wlr_scene_node_destroy(&shell->shot_tree->node);
	shell->shot_tree = NULL;
	shell->cursor_ours = false;
	if (box == NULL || box->width < 1 || box->height < 1) return;
	snprintf(shell->shot_cmd, sizeof shell->shot_cmd, "exec carbonian-shot %d %d %d %d", box->x, box->y, box->width, box->height);
	// a frame without the dimming first: the picture is taken from the screen
	if (shell->shot_timer == NULL) shell->shot_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), shot_go, shell);
	wl_event_source_timer_update(shell->shot_timer, 120);
}

static void shot_screen_at(struct shell *shell, struct output *o) {
	struct wlr_box b = output_box(shell, o);
	shot_end(shell, &b);
}

// ---- the screen shared or recorded: a client asking wlr-screencopy for frame after frame (a
// portal's screencast, a recorder), not a single picture (grim) ----

static int share_poll(void *data) {
	struct shell *shell = data;
	long now = now_ms();
	bool asking = shell->ext_captures > 0 || (shell->screencopy != NULL && !wl_list_empty(&shell->screencopy->frames));
	if (asking) {
		shell->share_streak++;
		shell->share_seen = now;
	} else {
		shell->share_streak = 0;
	}
	bool sharing = shell->sharing ? now - shell->share_seen < 2500 : shell->share_streak >= 4;
	if (sharing != shell->sharing) {
		shell->sharing = sharing;
		char cmd[160];
		snprintf(cmd, sizeof cmd, "tmux set-option -g @carbonian-sharing %d 2>/dev/null; tmux refresh-client -S 2>/dev/null", sharing ? 1 : 0);
		spawn(cmd);
	}
	wl_event_source_timer_update(shell->share_timer, 200);
	return 0;
}

// ---- night light: the screens' gamma tables, warmer (a colour temperature, 6500 K is neutral);
// on, off, or between two times of day; changes fade over two seconds ----

#define NIGHT_FADE_MS 2000

static void kelvin_rgb(double k, double *r, double *g, double *b) {   // the usual blackbody fit
	double t = k / 100;
	*r = t <= 66 ? 1 : fmin(1, 329.698727446 * pow(t - 60, -0.1332047592) / 255);
	*g = t <= 66 ? fmin(1, (99.4708025861 * log(t) - 161.1195681661) / 255) : fmin(1, 288.1221695283 * pow(t - 60, -0.0755148492) / 255);
	*b = t >= 66 ? 1 : t <= 19 ? 0 : fmin(1, (138.5177312231 * log(t - 10) - 305.0447927307) / 255);
}

static void night_gamma(struct shell *shell, double kelvin) {
	double r, g, b, nr, ng, nb;
	kelvin_rgb(kelvin, &r, &g, &b);
	kelvin_rgb(6500, &nr, &ng, &nb);   // 6500 K: the colours as they are
	r = fmin(1, r / nr); g = fmin(1, g / ng); b = fmin(1, b / nb);
	// one table for every screen, given to the scene with each frame (wlr_scene_output_commit):
	// never a commit of its own, which raced the screens' page flips
	struct wlr_color_transform *tr = NULL;
	if (kelvin < 6499) {
		enum { N = 256 };
		uint16_t lut[3 * N];
		for (int i = 0; i < N; i++) {
			double v = (double)i / (N - 1) * 65535;
			lut[i] = (uint16_t)(v * r);
			lut[N + i] = (uint16_t)(v * g);
			lut[2 * N + i] = (uint16_t)(v * b);
		}
		tr = wlr_color_transform_init_lut_3x1d(N, lut, lut + N, lut + 2 * N);
	}
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		if (o->night != NULL) wlr_color_transform_unref(o->night);
		o->night = tr != NULL ? wlr_color_transform_ref(tr) : NULL;
		o->night_dirty = true;
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
	if (tr != NULL) wlr_color_transform_unref(tr);
	shell->night_cur = kelvin;
}

static bool night_now(struct shell *shell) {
	if (shell->night_mode != 2) return shell->night_mode == 1;
	time_t t = time(NULL);
	struct tm lt;
	localtime_r(&t, &lt);
	int m = lt.tm_hour * 60 + lt.tm_min;
	return shell->night_from <= shell->night_to ? (m >= shell->night_from && m < shell->night_to)
		: (m >= shell->night_from || m < shell->night_to);
}

static int night_tick(void *data) {
	struct shell *shell = data;
	double goal = night_now(shell) ? shell->night_temp : 6500;
	if (goal != shell->night_goal) {   // a new goal: fade there from where it is
		shell->night_goal = goal;
		shell->night_start_k = shell->night_cur;
		shell->night_fade_start = now_ms();
	}
	if (shell->night_cur != goal) {
		double t = (now_ms() - shell->night_fade_start) / (double)NIGHT_FADE_MS;
		if (t >= 1 || anim_factor == 0) t = 1;
		night_gamma(shell, shell->night_start_k + (goal - shell->night_start_k) * t);
		wl_event_source_timer_update(shell->night_timer, t >= 1 ? 30000 : 50);
		return 0;
	}
	wl_event_source_timer_update(shell->night_timer, 30000);   // auto: the time is looked at again
	return 0;
}

static void night_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/night", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/night", home);
	else path[0] = 0;
}

// ~/.config/carbonian/night: "off", "on 4000", or "auto 4000 20:00 06:30"
static void night_load(struct shell *shell) {
	shell->night_mode = 0;
	shell->night_temp = 4000;
	shell->night_from = 20 * 60;
	shell->night_to = 6 * 60 + 30;
	shell->night_cur = shell->night_goal = 6500;
	if (shell->greeter_mode) return;
	char path[512], mode[8] = "";
	int k = 0, h1 = 0, m1 = 0, h2 = 0, m2 = 0;
	night_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	int got = fscanf(f, "%7s %d %d:%d %d:%d", mode, &k, &h1, &m1, &h2, &m2);
	fclose(f);
	shell->night_mode = strcmp(mode, "on") == 0 ? 1 : strcmp(mode, "auto") == 0 ? 2 : 0;
	if (got >= 2 && k >= 1500 && k <= 6500) shell->night_temp = k;
	if (got >= 6) { shell->night_from = h1 * 60 + m1; shell->night_to = h2 * 60 + m2; }
}

static void night_save(struct shell *shell) {
	char path[512], dir[512];
	night_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	static const char *names[] = {"off", "on", "auto"};
	fprintf(f, "%s %d %02d:%02d %02d:%02d\n", names[shell->night_mode], shell->night_temp,
		shell->night_from / 60, shell->night_from % 60, shell->night_to / 60, shell->night_to % 60);
	fclose(f);
}

static void night_kick(struct shell *shell) {
	if (shell->night_timer == NULL) {
		shell->night_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), night_tick, shell);
	}
	wl_event_source_timer_update(shell->night_timer, 1);
}

// a screen turned on again (power, a mode, hotplug) has a neutral table: warm again at once
static void night_reapply(struct shell *shell) {
	if (shell->night_cur < 6500) night_gamma(shell, shell->night_cur);
}

// ---- colour filter: everything the screens show in grey, e-ink, sepia...: rgb' = M * rgb + S * alpha
// in the GLES2 renderer's shaders (Carbonian's wlroots patch: wlr_gles2_renderer_set_color_filter;
// the stock wlroots has none, and then the filter says so). No extra pass over the screen. Changes
// fade over a third of a second; direct scanout (which would bypass the renderer) is off while
// a filter is on. The choice is one word in ~/.config/carbonian/filter ----

#define FILTER_FADE_MS 350
#define LUM(g) (g) * 0.2126f, (g) * 0.7152f, (g) * 0.0722f

struct filter_def {
	char name[32];
	float m[9], s[3];
};

static const struct filter_def FILTERS_BUILTIN[] = {
	{"off",       {1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0}},
	{"grayscale", {LUM(1), LUM(1), LUM(1)}, {0, 0, 0}},
	// e-ink: grey on paper: blacks lifted to a dark grey, whites pulled down to a warm light grey
	{"eink",      {LUM(0.80f), LUM(0.80f), LUM(0.77f)}, {0.100f, 0.095f, 0.080f}},
	{"sepia",     {0.291f, 0.569f, 0.140f, 0.258f, 0.508f, 0.124f, 0.201f, 0.395f, 0.097f}, {0, 0, 0}},
	{"invert",    {-1, 0, 0, 0, -1, 0, 0, 0, -1}, {1, 1, 1}},
};
#define MAX_FILTERS 24

// the table in use: the built-in ones, then those of filters.conf (a name already there is replaced;
// "off" never is)
static struct filter_def FILTERS[MAX_FILTERS];
static int NFILTERS;

// filters.conf (/etc/carbonian, then ~/.config/carbonian), one per line:
//   filter NAME m11 m12 m13 m21 m22 m23 m31 m32 m33 [s1 s2 s3]     rgb' = M * rgb + S * alpha
static void filters_load(void) {
	NFILTERS = (int)(sizeof FILTERS_BUILTIN / sizeof FILTERS_BUILTIN[0]);
	memcpy(FILTERS, FILTERS_BUILTIN, sizeof FILTERS_BUILTIN);
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[512] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/filters.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/filters.conf", home);
	const char *files[] = {"/etc/carbonian/filters.conf", user};
	for (int k = 0; k < 2; k++) {
		FILE *f = files[k][0] ? fopen(files[k], "r") : NULL;
		if (f == NULL) continue;
		char line[300];
		while (fgets(line, sizeof line, f)) {
			char key[16], name[32];
			float v[12] = {0};
			if (line[0] == '#') continue;
			int got = sscanf(line, "%15s %31s %f %f %f %f %f %f %f %f %f %f %f %f", key, name,
				&v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10], &v[11]);
			if (got < 11 || strcmp(key, "filter") != 0 || strcmp(name, "off") == 0 ||
					strcmp(name, "next") == 0 || strcmp(name, "toggle") == 0 || strcmp(name, "reload") == 0) continue;
			int at = -1;
			for (int i = 1; i < NFILTERS; i++) if (strcmp(FILTERS[i].name, name) == 0) at = i;
			if (at < 0) {
				if (NFILTERS >= MAX_FILTERS) continue;
				at = NFILTERS++;
			}
			snprintf(FILTERS[at].name, sizeof FILTERS[at].name, "%s", name);
			memcpy(FILTERS[at].m, v, sizeof FILTERS[at].m);
			memcpy(FILTERS[at].s, v + 9, sizeof FILTERS[at].s);   // zeros when the line has no shift
		}
		fclose(f);
	}
}

static void filter_apply(struct shell *shell, const float *m, const float *sh) {
	if (shell->filter_set == NULL) return;
	shell->filter_set(shell->renderer, m, sh);
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {   // nothing on screen changed as far as the scene knows
		struct wlr_scene_output *so = wlr_scene_get_scene_output(shell->scene, o->wlr_output);
		if (so != NULL) wlr_damage_ring_add_whole(&so->damage_ring);
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
}

static int filter_tick(void *data) {
	struct shell *shell = data;
	const struct filter_def *to = &FILTERS[shell->filter];
	double t = (now_ms() - shell->filter_start) / (double)FILTER_FADE_MS;
	if (t >= 1) {
		memcpy(shell->filter_cur_m, to->m, sizeof to->m);
		memcpy(shell->filter_cur_s, to->s, sizeof to->s);
		filter_apply(shell, to->m, to->s);
		if (shell->scanout_set != NULL) shell->scanout_set(shell->scene, shell->filter == 0 && shell->crt == 0);
		return 0;
	}
	double e = t * t * (3 - 2 * t);
	for (int i = 0; i < 9; i++) shell->filter_cur_m[i] = shell->filter_from_m[i] + (to->m[i] - shell->filter_from_m[i]) * e;
	for (int i = 0; i < 3; i++) shell->filter_cur_s[i] = shell->filter_from_s[i] + (to->s[i] - shell->filter_from_s[i]) * e;
	filter_apply(shell, shell->filter_cur_m, shell->filter_cur_s);
	wl_event_source_timer_update(shell->filter_timer, 16);
	return 0;
}

// go to filter index i: fade there from where the screens are now (or at once)
static void filter_go(struct shell *shell, int i, bool fade) {
	shell->filter = i;
	if (shell->filter_timer == NULL) {
		shell->filter_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), filter_tick, shell);
	}
	memcpy(shell->filter_from_m, shell->filter_cur_m, sizeof shell->filter_cur_m);
	memcpy(shell->filter_from_s, shell->filter_cur_s, sizeof shell->filter_cur_s);
	shell->filter_start = fade ? now_ms() : now_ms() - FILTER_FADE_MS;
	if (i != 0 && shell->scanout_set != NULL) shell->scanout_set(shell->scene, false);
	wl_event_source_timer_update(shell->filter_timer, 1);
}

static void filter_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	path[0] = 0;
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/filter", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/filter", home);
}

static void filter_save(struct shell *shell) {
	char path[512], dir[512];
	filter_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", FILTERS[shell->filter].name);
	fclose(f);
}


// ---- styles: the CRT look: scanlines, a colour mask and darker corners over everything the screens show,
// computed per pixel in the same shaders as the colour filter (wlr_gles2_renderer_set_crt: no extra
// pass). A setting of its own, next to the palette, the colour filter and the night light: styles are
// named in style.conf; the choice is one word in ~/.config/carbonian/style ----

struct crt_def {
	char name[32];
	float scan, period, mask, vignette, boost, glow;   // boost: the light's gain (1: none), glow: the spill of light
	float curve;                                       // the tube's bow (0: flat; 0.04 is a gentle one)
	char shader[40];                                   // a post-processing shader of the user's (shaders/NAME.frag), or none
};

static const struct crt_def CRTS_BUILTIN[] = {
	{"off",       0,     3, 0,     0,     1,     0,     0, ""},
	{"scanlines", 0.30f, 3, 0,     0,     1,     0,     0, ""},      // a dark row every third one
	{"soft",      0.15f, 2, 0,     0.20f, 1,     0,     0, ""},      // a fine, light grain and a little shade in the corners
	{"crt",       0.35f, 3, 0.25f, 0.45f, 1,     0,     0, ""},      // the lot
	{"aperture",  0,     3, 0.55f, 0.25f, 1,     0,     0, ""},      // a colour mask in columns, no scanlines
	{"phosphor",  0.35f, 4, 0.12f, 0.40f, 1.18f, 0.30f, 0, ""},      // a dark row every fourth one, the light paid back, a glow
	{"tube",      0.35f, 4, 0.12f, 0.40f, 1.18f, 0.30f, 0.04f, ""},  // the same on a curved screen
};
#define MAX_CRTS 16
static struct crt_def CRTS[MAX_CRTS];
static int NCRTS;
// settings of their own in style.conf ("glow high", "boost 120%"): they replace that value of whatever style is on
// (negative: not set); the quick settings' more screen (carbonian-tweaks) writes them
static float CRT_OV_GLOW = -1, CRT_OV_BOOST = -1, CRT_OV_CURVE = -1;
static char CRT_OV_SHADER[40];   // "shader NAME|off" on a line of its own; empty: the style's own

// style.conf (/etc/carbonian, then ~/.config/carbonian), one per line:
//   style NAME  scan 30%  period 3  mask 0%  vignette 0%  boost 100%  glow 0%  curve 0%  shader NAME   (left out: zero; period 3, boost 100%)
static float crt_glow_word(const char *w) {   // off, low, medium, high, or a percentage
	if (strcmp(w, "off") == 0) return 0;
	if (strcmp(w, "low") == 0) return 0.15f;
	if (strcmp(w, "medium") == 0) return 0.30f;
	if (strcmp(w, "high") == 0) return 0.50f;
	return -2;
}

static float crt_value(const char *w) {
	char *end;
	float v = strtof(w, &end);
	if (end != w && *end == '%') v /= 100;
	return v;
}

static void crts_load(void) {
	NCRTS = (int)(sizeof CRTS_BUILTIN / sizeof CRTS_BUILTIN[0]);
	memcpy(CRTS, CRTS_BUILTIN, sizeof CRTS_BUILTIN);
	CRT_OV_GLOW = CRT_OV_BOOST = CRT_OV_CURVE = -1;
	CRT_OV_SHADER[0] = 0;
	char user[512] = "";
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/style.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/style.conf", home);
	const char *files[] = {"/etc/carbonian/style.conf", user};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[256];
		while (fgets(line, sizeof line, f)) {
			if (line[0] == '#') continue;
			char *tok[24];
			int nt = 0;
			for (char *w = strtok(line, " \t\r\n"); w != NULL && nt < 24; w = strtok(NULL, " \t\r\n")) tok[nt++] = w;
			if (nt == 2 && strcmp(tok[0], "glow") == 0) {   // "glow low|medium|high|off|N%" over whatever style is on
				float g = crt_glow_word(tok[1]);
				if (g == -2) g = crt_value(tok[1]);
				CRT_OV_GLOW = g < 0 ? -1 : (g > 1 ? 1 : g);   // "style" (or anything else) leaves it to the style
				continue;
			}
			if (nt == 2 && strcmp(tok[0], "curve") == 0) {   // "curve off|subtle|medium|strong|N%" over whatever style is on
				float c = strcmp(tok[1], "off") == 0 ? 0 : strcmp(tok[1], "subtle") == 0 ? 0.025f :
					strcmp(tok[1], "medium") == 0 ? 0.05f : strcmp(tok[1], "strong") == 0 ? 0.08f : crt_value(tok[1]);
				CRT_OV_CURVE = (c >= 0 && c <= 0.2f && strcmp(tok[1], "style") != 0) ? c : -1;
				continue;
			}
			if (nt == 2 && strcmp(tok[0], "shader") == 0) {   // "shader NAME" (a file of shaders/), "off", or "style"
				snprintf(CRT_OV_SHADER, sizeof CRT_OV_SHADER, "%s", strcmp(tok[1], "style") == 0 ? "" : tok[1]);
				continue;
			}
			if (nt == 2 && strcmp(tok[0], "boost") == 0) {   // "boost 120%" the same
				float b = crt_value(tok[1]);
				CRT_OV_BOOST = (b >= 0.5f && b <= 2) ? b : -1;
				continue;
			}
			if (nt < 2 || strcmp(tok[0], "style") != 0 || strcmp(tok[1], "off") == 0) continue;
			struct crt_def d = {.period = 3, .boost = 1};
			snprintf(d.name, sizeof d.name, "%s", tok[1]);
			for (int k = 2; k + 1 < nt; k += 2) {
				float v = crt_value(tok[k + 1]);
				if (strcmp(tok[k], "scan") == 0) d.scan = v;
				else if (strcmp(tok[k], "period") == 0) d.period = v;
				else if (strcmp(tok[k], "mask") == 0) d.mask = v;
				else if (strcmp(tok[k], "vignette") == 0) d.vignette = v;
				else if (strcmp(tok[k], "boost") == 0) d.boost = v;
				else if (strcmp(tok[k], "glow") == 0) d.glow = v;
				else if (strcmp(tok[k], "curve") == 0) d.curve = v;
				else if (strcmp(tok[k], "shader") == 0) snprintf(d.shader, sizeof d.shader, "%s", tok[k + 1]);
			}
			int at = -1;
			for (int j = 1; j < NCRTS; j++) if (strcmp(CRTS[j].name, d.name) == 0) at = j;
			if (at < 0) {
				if (NCRTS >= MAX_CRTS) continue;
				at = NCRTS++;
			}
			CRTS[at] = d;
		}
		fclose(f);
	}
}

static void crt_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	path[0] = 0;
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/style", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/style", home);
}

static void crt_save(struct shell *shell) {
	char path[512], dir[512];
	crt_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", CRTS[shell->crt].name);
	fclose(f);
}

// the user's shaders: shaders/NAME.frag in ~/.config/carbonian, /etc/carbonian, /usr/share/carbonian (the first
// that is there): a fragment shader for the second drawing (see /usr/share/carbonian/shaders/README). NAME is
// letters, digits, - _ . only; the file at most 64 KB. A shader that uses `time` gets 30 frames a second.
static char *shader_read(const char *name) {
	if (name[0] == 0 || strcmp(name, "off") == 0 || strlen(name) > 36) return NULL;
	for (const char *c = name; *c; c++) {
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_' || *c == '.')) return NULL;
	}
	if (name[0] == '.') return NULL;
	char user[512] = "", path[560];
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/shaders", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/shaders", home);
	const char *dirs[] = {user, "/etc/carbonian/shaders", "/usr/share/carbonian/shaders"};
	for (int i = 0; i < 3; i++) {
		if (!dirs[i][0]) continue;
		snprintf(path, sizeof path, "%s/%s.frag", dirs[i], name);
		FILE *f = fopen(path, "r");
		if (f == NULL) continue;
		char *buf = malloc(65537);
		size_t n = buf ? fread(buf, 1, 65536, f) : 0;
		fclose(f);
		if (buf == NULL || n == 0) { free(buf); continue; }
		buf[n] = 0;
		return buf;
	}
	return NULL;
}

static int post_tick(void *data) {
	struct shell *shell = data;
	if (!shell->post_user) return 0;
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
	wl_event_source_timer_update(shell->post_timer, 33);
	return 0;
}

// go to style i: at once (the colour filter fades; this one is not a colour)
static void crt_go(struct shell *shell, int i) {
	shell->crt = i;
	struct crt_def e = CRTS[i];
	if (i != 0) {   // the settings of their own win over the style's value
		if (CRT_OV_GLOW >= 0) e.glow = CRT_OV_GLOW;
		if (CRT_OV_BOOST >= 0) e.boost = CRT_OV_BOOST;
		if (CRT_OV_CURVE >= 0) e.curve = CRT_OV_CURVE;
	}
	shell->crt_curve = shell->curve_set != NULL ? e.curve : 0;
	// a shader of the user's: the style's, or the one of the setting of its own
	const char *want = CRT_OV_SHADER[0] ? CRT_OV_SHADER : e.shader;
	if (i == 0) want = "";
	char *src = shell->post_shader_set != NULL ? shader_read(want) : NULL;
	if (shell->post_shader_set != NULL) shell->post_shader_set(shell->renderer, src);
	shell->post_user = src != NULL;
	snprintf(shell->post_shader, sizeof shell->post_shader, "%s", src != NULL ? want : "");
	if (want[0] && strcmp(want, "off") != 0 && src == NULL) wlr_log(WLR_ERROR, "style %s: no shader %s (shaders/%s.frag)", CRTS[i].name, want, want);
	bool animated = src != NULL && strstr(src, "time") != NULL;
	free(src);
	if (animated) {
		if (shell->post_timer == NULL) shell->post_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), post_tick, shell);
		wl_event_source_timer_update(shell->post_timer, 33);
	} else if (shell->post_timer != NULL) {
		wl_event_source_timer_update(shell->post_timer, 0);
	}
	const struct crt_def *d = &e;
	if (shell->crt_set == NULL) return;
	shell->crt_set(shell->renderer, d->scan, d->period, d->mask, d->vignette, d->boost, d->glow);
	if (shell->scanout_set != NULL) shell->scanout_set(shell->scene, i == 0 && shell->filter == 0);
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		struct wlr_scene_output *so = wlr_scene_get_scene_output(shell->scene, o->wlr_output);
		if (so != NULL) wlr_damage_ring_add_whole(&so->damage_ring);
		if (o->wlr_output->enabled) wlr_output_schedule_frame(o->wlr_output);
	}
}

// once the renderer exists: find the patch, then the saved choice, at once
static void filter_init(struct shell *shell) {
	filters_load();
	for (int i = 0; i < 9; i++) shell->filter_cur_m[i] = (i % 4 == 0);   // identity
	void *self = dlopen(NULL, RTLD_NOW);
	if (self != NULL && wlr_renderer_is_gles2(shell->renderer)) {
		*(void **)&shell->filter_set = dlsym(self, "wlr_gles2_renderer_set_color_filter");
		*(void **)&shell->scanout_set = dlsym(self, "wlr_scene_set_direct_scanout");
		*(void **)&shell->crt_set = dlsym(self, "wlr_gles2_renderer_set_crt");
		*(void **)&shell->curve_set = dlsym(self, "wlr_gles2_renderer_set_curve");
		*(void **)&shell->post_on_set = dlsym(self, "wlr_gles2_renderer_set_post_on");
		*(void **)&shell->post_shader_set = dlsym(self, "wlr_gles2_renderer_set_post_shader");
		*(void **)&shell->post_error_get = dlsym(self, "wlr_gles2_renderer_get_post_error");
	}
	crts_load();
	if (shell->crt_set != NULL && !shell->greeter_mode) {
		char cpath[512], cword[32] = "";
		crt_path(cpath, sizeof cpath);
		FILE *cf = cpath[0] ? fopen(cpath, "r") : NULL;
		if (cf != NULL) {
			if (fscanf(cf, "%31s", cword) != 1) cword[0] = 0;
			fclose(cf);
		}
		for (int i = 1; i < NCRTS; i++) {
			if (strcmp(cword, CRTS[i].name) == 0) crt_go(shell, i);
		}
	}
	if (shell->filter_set == NULL || shell->greeter_mode) return;
	char path[512], word[32] = "";
	filter_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	if (fscanf(f, "%31s", word) != 1) word[0] = 0;
	fclose(f);
	for (int i = 1; i < NFILTERS; i++) {
		if (strcmp(word, FILTERS[i].name) == 0) filter_go(shell, i, false);
	}
}

// ---- an app holding the keyboard shortcuts: only while it has the keyboard; Super+Escape gives them
// back to Carbonian (until that app has the keyboard again); a toast says so the first time ----

static struct wlr_keyboard_shortcuts_inhibitor_v1 *kbd_inhibitor_active(struct shell *shell) {
	if (shell->kbd_inhibit == NULL) return NULL;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *in;
	wl_list_for_each(in, &shell->kbd_inhibit->inhibitors, link) {
		if (in->active && in->surface == shell->seat->keyboard_state.focused_surface) return in;
	}
	return NULL;
}

static void kbd_inhibit_refresh(struct shell *shell) {
	if (shell->kbd_inhibit == NULL) return;
	struct wlr_surface *focus = shell->seat->keyboard_state.focused_surface;
	if (focus != shell->kbd_inhibit_revoked) shell->kbd_inhibit_revoked = NULL;
	struct wlr_keyboard_shortcuts_inhibitor_v1 *in;
	wl_list_for_each(in, &shell->kbd_inhibit->inhibitors, link) {
		bool want = in->surface == focus && focus != shell->kbd_inhibit_revoked && !shell->locked;
		if (want && !in->active) {
			wlr_keyboard_shortcuts_inhibitor_v1_activate(in);
			if (shell->kbd_inhibit_told != in->surface) {
				shell->kbd_inhibit_told = in->surface;
				toast_add(shell, 0, 1, "keyboard", "This app has the keyboard shortcuts",
					"Super+Esc gives them back to Carbonian");
			}
		} else if (!want && in->active) {
			wlr_keyboard_shortcuts_inhibitor_v1_deactivate(in);
		}
	}
}

static void new_kbd_inhibitor(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_kbd_inhibitor);
	(void)data;
	kbd_inhibit_refresh(shell);
}

// ---- sandboxed apps (a Flatpak's security context): none of the protocols that see or drive the
// whole session (screen capture, clipboard managers, virtual input, screens, gamma, the lock) ----

static bool global_filter(const struct wl_client *client, const struct wl_global *global, void *data) {
	struct shell *shell = data;
	if (shell->security == NULL || wlr_security_context_manager_v1_lookup_client(shell->security, client) == NULL) return true;
	static const char *const privileged[] = {
		"zwlr_screencopy_manager_v1", "zwlr_data_control_manager_v1", "ext_data_control_manager_v1",
		"ext_image_copy_capture_manager_v1", "ext_output_image_capture_source_manager_v1",
		"ext_foreign_toplevel_image_capture_source_manager_v1", "zwlr_output_manager_v1", "zwlr_foreign_toplevel_manager_v1",
		"zwlr_output_power_manager_v1", "zwp_virtual_keyboard_manager_v1", "zwlr_virtual_pointer_manager_v1",
		"zwp_input_method_manager_v2", "zwlr_gamma_control_manager_v1", "ext_session_lock_manager_v1",
		"wp_security_context_manager_v1", "zwlr_export_dmabuf_manager_v1",
	};
	const char *name = wl_global_get_interface(global)->name;
	for (size_t i = 0; i < sizeof privileged / sizeof *privileged; i++) {
		if (strcmp(name, privileged[i]) == 0) return false;
	}
	return true;
}

// ---- wayvnc, ydotool, KDE Connect: a pointer driven by a program ----
static void new_virtual_pointer(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_virtual_pointer);
	struct wlr_virtual_pointer_v1_new_pointer_event *ev = data;
	wlr_cursor_attach_input_device(shell->cursor, &ev->new_pointer->pointer.base);
}

// ---- wlopm and friends: one screen off or on (as carbonian-ctl power does for all) ----
static void power_set_mode(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, power_set_mode);
	struct wlr_output_power_v1_set_mode_event *ev = data;
	if (ev->mode == ZWLR_OUTPUT_POWER_V1_MODE_OFF) {
		if (!ev->output->enabled) return;
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_state_set_enabled(&st, false);
		wlr_output_commit_state(ev->output, &st);
		wlr_output_state_finish(&st);
	} else if (!ev->output->enabled) {
		struct wlr_box b = {0};
		wlr_output_layout_get_box(shell->output_layout, ev->output, &b);
		if (!wlr_box_empty(&b)) output_turn_on(shell, ev->output, NULL);   // a screen the mode keeps off stays off
	}
}

// ---- the system bell (xdg-system-bell: a terminal's ^G, GTK's beep): the edge of the screen in use
// flashes in the accent colour, a moment ----
static int bell_end(void *data) {
	struct shell *shell = data;
	if (shell->bell != NULL) {
		wlr_scene_node_destroy(&shell->bell->node);
		shell->bell = NULL;
	}
	return 0;
}

static void bell_ring(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, bell_ring);
	(void)data;
	if (shell->locked || shell->dnd) return;
	bell_end(shell);
	struct wlr_box b = output_box(shell, focus_screen(shell));
	float accent[4];
	palette_rgba(PAL_ACCENT, accent);
	shell->bell = wlr_scene_tree_create(&shell->scene->tree);
	int t = 3;
	struct { int x, y, w, h; } e[4] = {{b.x, b.y, b.width, t}, {b.x, b.y + b.height - t, b.width, t},
		{b.x, b.y, t, b.height}, {b.x + b.width - t, b.y, t, b.height}};
	for (int i = 0; i < 4; i++) {
		struct wlr_scene_rect *r = wlr_scene_rect_create(shell->bell, e[i].w, e[i].h, accent);
		wlr_scene_node_set_position(&r->node, e[i].x, e[i].y);
	}
	if (shell->bell_timer == NULL) shell->bell_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), bell_end, shell);
	wl_event_source_timer_update(shell->bell_timer, 150);
}

// ---- ext-image-copy-capture: a session open is a screen being captured ----
struct capture_watch {
	struct shell *shell;
	struct wl_listener destroy;
};

static void capture_gone(struct wl_listener *listener, void *data) {
	struct capture_watch *w = wl_container_of(listener, w, destroy);
	(void)data;
	w->shell->ext_captures--;
	wl_list_remove(&w->destroy.link);
	free(w);
}

static void new_capture(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_capture);
	struct wlr_ext_image_copy_capture_session_v1 *session = data;
	struct capture_watch *w = calloc(1, sizeof *w);
	if (w == NULL) return;
	w->shell = shell;
	w->destroy.notify = capture_gone;
	wl_signal_add(&session->events.destroy, &w->destroy);
	shell->ext_captures++;
}

// a full-screen guest on this screen asking for tearing (a game without vsync)
static bool wants_tearing(struct shell *shell, struct output *output) {
	if (shell->tearing == NULL) return false;
	struct wlr_box ob = output_box(shell, output);
	struct toplevel *t;
	wl_list_for_each(t, &shell->toplevels, link) {
		if (!t->fullscreen || !t->xdg_toplevel->base->surface->mapped || !t->frame_tree->node.enabled) continue;
		int x, y;
		if (!wlr_scene_node_coords(&t->frame_tree->node, &x, &y) || !wlr_box_contains_point(&ob, x + 1, y + 1)) continue;
		return wlr_tearing_control_manager_v1_surface_hint_from_surface(shell->tearing, t->xdg_toplevel->base->surface)
			== WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC;
	}
	return false;
}

static void handle_new_input(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_input);
	struct wlr_input_device *device = data;
	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		new_keyboard(shell, device, false);
		break;
	case WLR_INPUT_DEVICE_POINTER:
		configure_pointer(device);
		wlr_cursor_attach_input_device(shell->cursor, device);
		break;
	case WLR_INPUT_DEVICE_SWITCH:
		new_switch(shell, device);
		break;
	case WLR_INPUT_DEVICE_TABLET:   // a pen: moves the pointer; apps that ask get it as a pen
		wlr_cursor_attach_input_device(shell->cursor, device);
		device->data = wlr_tablet_create(shell->tablets, shell->seat, device);
		break;
	default:
		break;
	}
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&shell->keyboards)) {
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(shell->seat, caps);
}

static void handle_new_virtual_keyboard(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_virtual_keyboard);
	struct wlr_virtual_keyboard_v1 *vkbd = data;
	new_keyboard(shell, &vkbd->keyboard.base, true);
	wlr_seat_set_capabilities(shell->seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
}

// cursor-shape: an app names the cursor it wants ("text", "pointer"...); the theme draws it
static void request_set_shape(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_set_shape);
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;
	if (event->device_type != WLR_CURSOR_SHAPE_MANAGER_V1_DEVICE_TYPE_POINTER) return;
	if (shell->seat->pointer_state.focused_client != event->seat_client || shell->handles_cursor != NULL) return;
	wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, wlr_cursor_shape_v1_name(event->shape));
	shell->cursor_ours = false;
}

// idle-inhibit: while a mapped surface asks for it (a video, a talk), idle never comes
struct idle_inhibitor {
	struct shell *shell;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	struct wl_listener destroy;
};

static void idle_inhibit_update(struct shell *shell, struct wlr_idle_inhibitor_v1 *going) {
	bool inhibited = shell->awake;
	struct wlr_idle_inhibitor_v1 *in;
	wl_list_for_each(in, &shell->idle_inhibit->inhibitors, link) {
		if (in != going && in->surface != NULL && in->surface->mapped) inhibited = true;
	}
	wlr_idle_notifier_v1_set_inhibited(shell->idle, inhibited);
}

static void idle_inhibitor_destroy(struct wl_listener *listener, void *data) {
	struct idle_inhibitor *ii = wl_container_of(listener, ii, destroy);
	(void)data;
	wl_list_remove(&ii->destroy.link);
	idle_inhibit_update(ii->shell, ii->inhibitor);
	free(ii);
}

static void new_idle_inhibitor(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_idle_inhibitor);
	struct wlr_idle_inhibitor_v1 *inhibitor = data;
	struct idle_inhibitor *ii = calloc(1, sizeof *ii);
	if (ii == NULL) return;
	ii->shell = shell;
	ii->inhibitor = inhibitor;
	ii->destroy.notify = idle_inhibitor_destroy;
	wl_signal_add(&inhibitor->events.destroy, &ii->destroy);
	idle_inhibit_update(shell, NULL);
}

static void idle_activity(struct shell *shell) {
	if (shell->idle != NULL) wlr_idle_notifier_v1_notify_activity(shell->idle, shell->seat);
}

static void awake_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/idle", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/idle", home);
	else path[0] = 0;
}

static void awake_load(struct shell *shell) {
	char path[512], word[8] = "";
	awake_path(path, sizeof path);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	shell->awake = false;
	if (f != NULL) {
		if (fscanf(f, "%7s", word) == 1) shell->awake = strcmp(word, "off") == 0;
		fclose(f);
	}
}

static void awake_save(struct shell *shell) {
	char path[512], dir[512];
	awake_path(path, sizeof path);
	if (!path[0]) return;
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *f = fopen(path, "w");
	if (f == NULL) return;
	fprintf(f, "%s\n", shell->awake ? "off" : "on");
	fclose(f);
}

// ---- the lock (ext-session-lock): the locker (carbonian-lock, swaylock in the palette) draws; the
// compositor keeps everything else out of sight and out of reach. The background covers every
// screen the moment the lock is asked for, before the locker's first frame; if the locker dies
// without unlocking, the session stays locked and a new locker is started.

static struct toplevel *session_terminal(struct shell *shell);

static bool node_in_tree(struct wlr_scene_node *node, struct wlr_scene_tree *tree) {
	for (struct wlr_scene_tree *t = node ? node->parent : NULL; t != NULL; t = t->node.parent) {
		if (t == tree) return true;
	}
	return false;
}

static void lock_cover(struct shell *shell) {
	if (shell->lock_tree == NULL) {
		shell->lock_tree = wlr_scene_tree_create(&shell->scene->tree);
		float bg[4];
		palette_rgba(PAL_BG, bg);
		struct output *out;
		wl_list_for_each(out, &shell->outputs, link) {
			struct wlr_box b = {0};
			wlr_output_layout_get_box(shell->output_layout, out->wlr_output, &b);
			if (wlr_box_empty(&b)) continue;
			struct wlr_scene_rect *r = wlr_scene_rect_create(shell->lock_tree, b.width, b.height, bg);
			wlr_scene_node_set_position(&r->node, b.x, b.y);
		}
	}
	wlr_scene_node_raise_to_top(&shell->lock_tree->node);
}

static void lock_focus(struct shell *shell, struct wlr_surface *surface) {
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(shell->seat);
	if (keyboard != NULL) {
		wlr_seat_keyboard_notify_enter(shell->seat, surface, keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
	} else {
		wlr_seat_keyboard_notify_enter(shell->seat, surface, NULL, 0, NULL);
	}
}

static void lock_new_surface(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, lock_new_surface);
	struct wlr_session_lock_surface_v1 *ls = data;
	struct wlr_box b = {0};
	wlr_output_layout_get_box(shell->output_layout, ls->output, &b);
	struct wlr_scene_tree *t = wlr_scene_subsurface_tree_create(shell->lock_tree, ls->surface);
	if (t != NULL) wlr_scene_node_set_position(&t->node, b.x, b.y);
	wlr_session_lock_surface_v1_configure(ls, b.width, b.height);
	// the keyboard goes to the locker on the screen in use (the first one until then)
	struct wlr_surface *focused = shell->seat->keyboard_state.focused_surface;
	struct output *fs = focus_screen(shell);
	if (focused == NULL || wlr_session_lock_surface_v1_try_from_wlr_surface(focused) == NULL ||
			(fs != NULL && fs->wlr_output == ls->output)) {
		lock_focus(shell, ls->surface);
	}
}

static void lock_detach(struct shell *shell) {
	wl_list_remove(&shell->lock_new_surface.link);
	wl_list_remove(&shell->lock_unlock.link);
	wl_list_remove(&shell->lock_destroy.link);
	shell->lock = NULL;
}

static void lock_unlock(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, lock_unlock);
	(void)data;
	lock_detach(shell);
	shell->locked = false;
	if (shell->lock_tree != NULL) {
		wlr_scene_node_destroy(&shell->lock_tree->node);
		shell->lock_tree = NULL;
	}
	wlr_seat_keyboard_clear_focus(shell->seat);
	focus_toplevel(session_terminal(shell));
	process_cursor_motion(shell, (uint32_t)now_ms());
}

static void lock_destroy(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, lock_destroy);
	(void)data;
	lock_detach(shell);
	if (!shell->locked) return;
	// the locker died locked: still locked; another one, at most once a second
	wlr_log(WLR_ERROR, "the locker went away without unlocking: the session stays locked");
	wlr_seat_keyboard_clear_focus(shell->seat);
	if (now_ms() - shell->lock_respawned > 1000) {
		shell->lock_respawned = now_ms();
		spawn("exec carbonian-lock");
	}
}

static void new_lock(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_lock);
	struct wlr_session_lock_v1 *lock = data;
	if (shell->lock != NULL || shell->greeter_mode) {   // one locker at a time
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	shell->lock = lock;
	shell->locked = true;
	lock_cover(shell);
	wlr_seat_keyboard_clear_focus(shell->seat);
	wlr_seat_pointer_clear_focus(shell->seat);
	shell->lock_new_surface.notify = lock_new_surface;
	wl_signal_add(&lock->events.new_surface, &shell->lock_new_surface);
	shell->lock_unlock.notify = lock_unlock;
	wl_signal_add(&lock->events.unlock, &shell->lock_unlock);
	shell->lock_destroy.notify = lock_destroy;
	wl_signal_add(&lock->events.destroy, &shell->lock_destroy);
	wlr_session_lock_v1_send_locked(lock);
}

// pointer-constraints: the pointer locked (a game, Blender orbiting) or kept inside a region of
// the window with the keyboard; only that window's constraint is ever active
static void constraint_set(struct shell *shell, struct wlr_pointer_constraint_v1 *c) {
	if (shell->constraint == c) return;
	if (shell->constraint != NULL) {
		wl_list_remove(&shell->constraint_destroy.link);
		wlr_pointer_constraint_v1_send_deactivated(shell->constraint);
	}
	shell->constraint = c;
	if (c != NULL) {
		wl_signal_add(&c->events.destroy, &shell->constraint_destroy);
		wlr_pointer_constraint_v1_send_activated(c);
	}
}

static void constraint_refresh(struct shell *shell) {
	struct wlr_surface *focus = shell->seat->keyboard_state.focused_surface;
	struct wlr_pointer_constraint_v1 *c = focus == NULL ? NULL :
		wlr_pointer_constraints_v1_constraint_for_surface(shell->constraints, focus, shell->seat);
	constraint_set(shell, c);
}

static void constraint_destroy(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, constraint_destroy);
	(void)data;
	wl_list_remove(&shell->constraint_destroy.link);
	shell->constraint = NULL;
}

static void new_constraint(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_constraint);
	(void)data;
	constraint_refresh(shell);
}

static void keyboard_focus_change(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, focus_change);
	struct wlr_seat_keyboard_focus_change_event *event = data;
	constraint_refresh(shell);
	ime_focus(shell->ime, event->new_surface);
	kbd_inhibit_refresh(shell);
}

static void seat_request_cursor(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	if (shell->seat->pointer_state.focused_client == event->seat_client && shell->handles_cursor == NULL) {
		wlr_cursor_set_surface(shell->cursor, event->surface, event->hotspot_x, event->hotspot_y);
		shell->cursor_ours = false;
	}
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_set_selection);
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(shell->seat, event->source, event->serial);
}

// the primary selection: select to copy, middle click to paste (Firefox, GTK, foot)
static void seat_request_set_primary_selection(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_set_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *event = data;
	wlr_seat_set_primary_selection(shell->seat, event->source, event->serial);
}

// ---- pointer: plain pass-through to the surface under the cursor ----

// the toplevel a scene node belongs to (frame_tree and scene_tree carry it in node.data)
static struct toplevel *toplevel_at(struct shell *shell, double lx, double ly, struct wlr_scene_node **hit) {
	double sx, sy;
	struct wlr_scene_node *node = wlr_scene_node_at(&shell->scene->tree.node, lx, ly, &sx, &sy);
	*hit = node;
	for (struct wlr_scene_tree *tree = node ? node->parent : NULL; tree != NULL; tree = tree->node.parent) {
		if (tree->node.data != NULL) {
			return tree->node.data;
		}
	}
	return NULL;
}

// the pane handles (panes.h): a pane shows a docked guest, so its own frame instead
static bool pane_covered(void *data, const char *pane) {
	struct shell *shell = data;
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->docked && !top->console && !top->leaving && strcmp(top->pane, pane) == 0) return true;
	}
	return false;
}

// tell the handles where the pointer is; true while they show a cursor of their own
static bool handles_follow(struct shell *shell) {
	if (shell->handles == NULL) return false;
	struct wlr_scene_node *hit;
	struct toplevel *term = terminal_toplevel(shell);
	const struct dock_state *st = dock_get(shell->dock);
	bool on = term != NULL && shell->greeter == NULL && !shell->drawer.open && !shell->widgets.open && !shell->quick.open && !shell->launcher.open && !shell->hotspot.open && !shell->monitor.open &&
		!shell->slide_start &&
		!shell->slide_pending && toplevel_at(shell, ptr_x(shell), ptr_y(shell), &hit) == term;
	int gx = 0, gy = 0;
	if (term != NULL && st->valid) {
		struct wlr_box screen = screen_box(shell);
		dock_grid_origin(shell->dock, screen.width, terminal_height(shell), &gx, &gy);
		gx += screen.x;
		gy += screen.y + shell->term_y + (st->status_top ? st->rows - st->win_rows : 0) * st->cell_h;
	}
	// the floating panes' frames slide with the space (they are in it), so only a new layout
	// moves them; at rest the space is at 0,0, so its coordinates are the screen's
	pane_handles_frames(shell->handles, term != NULL && shell->greeter == NULL, gx, gy,
		term != NULL && term->frame_tree->node.parent == shell->live ? &term->frame_tree->node : NULL);
	const char *name = pane_handles_motion(shell->handles, on, ptr_x(shell), ptr_y(shell), gx, gy);
	if (name != NULL) {
		if (shell->handles_cursor == NULL || strcmp(name, shell->handles_cursor) != 0) {
			wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, name);
			shell->handles_cursor = name;
			shell->our_cursor = name;
			shell->cursor_ours = true;
		}
		return true;
	}
	if (shell->handles_cursor != NULL) {   // back to the client's: entered again, it sets its own
		shell->handles_cursor = NULL;
		shell->cursor_ours = false;
		wlr_seat_pointer_clear_focus(shell->seat);
	}
	return false;
}

// the guest under the pointer has its controls float in when the pointer nears its bar's end;
// the one it left lets them go. True when the pointer is over one of them.
static bool frames_follow(struct shell *shell) {
	struct wlr_scene_node *hit;
	struct toplevel *top = shell->greeter == NULL ?
		toplevel_at(shell, ptr_x(shell), ptr_y(shell), &hit) : NULL;
	if (top != NULL && top->frame == NULL) top = NULL;
	if (shell->hover_top != NULL && shell->hover_top != top) frame_hover(shell->hover_top->frame, -1e6, -1e6);
	shell->hover_top = top;
	if (top == NULL) return false;
	int fx, fy;
	wlr_scene_node_coords(&top->frame_tree->node, &fx, &fy);
	return frame_hover(top->frame, ptr_x(shell) - fx, ptr_y(shell) - fy);
}

static void pointer_crossed(struct shell *shell);

// ---- the hot spot's hot corner: the pointer rests in a corner of a screen ----
//
// A panel of 80% of the screen over a shadow (carbonian-hotspot: a tmux session of its own, its
// program in hotspot.conf). The pointer pushed into the corner (the lower left one by default) and
// held there a moment opens it, and does again to close it; a click outside closes it too. It acts
// once per visit: the pointer has to leave the corner before it can ask again. hotspot.conf
// (/etc/carbonian/, then ~/.config/carbonian/, which wins) says, one "key value" per line, in this
// order (when, what, how it looks; the program is for carbonian-hotspot):
//   corner bottom-left|bottom-right|top-left|top-right|none     dwell 280ms
//   program <a terminal app>
//   size 80% (of the screen, 50-100)                            glow on|off
// and "carbonian-ctl hotspot reload" reads it again. docs/configuration.md has the convention.
#define HOTCORNER_PX 3       // the corner: this many px from the two edges
#define HOTCORNER_MS 280     // the pointer rests there this long (the default)
#define HOTSPOT_SIZE 80      // the panel's share of the screen (the default)

#define CORNER_GLOW_R 55    // the glow's radius (px)
#define CORNER_GLOW_NEAR 85 // it starts to show when the pointer is this near the corner (px)

static void corner_glow_drop(struct shell *shell) {   // (the palette or the corner changed: drawn again at the next use)
	if (shell->corner_glow != NULL) canvas_destroy(shell->corner_glow);
	shell->corner_glow = NULL;
}

// a duration: "280ms", "0.3s" or a bare number of ms; -1 when it is not one
static int conf_duration_ms(const char *v) {
	char *end;
	double n = strtod(v, &end);
	if (end == v || n < 0) return -1;
	if (strcmp(end, "s") == 0) return (int)(n * 1000);
	if (*end == 0 || strcmp(end, "ms") == 0) return (int)n;
	return -1;
}

static void hotspot_conf_read(struct shell *shell, const char *path) {
	FILE *f = fopen(path, "r");
	if (f == NULL) return;
	char line[256], key[32], val[64];
	while (fgets(line, sizeof line, f)) {
		char *eq = strchr(line, '=');   // "key=value" is read as "key value"
		if (eq != NULL && strchr(line, ' ') == NULL) *eq = ' ';
		if (sscanf(line, " %31s %63s", key, val) != 2 || key[0] == '#') continue;
		if (strcmp(key, "corner") == 0) {
			if (strcmp(val, "bottom-left") == 0) shell->hotcorner_corner = 0;
			else if (strcmp(val, "bottom-right") == 0) shell->hotcorner_corner = 1;
			else if (strcmp(val, "top-left") == 0) shell->hotcorner_corner = 2;
			else if (strcmp(val, "top-right") == 0) shell->hotcorner_corner = 3;
			else if (strcmp(val, "none") == 0 || strcmp(val, "off") == 0) shell->hotcorner_corner = -1;
		} else if (strcmp(key, "dwell") == 0) {
			int ms = conf_duration_ms(val);
			if (ms >= 100 && ms <= 3000) shell->hotcorner_ms = ms;
		} else if (strcmp(key, "glow") == 0) {
			shell->corner_glow_off = strcmp(val, "off") == 0;
		} else if (strcmp(key, "size") == 0) {
			int pct = atoi(val);   // "80%" or "80"
			if (pct >= 50 && pct <= 100) shell->hotspot_size_pct = pct;
		}
	}
	fclose(f);
}

// the defaults, then /etc/carbonian/hotspot.conf, then the user's
static void hotspot_conf_load(struct shell *shell) {
	shell->hotcorner_corner = 0;
	shell->hotcorner_ms = HOTCORNER_MS;
	shell->corner_glow_off = false;
	shell->hotspot_size_pct = HOTSPOT_SIZE;
	hotspot_conf_read(shell, "/etc/carbonian/hotspot.conf");
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char path[512] = "";
	if (xdg && xdg[0]) snprintf(path, sizeof path, "%s/carbonian/hotspot.conf", xdg);
	else if (home) snprintf(path, sizeof path, "%s/.config/carbonian/hotspot.conf", home);
	if (path[0]) hotspot_conf_read(shell, path);
	corner_glow_drop(shell);
}

// where the corner is on a screen (b), and which way the glow's quarter disc opens
static void corner_point(struct shell *shell, struct wlr_box b, int *cx, int *cy) {
	int c = shell->hotcorner_corner;
	*cx = (c == 1 || c == 3) ? b.x + b.width : b.x;
	*cy = (c == 0 || c == 1) ? b.y + b.height : b.y;
}

static struct canvas *corner_glow_get(struct shell *shell) {
	if (shell->corner_glow != NULL) return shell->corner_glow;
	struct canvas *c = canvas_create(shell->above, CORNER_GLOW_R, CORNER_GLOW_R);
	if (c == NULL) return NULL;
	float acc[4];
	palette_rgba(PAL_ACCENT, acc);
	canvas_clear(c);
	int corner = shell->hotcorner_corner;
	double px = (corner == 1 || corner == 3) ? CORNER_GLOW_R : 0, py = (corner == 0 || corner == 1) ? CORNER_GLOW_R : 0;
	for (int y = 0; y < CORNER_GLOW_R; y++) {
		for (int x = 0; x < CORNER_GLOW_R; x++) {
			// distance from the screen's corner (the canvas' own corner), 0..1 over the radius
			double d = hypot(x + 0.5 - px, y + 0.5 - py) / CORNER_GLOW_R;
			if (d >= 1) continue;
			double a = 0.6 * (1 - d) * (1 - d);   // soft: quadratic falloff
			uint32_t A = (uint32_t)(a * 255), R = (uint32_t)(acc[0] * a * 255), G = (uint32_t)(acc[1] * a * 255),
				B = (uint32_t)(acc[2] * a * 255);
			c->data[y * (c->stride / 4) + x] = (A << 24) | (R << 16) | (G << 8) | B;   // premultiplied
		}
	}
	canvas_commit(c);
	canvas_set_opacity(c, 0);
	shell->corner_glow = c;
	return c;
}

// the glow follows the pointer's distance to the corner of the screen it is on
static void corner_glow_update(struct shell *shell, struct wlr_output *wo, struct wlr_box b) {
	if (shell->corner_glow_off || shell->hotcorner_corner < 0) {
		if (shell->corner_glow != NULL) canvas_set_opacity(shell->corner_glow, 0);
		return;
	}
	int cx, cy;
	corner_point(shell, b, &cx, &cy);
	double d = hypot(ptr_x(shell) - cx, ptr_y(shell) - cy);
	float o = d >= CORNER_GLOW_NEAR || wo == NULL ? 0 : (float)(1 - d / CORNER_GLOW_NEAR);
	if (shell->hotcorner_in) o = 1;
	if (o <= 0 && shell->corner_glow == NULL) return;
	struct canvas *c = corner_glow_get(shell);
	if (c == NULL) return;
	bool right = shell->hotcorner_corner == 1 || shell->hotcorner_corner == 3;
	bool bottom = shell->hotcorner_corner == 0 || shell->hotcorner_corner == 1;
	canvas_set_position(c, right ? b.x + b.width - CORNER_GLOW_R : b.x, bottom ? b.y + b.height - CORNER_GLOW_R : b.y);
	canvas_set_opacity(c, o * o);   // gentle at first, quicker near the corner
	if (o > 0) wlr_scene_node_raise_to_top(&c->node->node);
}

static int hotcorner_fire(void *data) {
	struct shell *shell = data;
	if (!shell->hotcorner_in) return 0;
	if (shell->greeter != NULL || shell->dock == NULL || shell->locked) return 0;
	sheet_set(&shell->hotspot, !shell->hotspot.open);
	return 0;
}

static void hotcorner_check(struct shell *shell) {
	bool in = false;
	struct wlr_output *wo = NULL;
	struct wlr_box b = {0};
	if (shell->greeter == NULL && !shell->greeter_mode && shell->dock != NULL && !shell->locked) {
		wo = wlr_output_layout_output_at(shell->output_layout, ptr_x(shell), ptr_y(shell));
		if (wo != NULL) {
			wlr_output_layout_get_box(shell->output_layout, wo, &b);
			int c = shell->hotcorner_corner;
			bool left = ptr_x(shell) < b.x + HOTCORNER_PX, right = ptr_x(shell) >= b.x + b.width - HOTCORNER_PX;
			bool top = ptr_y(shell) < b.y + HOTCORNER_PX, bottom = ptr_y(shell) >= b.y + b.height - HOTCORNER_PX;
			in = (c == 0 && left && bottom) || (c == 1 && right && bottom) || (c == 2 && left && top) || (c == 3 && right && top);
		}
	}
	if (in != shell->hotcorner_in) {
		shell->hotcorner_in = in;
		if (shell->hotcorner_timer == NULL) {
			shell->hotcorner_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), hotcorner_fire, shell);
		}
		wl_event_source_timer_update(shell->hotcorner_timer, in ? shell->hotcorner_ms : 0);
	}
	corner_glow_update(shell, wo, b);
}

// the widgets' grip: a pill at the bottom middle of the open panel; the pointer's reach is wider than it looks
#define GRIP_W 72
#define GRIP_H 6
#define GRIP_REACH_X 110
#define GRIP_REACH_Y 44
#define GRIP_STRIP 16   // the strip under the widgets' content that holds the pill (px)
static bool grip_hit(struct shell *shell, double x, double y) {
	if (!shell->widgets.open || shell->widgets.start || shell->widgets_grip == NULL) return false;
	struct wlr_box sc = output_box(shell, shell->panel_screen);
	double cx = sc.x + sc.width / 2.0, bottom = sc.y + sc.height;
	return fabs(x - cx) <= GRIP_REACH_X && y >= bottom - GRIP_REACH_Y && y <= bottom;
}

static void process_cursor_motion(struct shell *shell, uint32_t time) {
	if (shell->grip_press && shell->grip_y0 - ptr_y(shell) > 40) {   // pulled up: put the widgets away
		shell->grip_press = false;
		sheet_set(&shell->widgets, false);
	}
	hotcorner_check(shell);
	if (shell->shot_selecting) {
		if (shell->shot_tree != NULL) shot_place(shell);
		return;
	}
	if (shell->locked) {
		double sx, sy;
		struct wlr_scene_node *node = wlr_scene_node_at(&shell->scene->tree.node, ptr_x(shell), ptr_y(shell), &sx, &sy);
		struct wlr_scene_surface *ss = node != NULL && node->type == WLR_SCENE_NODE_BUFFER ?
			wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node)) : NULL;
		if (ss != NULL && shell->lock_tree != NULL && node_in_tree(node, shell->lock_tree)) {
			wlr_seat_pointer_notify_enter(shell->seat, ss->surface, sx, sy);
			wlr_seat_pointer_notify_motion(shell->seat, time, sx, sy);
		} else {
			wlr_seat_pointer_clear_focus(shell->seat);
			wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, "default");
		}
		return;
	}
	struct output *over = output_at(shell, ptr_x(shell), ptr_y(shell));
	if (over != shell->pointer_screen && wlr_output_layout_output_at(shell->output_layout,
			ptr_x(shell), ptr_y(shell)) != NULL) {
		shell->pointer_screen = over;
		pointer_crossed(shell);
	}
	if (overview_up(shell)) {   // the overview is over everything: no client sees the pointer
		if (shell->ov_press >= 0) {   // a space held: dragged past a neighbour, they trade places
			double dx = ptr_x(shell) - shell->ov_px, dy = ptr_y(shell) - shell->ov_py;
			if (dx * dx + dy * dy > 64) shell->ov_drag = true;
			if (shell->ov_drag) {
				int at = overview_at(shell->overview, ptr_x(shell), ptr_y(shell));
				int cur = overview_choice(shell->overview);
				if (at >= 0 && cur >= 0 && at != cur) overview_reorder(shell, at < cur ? -1 : 1);
			}
		} else {
			overview_hover(shell->overview, ptr_x(shell), ptr_y(shell));
		}
		if (shell->seat->pointer_state.focused_surface != NULL) wlr_seat_pointer_clear_focus(shell->seat);
		if (!shell->cursor_ours || shell->our_cursor != (const char *)"default") {
			wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, "default");
			shell->cursor_ours = true;
			shell->our_cursor = "default";
		}
		return;
	}
	handles_follow(shell);
	bool on_control = frames_follow(shell);
	double sx, sy;
	struct wlr_surface *surface = NULL;
	struct wlr_scene_node *node = wlr_scene_node_at(
		&shell->scene->tree.node, ptr_x(shell), ptr_y(shell), &sx, &sy);
	if (node != NULL && node->type == WLR_SCENE_NODE_BUFFER) {
		struct wlr_scene_surface *scene_surface =
			wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(node));
		if (scene_surface != NULL) {
			surface = scene_surface->surface;
		}
	}
	if (surface == NULL) {
		// set the image only when it changes: each set is a display commit (costly on some
		// drivers, VMware's among them: the pointer lagged). The login screen is keyboard only:
		// no pointer at all there.
		const char *want = on_control ? "pointer" : "default";
		if (!shell->cursor_ours || (!shell->greeter_mode && want != shell->our_cursor)) {
			if (shell->greeter_mode) {
				wlr_cursor_unset_image(shell->cursor);
			} else {
				wlr_cursor_set_xcursor(shell->cursor, shell->cursor_mgr, want);
			}
			shell->cursor_ours = true;
			shell->our_cursor = want;
		}
		if (shell->seat->pointer_state.focused_surface != NULL) {
			wlr_seat_pointer_clear_focus(shell->seat);
		}
		return;
	}
	wlr_seat_pointer_notify_enter(shell->seat, surface, sx, sy);
	wlr_seat_pointer_notify_motion(shell->seat, time, sx, sy);
}

static void cursor_motion(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	idle_activity(shell);
	wlr_relative_pointer_manager_v1_send_relative_motion(shell->relative_pointer, shell->seat,
		(uint64_t)event->time_msec * 1000, event->delta_x, event->delta_y,
		event->unaccel_dx, event->unaccel_dy);
	double dx = event->delta_x, dy = event->delta_y;
	struct wlr_pointer_constraint_v1 *c = shell->constraint;
	if (c != NULL && shell->seat->pointer_state.focused_surface == c->surface) {
		if (c->type == WLR_POINTER_CONSTRAINT_V1_LOCKED) return;   // only the relative motion goes out
		double sx = shell->seat->pointer_state.sx, sy = shell->seat->pointer_state.sy, nx, ny;
		if (!wlr_region_confine(&c->region, sx, sy, sx + dx, sy + dy, &nx, &ny)) return;
		dx = nx - sx;
		dy = ny - sy;
	}
	wlr_cursor_move(shell->cursor, &event->pointer->base, dx, dy);
	process_cursor_motion(shell, event->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	idle_activity(shell);
	wlr_cursor_warp_absolute(shell->cursor, &event->pointer->base, event->x, event->y);
	process_cursor_motion(shell, event->time_msec);
}

static bool is_touchpad(struct wlr_input_device *device) {
	return wlr_input_device_is_libinput(device) &&
		libinput_device_config_tap_get_finger_count(wlr_libinput_get_device_handle(device)) > 0;
}

static void cursor_button(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_button);
	struct wlr_pointer_button_event *event = data;
	idle_activity(shell);
	if (shell->shot_selecting) {
		if (event->button == 0x111 /* BTN_RIGHT */) {
			if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) shot_end(shell, NULL);
		} else if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			shell->shot_dragging = true;
			shell->shot_x0 = ptr_x(shell);
			shell->shot_y0 = ptr_y(shell);
			shot_place(shell);
		} else if (shell->shot_dragging) {
			struct wlr_box b = {
				.x = (int)fmin(shell->shot_x0, ptr_x(shell)), .y = (int)fmin(shell->shot_y0, ptr_y(shell)),
				.width = (int)fabs(ptr_x(shell) - shell->shot_x0), .height = (int)fabs(ptr_y(shell) - shell->shot_y0),
			};
			if (b.width < 4 || b.height < 4) {   // a click: the screen it was on
				struct output *o = output_at(shell, ptr_x(shell), ptr_y(shell));
				if (o != NULL) shot_screen_at(shell, o);
				else shot_end(shell, NULL);
			} else {
				shot_end(shell, &b);
			}
		}
		return;
	}
	if (shell->locked) {
		wlr_seat_pointer_notify_button(shell->seat, event->time_msec, event->button, event->state);
		return;
	}
	// three fingers tapped on the touchpad (libinput's middle button): the drawer
	if (event->button == 0x112 /* BTN_MIDDLE */ && shell->greeter == NULL && shell->dock != NULL &&
			is_touchpad(&event->pointer->base)) {
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			shell->tap3 = true;
			sheet_set(&shell->drawer, !shell->drawer.open);
			return;
		}
		if (shell->tap3) {
			shell->tap3 = false;
			return;
		}
	}
	if (shell->greeter == NULL && event->button == 0x110 /* BTN_LEFT */) {   // the widgets' grip: a click or a pull up
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED && grip_hit(shell, ptr_x(shell), ptr_y(shell))) {
			shell->grip_press = true;
			shell->grip_y0 = ptr_y(shell);
			return;
		}
		if (event->state == WL_POINTER_BUTTON_STATE_RELEASED && shell->grip_press) {
			shell->grip_press = false;
			sheet_set(&shell->widgets, false);
			return;
		}
	}
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED && toast_click(shell, ptr_x(shell), ptr_y(shell))) return;
	if (overview_up(shell)) {   // a picture: go there on release (dragged: reorder); anywhere else: back
		if (event->state == WL_POINTER_BUTTON_STATE_PRESSED) {
			int at = overview_at(shell->overview, ptr_x(shell), ptr_y(shell));
			if (at == -1) overview_close(shell);
			else if (at >= 0) {
				shell->ov_press = at;
				shell->ov_px = ptr_x(shell);
				shell->ov_py = ptr_y(shell);
				shell->ov_drag = false;
			} else overview_go(shell, at);
		} else if (shell->ov_press >= 0) {
			bool dragged = shell->ov_drag;
			shell->ov_press = -1;
			shell->ov_drag = false;
			if (!dragged) overview_go(shell, overview_at(shell->overview, ptr_x(shell), ptr_y(shell)));
		}
		return;
	}
	if (event->state == WL_POINTER_BUTTON_STATE_PRESSED && shell->greeter == NULL) {
		struct wlr_scene_node *hit;
		struct toplevel *toplevel = toplevel_at(shell, ptr_x(shell), ptr_y(shell), &hit);
		struct sheet *open = shell->drawer.open ? &shell->drawer : shell->widgets.open ? &shell->widgets :
			shell->quick.open ? &shell->quick : shell->launcher.open ? &shell->launcher :
			shell->hotspot.open ? &shell->hotspot : shell->monitor.open ? &shell->monitor : NULL;
		if (open != NULL && (toplevel == NULL || toplevel->sheet != open)) {   // a click outside closes it
			sheet_set(open, false);
			return;
		}
		if (shell->handles != NULL && pane_handles_press(shell->handles)) return;
		if (toplevel != NULL && toplevel->console) {   // only its handle shows: back to the app
			set_console(toplevel, false);
			return;
		}
		if (toplevel != NULL) {
			focus_toplevel(toplevel);
			if (toplevel->docked) dock_command(toplevel->shell->dock, "select-pane", "-t", toplevel->pane, NULL);
			bool on_surface = hit != NULL && hit->type == WLR_SCENE_NODE_BUFFER &&
				wlr_scene_surface_try_from_buffer(wlr_scene_buffer_from_node(hit)) != NULL;
			if (toplevel->frame != NULL && !on_surface) {
				int fx, fy;
				wlr_scene_node_coords(&toplevel->frame_tree->node, &fx, &fy);
				switch (frame_part_at(toplevel->frame, ptr_x(shell) - fx, ptr_y(shell) - fy)) {
				case FRAME_CLOSE:
					wlr_xdg_toplevel_send_close(toplevel->xdg_toplevel);
					return;
				case FRAME_MAXIMIZE:
					toggle_maximize(toplevel);
					return;
				case FRAME_FLOAT:
					dock_toggle_float(toplevel);
					return;
				case FRAME_SPACE:
					dock_toggle_space(toplevel);
					return;
				case FRAME_CONSOLE:
					set_console(toplevel, true);
					return;
				case FRAME_TITLE:
				case FRAME_NONE:
					return;   // the frame is ours: nothing for the client
				}
			}
		}
	}
	if (event->state == WL_POINTER_BUTTON_STATE_RELEASED && shell->handles != NULL &&
			pane_handles_release(shell->handles)) {
		return;
	}
	wlr_seat_pointer_notify_button(shell->seat, event->time_msec, event->button, event->state);
}

static void cursor_axis(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	idle_activity(shell);
	wlr_seat_pointer_notify_axis(shell->seat, event->time_msec, event->orientation,
		event->delta, event->delta_discrete, event->source, event->relative_direction);
}

static void cursor_frame(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, cursor_frame);
	wlr_seat_pointer_notify_frame(shell->seat);
}

// ---- the overview ----

// A space not on screen, live: tmux has its panes' text (capture-pane), the compositor draws it
// into a grid the window's size, small, with the docked guests' last frames where their panes are.
static struct text_grid *preview_grid(struct shell *shell, int space, bool fresh) {
	for (int i = 0; i < shell->npreviews; i++) {
		if (shell->previews[i].space != space) continue;
		if (fresh && shell->previews[i].grid) text_grid_clear(shell->previews[i].grid);
		return shell->previews[i].grid;
	}
	return NULL;
}

static void preview_draw(struct shell *shell, int k) {
	const struct dock_state *st = dock_get(shell->dock);
	struct text_grid *g = shell->previews[k].grid;
	if (shell->preview_font == NULL) shell->preview_font = text_font_create("JetBrains Mono", 9);
	int cw = text_font_cell_width(shell->preview_font), ch = text_font_cell_height(shell->preview_font);
	int w = g->cols * cw, h = g->rows * ch;
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
	const uint32_t *palette = pal.ansi;
	pixman_color_t bg = {
		.red = ((palette[0] >> 16) & 0xff) * 257, .green = ((palette[0] >> 8) & 0xff) * 257,
		.blue = (palette[0] & 0xff) * 257, .alpha = 0xffff,
	};
	pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &bg, 1, &(pixman_rectangle16_t){0, 0, w, h});
	text_render(g, shell->preview_font, palette, img, 0, 0, 0, 0, g->rows - 1, g->cols - 1, 1);
	// the guests docked in its panes: their last frame, over the pane
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->docked || top->console) continue;
		const struct dock_pane *p = dock_pane_by_id(shell->dock, top->pane);
		if (p == NULL || p->window_index != shell->previews[k].space) continue;
		struct wlr_texture *gt = wlr_surface_get_texture(top->xdg_toplevel->base->surface);
		int pw = p->width * cw, ph = p->height * ch;
		pixman_image_t *gs = gt == NULL ? NULL :
			gpu_thumb(shell, (int)gt->width, (int)gt->height, &(struct thumb_part){gt, 0, 0}, 1, pw, ph);
		if (gs != NULL) {
			pixman_image_composite32(PIXMAN_OP_SRC, gs, NULL, img, 0, 0, 0, 0, p->left * cw, p->top * ch, pw, ph);
			pixman_image_unref(gs);
			continue;
		}
		pixman_image_t *gi = texture_image(gt);
		if (gi == NULL) continue;
		pixman_transform_t t;
		pixman_transform_init_scale(&t, pixman_double_to_fixed((double)pixman_image_get_width(gi) / pw),
			pixman_double_to_fixed((double)pixman_image_get_height(gi) / ph));
		pixman_image_set_transform(gi, &t);
		pixman_image_set_filter(gi, PIXMAN_FILTER_GOOD, NULL, 0);
		pixman_image_composite32(PIXMAN_OP_SRC, gi, NULL, img, 0, 0, 0, 0, p->left * cw, p->top * ch, pw, ph);
		pixman_image_unref(gi);
	}
	(void)st;
	pixman_image_t *small = scaled_image(img, OVERVIEW_THUMB_W);
	overview_keep(shell->overview, shell->previews[k].space, image_buffer(small));
	pixman_image_unref(small);
	pixman_image_unref(img);
	overview_refresh(shell->overview);
}

static void preview_captured(void *data, const char *pane_id, const char *text) {
	struct shell *shell = data;
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return;
	const struct dock_pane *p = dock_pane_by_id(shell->dock, pane_id);
	if (p == NULL) return;
	for (int k = 0; k < shell->npreviews; k++) {
		if (shell->previews[k].space != p->window_index) continue;
		struct text_grid *g = shell->previews[k].grid;
		int row = 0;
		for (const char *line = text; *line && row < p->height; row++) {
			const char *end = strchr(line, '\n');
			size_t len = end ? (size_t)(end - line) : strlen(line);
			text_grid_move(g, p->top + row, p->left);
			text_grid_style(g, TEXT_DEFAULT, TEXT_DEFAULT, false);
			text_grid_feed(g, line, len);
			line = end ? end + 1 : line + len;
		}
		if (--shell->previews[k].waiting <= 0) preview_draw(shell, k);
		return;
	}
}

// ask tmux for the text of every pane of every space not on screen; the current one is a
// picture of the screen itself
static void previews_ask(struct shell *shell) {
	const struct dock_state *st = dock_get(shell->dock);
	if (!st->valid) return;
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (p->window_active || p->floating) continue;
		int k = -1;
		for (int j = 0; j < shell->npreviews; j++) {
			if (shell->previews[j].space == p->window_index) k = j;
		}
		if (k < 0) {
			if (shell->npreviews == 16) continue;
			k = shell->npreviews++;
			shell->previews[k].space = p->window_index;
			shell->previews[k].grid = NULL;
		}
		struct text_grid *g = shell->previews[k].grid;
		if (g == NULL || g->cols != st->cols || g->rows != st->win_rows) {
			if (g) text_grid_destroy(g);
			shell->previews[k].grid = text_grid_create(st->cols, st->win_rows);
		}
		shell->previews[k].waiting = 0;
	}
	for (int k = 0; k < shell->npreviews; k++) {
		if (shell->previews[k].grid) text_grid_clear(shell->previews[k].grid);
	}
	for (int i = 0; i < st->npanes; i++) {
		const struct dock_pane *p = &st->panes[i];
		if (p->window_active || p->floating) continue;
		for (int k = 0; k < shell->npreviews; k++) {
			if (shell->previews[k].space == p->window_index) {
				shell->previews[k].waiting++;
				dock_capture(shell->dock, p->id);
			}
		}
	}
	(void)preview_grid;
}

static int overview_tick(void *data) {
	struct shell *shell = data;
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return 0;
	const struct dock_state *st = dock_get(shell->dock);
	int active = -1;
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
	}
	if (active >= 0) overview_keep(shell->overview, active, space_picture(shell));
	previews_ask(shell);
	overview_refresh(shell->overview);
	wl_event_source_timer_update(shell->overview_timer, 1000);
	return 0;
}

static void overview_open(struct shell *shell) {
	if (shell->dock == NULL || shell->greeter != NULL || shell->slide_pending || shell->slide_start) return;
	if (shell->overview == NULL) {
		shell->overview = overview_create(wl_display_get_event_loop(shell->display), shell->above, shell->frame_font);
	}
	overview_on_hidden(shell->overview, overview_hidden, shell);
	shell->ov_press = -1;
	shell->ov_drag = false;
	if (shell->drawer.open) sheet_set(&shell->drawer, false);
	if (shell->widgets.open) sheet_set(&shell->widgets, false);
	if (shell->quick.open) sheet_set(&shell->quick, false);
	if (shell->launcher.open) sheet_set(&shell->launcher, false);
	if (shell->hotspot.open) sheet_set(&shell->hotspot, false);
	if (shell->monitor.open) sheet_set(&shell->monitor, false);
	const struct dock_state *st = dock_get(shell->dock);
	int spaces[DOCK_MAX_PANES], n = 0, active = -1;
	for (int i = 0; i < st->npanes; i++) {
		int w = st->panes[i].window_index;
		bool seen = false;
		for (int j = 0; j < n; j++) seen |= spaces[j] == w;
		if (!seen) spaces[n++] = w;
		if (st->panes[i].window_active) active = w;
	}
	for (int i = 1; i < n; i++) {   // in order, as the dots show them
		for (int j = i; j > 0 && spaces[j - 1] > spaces[j]; j--) {
			int t = spaces[j];
			spaces[j] = spaces[j - 1];
			spaces[j - 1] = t;
		}
	}
	if (active >= 0) overview_keep(shell->overview, active, space_picture(shell));
	struct wlr_buffer *widgets = shell->widgets_picture;
	wlr_seat_pointer_clear_focus(shell->seat);
	overview_show(shell->overview, screen_box(shell), spaces, n, active, widgets, shell->hotspot_picture, shell->monitor_picture);
	struct overview_item items[DOCK_MAX_PANES];
	int ni = 0;
	for (int i = 0; i < st->npanes && ni < DOCK_MAX_PANES; i++) {
		const struct dock_pane *p = &st->panes[i];
		struct overview_item *it = &items[ni++];
		it->space = p->window_index;
		snprintf(it->pane, sizeof it->pane, "%s", p->id);
		snprintf(it->command, sizeof it->command, "%s", p->command);
		snprintf(it->title, sizeof it->title, "%s", p->title);
		snprintf(it->window_name, sizeof it->window_name, "%s", p->window_name);
	}
	overview_items(shell->overview, items, ni);
	if (shell->overview_timer == NULL) {
		shell->overview_timer = wl_event_loop_add_timer(wl_display_get_event_loop(shell->display), overview_tick, shell);
		dock_on_capture(shell->dock, preview_captured);
	}
	previews_ask(shell);
	wl_event_source_timer_update(shell->overview_timer, 1000);
}

static void overview_close(struct shell *shell) {
	if (shell->overview == NULL || !overview_is_open(shell->overview)) return;
	overview_hide(shell->overview);
	struct toplevel *term = terminal_toplevel(shell);
	if (term != NULL) focus_toplevel(term);
	if (shell->dock) dock_refresh(shell->dock);   // the keyboard follows tmux again
}

// the overview has faded out: the pointer is over the space again (a click there, unmoved, is
// the client's; while it faded it was over the overview)
static void overview_hidden(void *data) {
	struct shell *shell = data;
	process_cursor_motion(shell, (uint32_t)now_ms());
}

// go where the overview says: a space, or a panel (the widgets, the hot spot, the monitor)
static void overview_go(struct shell *shell, int choice) {
	const struct overview_item *found = overview_searching(shell->overview) ? overview_found(shell->overview) : NULL;
	if (found != NULL && choice == found->space) {   // a program found by name: its space, its pane
		char target[16], pane[16];
		snprintf(target, sizeof target, ":%d", found->space);
		snprintf(pane, sizeof pane, "%s", found->pane);
		overview_close(shell);
		dock_command(shell->dock, "select-window", "-t", target, ";", "select-pane", "-t", pane, NULL);
		return;
	}
	overview_close(shell);
	if (choice == OVERVIEW_WIDGETS) {
		sheet_set(&shell->widgets, true);
	} else if (choice == OVERVIEW_HOTSPOT) {
		sheet_set(&shell->hotspot, true);
	} else if (choice == OVERVIEW_MONITOR) {
		sheet_set(&shell->monitor, true);
	} else if (choice >= 0) {
		char target[16];
		snprintf(target, sizeof target, ":%d", choice);
		dock_command(shell->dock, "select-window", "-t", target, NULL);
	}
}

// the chosen space trades places with its neighbour, in tmux too
static void overview_reorder(struct shell *shell, int dx) {
	int sw = overview_swap(shell->overview, dx);
	if (sw < 0) return;
	char a[16], b[16];
	snprintf(a, sizeof a, ":%d", sw / 1000);
	snprintf(b, sizeof b, ":%d", sw % 1000);
	dock_command(shell->dock, "swap-window", "-d", "-s", a, "-t", b, NULL);
}

static bool overview_up(struct shell *shell) {
	return shell->overview != NULL && overview_is_open(shell->overview);
}

// ---- touchpad gestures ----
//
// Three fingers sideways move between spaces, the way the trackpad does it on a Mac: the space
// follows the fingers, and past an eighth of the screen (or flicked) the next one slides in;
// short of that, it springs back. Where there is no space that way it only gives a little. Every
// other gesture (two fingers, a pinch, four fingers, a hold) is the client's, through
// pointer-gestures. The space switch itself is tmux's: select-window, then the usual slide.

#define SWIPE_SCALE 1.6            // px of travel per px of finger movement
#define SWIPE_COMMIT 0.12          // of the screen's width
#define SWIPE_SMOOTH_MS 45.0       // time constant of the low-pass on a dragged space (ms)
#define SWIPE_BACK_MS 220
#define SWIPE_NEW_REACH 0.30       // past the last space the space gives this far (of the width)...
#define SWIPE_NEW_ARM 0.12         // ...and from here on, letting go makes a new one

static int space_neighbour(struct shell *shell, int dir) {
	// the window index next to the one on screen, that way, or -1 (no wrap: an edge is an edge)
	if (shell->dock == NULL) return -1;
	const struct dock_state *st = dock_get(shell->dock);
	int active = -1, best = -1;
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
	}
	if (active < 0) return -1;
	for (int i = 0; i < st->npanes; i++) {
		int w = st->panes[i].window_index;
		if (dir > 0 && w > active && (best < 0 || w < best)) best = w;
		if (dir < 0 && w < active && (best < 0 || w > best)) best = w;
	}
	return best;
}

static bool shell_gestures_ready(struct shell *shell) {
	return shell->greeter == NULL && shell->dock != NULL && !shell->drawer.open && !shell->quick.open &&
		!shell->launcher.open && !shell->hotspot.open && !shell->monitor.open &&
		!shell->slide_pending && !shell->slide_start && terminal_toplevel(shell) != NULL;
}

static bool status_row(struct shell *shell, const struct dock_state *st, int *y);
static bool band_copy(struct canvas *c, struct wlr_texture *tex, int y);

// The fingers move the space: the status line stays where it is, as it does in a slide
// (status_hold): its row, copied from the terminal, held still over the moving space.
static void swipe_status_hold(struct shell *shell) {
	if (shell->status != NULL || shell->dock == NULL) return;
	const struct dock_state *st = dock_get(shell->dock);
	struct toplevel *term = terminal_toplevel(shell);
	int y;
	if (term == NULL || !status_row(shell, st, &y)) return;
	struct wlr_texture *tex = wlr_surface_get_texture(term->xdg_toplevel->base->surface);
	if (tex == NULL) return;
	int tx, ty;
	wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
	tx -= shell->live->node.x;
	ty -= shell->live->node.y;
	int w = (int)tex->width, h = (int)tex->height, row = y - ty;
	int b0 = st->status_top ? 0 : row, b1 = st->status_top ? row + st->cell_h : h;
	if (b0 < 0 || b1 > h || b1 <= b0) return;
	shell->status = canvas_create(shell->above, w, b1 - b0);
	shell->status_row_y = b0;
	shell->status_seen = shell->term_commits;
	canvas_set_position(shell->status, tx, ty + b0);
	if (!band_copy(shell->status, tex, b0)) {
		canvas_destroy(shell->status);
		shell->status = NULL;
	}
}

// Past the last space the fingers find a new one: "new space" shows in the gap they open, faint,
// then in the accent once letting go would make it (tmux new-window, then the usual slide).
static void swipe_new_hide(struct shell *shell) {
	if (shell->swipe_new != NULL) canvas_destroy(shell->swipe_new);
	shell->swipe_new = NULL;
	shell->swipe_new_armed = false;
}

static void swipe_new_show(struct shell *shell, double gap) {
	struct wlr_box box = screen_box(shell);
	if (shell->frame_font == NULL || gap < 8) {
		swipe_new_hide(shell);
		return;
	}
	bool armed = gap >= box.width * SWIPE_NEW_ARM;
	const char *label = "+ new space";
	int cols = (int)strlen(label) + 4;
	int cw = text_font_cell_width(shell->frame_font), ch = text_font_cell_height(shell->frame_font);
	int w = cols * cw, h = ch * 2;
	if (shell->swipe_new == NULL || armed != shell->swipe_new_armed) {
		if (shell->swipe_new == NULL) shell->swipe_new = canvas_create(shell->above, w, h);
		if (shell->swipe_new == NULL) return;
		canvas_clear(shell->swipe_new);
		const uint32_t *palette = pal.ansi;
		if (armed) {
			controls_capsule(shell->swipe_new->image, false, PAL_ACCENT, 0, 0, w, h);
		} else {
			uint32_t bg = palette[0];
			pixman_color_t c = {.red = (uint16_t)(((bg >> 16) & 0xff) * 257), .green = (uint16_t)(((bg >> 8) & 0xff) * 257),
				.blue = (uint16_t)((bg & 0xff) * 257), .alpha = 0xffff};
			pixman_image_fill_rectangles(PIXMAN_OP_SRC, shell->swipe_new->image, &c, 1,
				&(pixman_rectangle16_t){0, 0, (uint16_t)w, (uint16_t)h});
		}
		struct text_grid *g = text_grid_create(cols, 1);
		text_grid_style(g, armed ? 0 : TEXT_DEFAULT, TEXT_DEFAULT, armed);
		text_grid_move(g, 0, 2);
		text_grid_puts(g, label);
		text_render(g, shell->frame_font, palette, shell->swipe_new->image, 0, ch / 2, 0, 0, 0, cols - 1, 1);
		text_grid_destroy(g);
		canvas_commit(shell->swipe_new);
		shell->swipe_new_armed = armed;
	}
	// in the middle of the gap, at half the screen's height; it fades in as the gap opens
	canvas_set_position(shell->swipe_new, box.x + box.width - (int)lround(gap / 2) - w / 2, box.y + box.height / 2 - h / 2);
	float o = (float)(gap / (box.width * SWIPE_NEW_ARM));
	canvas_set_opacity(shell->swipe_new, armed ? 1 : o * 0.8f);
}

// The next space comes in behind the one the fingers drag: the picture kept of it when it was last left
// (what the overview shows), at the edge the dragged space uncovers. Gone when the slide takes over.
static void swipe_peek_hide(struct shell *shell) {
	if (shell->swipe_peek != NULL) wlr_scene_node_destroy(&shell->swipe_peek->node);
	shell->swipe_peek = NULL;
}

static void swipe_peek_show(struct shell *shell, int to, int dir) {
	struct toplevel *term = terminal_toplevel(shell);
	struct wlr_buffer *pic = shell->overview != NULL && to >= 0 ? overview_picture(shell->overview, to) : NULL;
	if (pic == NULL || term == NULL) {
		swipe_peek_hide(shell);
		return;
	}
	struct wlr_box box = screen_box(shell);
	if (shell->swipe_peek == NULL) {
		shell->swipe_peek = wlr_scene_buffer_create(&shell->scene->tree, pic);
		wlr_scene_node_place_below(&shell->swipe_peek->node, &shell->live->node);
	} else {
		wlr_scene_buffer_set_buffer(shell->swipe_peek, pic);
	}
	shell->swipe_peek_dir = dir;
	wlr_scene_buffer_set_dest_size(shell->swipe_peek, box.width, terminal_height(shell));
	wlr_scene_node_set_position(&shell->swipe_peek->node, box.x + shell->live->node.x + dir * box.width,
		box.y + shell->term_y);
}

static int swipe_back_tick(void *data) {
	struct shell *shell = data;
	float t = anim_t(now_ms() - shell->swipe_back_start, SWIPE_BACK_MS);
	if (t > 1) t = 1;
	float e = 1 - (1 - t) * (1 - t) * (1 - t);   // ease out
	if (!shell->slide_pending && !shell->slide_start) {
		wlr_scene_node_set_position(&shell->live->node, (int)lroundf(shell->swipe_back_from * (1 - e)), 0);
		if (shell->swipe_peek != NULL) {
			wlr_scene_node_set_position(&shell->swipe_peek->node, screen_box(shell).x + shell->live->node.x +
				shell->swipe_peek_dir * screen_box(shell).width, screen_box(shell).y + shell->term_y);
		}
	}
	if (t >= 1) swipe_peek_hide(shell);
	if (t < 1) {
		wl_event_source_timer_update(shell->swipe_timer, 16);
	} else if (!shell->slide_pending && !shell->slide_start && shell->status != NULL) {
		canvas_destroy(shell->status);   // back at rest: the terminal's own status row again
		shell->status = NULL;
	}
	return 0;
}

static void swipe_spring_back(struct shell *shell) {
	shell->swipe_back_from = shell->live->node.x;
	shell->swipe_back_start = now_ms();
	if (shell->swipe_back_from != 0) wl_event_source_timer_update(shell->swipe_timer, 1);
}

static void handle_swipe_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_begin);
	struct wlr_pointer_swipe_begin_event *event = data;
	shell->swipe_ours = event->fingers == 3 && !shell->locked && (shell_gestures_ready(shell) || overview_up(shell));
	struct output *over = output_at(shell, ptr_x(shell), ptr_y(shell));
	shell->swipe_screen = over != NULL && over->term != NULL && !overview_up(shell) ? over : NULL;
	if (shell->swipe_ours) {
		shell->swipe_axis = 0;
		shell->swipe_fired = false;
		shell->swipe_dx = shell->swipe_dy = 0;
		shell->swipe_to = 0;
		shell->swipe_dir = 0;
		shell->swipe_sx = 0;
		shell->swipe_ms = 0;
		swipe_new_hide(shell);
		swipe_peek_hide(shell);
		wl_event_source_timer_update(shell->swipe_timer, 0);
		return;
	}
	wlr_pointer_gestures_v1_send_swipe_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

static void handle_swipe_update(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_update);
	struct wlr_pointer_swipe_update_event *event = data;
	if (!shell->swipe_ours) {
		wlr_pointer_gestures_v1_send_swipe_update(shell->gestures, shell->seat, event->time_msec, event->dx, event->dy);
		return;
	}
	shell->swipe_dx += event->dx * SWIPE_SCALE;
	shell->swipe_dy += event->dy * SWIPE_SCALE;
	// the axis is taken once one way clearly wins: fingers pulled slowly drift sideways, and a
	// tremor at the start must not turn a pull down into a drag of the space; if it stays unclear,
	// the larger movement decides a little later
	double ax = fabs(shell->swipe_dx), ay = fabs(shell->swipe_dy), len = hypot(ax, ay);
	if (shell->swipe_axis == 0 && len > 24) {
		if (ax > 1.5 * ay) shell->swipe_axis = 'h';
		else if (ay > 1.5 * ax) shell->swipe_axis = 'v';
		else if (len > 64) shell->swipe_axis = ax >= ay ? 'h' : 'v';
	}
	if (shell->swipe_axis == 'v') {
		// up and down are decided once, a little way in, and then play to the end, like the
		// overview: the fingers do not drag the panel (a fade tracking them flickered)
		//   down: the overview closes, or the widgets come down; up: the widgets go back, or the
		//   overview opens
		if (shell->swipe_fired || fabs(shell->swipe_dy) < 60) return;
		shell->swipe_fired = true;
		struct sheet *w = &shell->widgets;
		if (shell->swipe_dy > 0) {
			if (overview_up(shell)) overview_close(shell);
			else if (!w->open) sheet_set(w, true);
		} else {
			if (w->open) sheet_set(w, false);
			else if (!overview_up(shell)) overview_open(shell);
		}
		return;
	}
	if (shell->swipe_screen != NULL) return;   // that screen changes space at the end: no slide there
	if (shell->swipe_axis != 'h' || shell->widgets.open || overview_up(shell) || shell->slide_pending || shell->slide_start) return;
	// the space follows the fingers; towards an edge with nothing past it, it only gives a little.
	// The way is fixed once the fingers are 16 px off centre and turns only after 40 px the other
	// way (a hand's tremor around the middle moves nothing), and the picture goes to where the
	// fingers are by a low-pass (an exponential lerp, the same at any rate of updates)
	double dx = shell->swipe_dx;
	int want = dx < 0 ? 1 : -1;   // fingers left: the next one
	if (shell->swipe_dir == 0) {
		if (fabs(dx) > 16) shell->swipe_dir = want;
	} else if (want != shell->swipe_dir && fabs(dx) > 40) {
		shell->swipe_dir = want;
	}
	if (shell->swipe_dir == 0) return;
	swipe_status_hold(shell);
	int W = screen_box(shell).width, dir = shell->swipe_dir;
	double x = dir > 0 ? fmin(dx, 0) : fmax(dx, 0);   // not back past where it began
	bool add = dir > 0 && space_neighbour(shell, dir) < 0;   // past the last space: a new one
	if (add) x = -W * SWIPE_NEW_REACH * (1 - exp(-fabs(x) / (W * 0.25)));
	else if (space_neighbour(shell, dir) < 0) x = (x < 0 ? -1 : 1) * 60 * (1 - exp(-fabs(x) / 120));
	if (x > W) x = W;
	if (x < -W) x = -W;
	double dt = shell->swipe_ms ? (double)(event->time_msec - shell->swipe_ms) : 16;
	shell->swipe_ms = event->time_msec;
	shell->swipe_sx += (x - shell->swipe_sx) * (1 - exp(-fmax(dt, 1) / SWIPE_SMOOTH_MS));
	x = shell->swipe_sx;
	wlr_scene_node_set_position(&shell->live->node, (int)lround(x), 0);
	swipe_new_show(shell, add ? -x : 0);
	if (add || space_neighbour(shell, dir) < 0) swipe_peek_hide(shell);
	else swipe_peek_show(shell, space_neighbour(shell, dir), dir);
}

static void handle_swipe_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, swipe_end);
	struct wlr_pointer_swipe_end_event *event = data;
	if (!shell->swipe_ours) {
		wlr_pointer_gestures_v1_send_swipe_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
		return;
	}
	shell->swipe_ours = false;
	if (shell->swipe_screen != NULL) {
		struct output *o = shell->swipe_screen;
		shell->swipe_screen = NULL;
		if (shell->swipe_axis == 'h' && !event->cancelled && fabs(shell->swipe_dx) > 80) {
			screen_slide(shell, o, shell->swipe_dx < 0 ? "next-window" : "previous-window", shell->swipe_dx < 0 ? 1 : -1);
		}
		return;
	}
	if (shell->swipe_axis == 'v') return;   // decided on the way (handle_swipe_update)
	bool add = shell->swipe_new_armed;
	swipe_new_hide(shell);
	if (shell->swipe_axis == 'h' && !event->cancelled && !overview_up(shell) && !shell->slide_pending && !shell->slide_start) {
		if (add) {   // the new space slides in from where the fingers left this one
			dock_command(shell->dock, "new-window", NULL);
			return;
		}
		int W = screen_box(shell).width, dir = shell->swipe_dir != 0 ? shell->swipe_dir : shell->swipe_dx < 0 ? 1 : -1;
		int to = space_neighbour(shell, dir);
		if (to >= 0 && fabs(shell->swipe_dx) > W * SWIPE_COMMIT) {
			char target[16];
			snprintf(target, sizeof target, ":%d", to);
			dock_command(shell->dock, "select-window", "-t", target, NULL);   // the slide takes it from here
			return;
		}
	}
	swipe_spring_back(shell);
}

static void handle_pinch_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_begin);
	struct wlr_pointer_pinch_begin_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

static void handle_pinch_update(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_update);
	struct wlr_pointer_pinch_update_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_update(shell->gestures, shell->seat, event->time_msec,
		event->dx, event->dy, event->scale, event->rotation);
}

static void handle_pinch_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, pinch_end);
	struct wlr_pointer_pinch_end_event *event = data;
	wlr_pointer_gestures_v1_send_pinch_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
}

static void handle_hold_begin(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, hold_begin);
	struct wlr_pointer_hold_begin_event *event = data;
	wlr_pointer_gestures_v1_send_hold_begin(shell->gestures, shell->seat, event->time_msec, event->fingers);
}

static void handle_hold_end(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, hold_end);
	struct wlr_pointer_hold_end_event *event = data;
	wlr_pointer_gestures_v1_send_hold_end(shell->gestures, shell->seat, event->time_msec, event->cancelled);
}

// ---- outputs ----

// Commit probe (debug): with /tmp/carbonian-debug-commits present, the commits of each client
// (by pid) are logged every 2 s: who keeps the screen busy.
struct commit_watch {
	struct wl_listener commit, destroy;
	pid_t pid;
};
static struct {
	pid_t pid[32];
	int n[32], used;
	long since;
} commits;

static void commit_counted(struct wl_listener *listener, void *data) {
	struct commit_watch *w = wl_container_of(listener, w, commit);
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	long now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
	if (now - commits.since >= 2000) {
		if (commits.used > 0 && access("/tmp/carbonian-debug-commits", F_OK) == 0) {
			fprintf(stderr, "commits in %ld ms:", now - commits.since);
			for (int i = 0; i < commits.used; i++) fprintf(stderr, " pid %d: %d", commits.pid[i], commits.n[i]);
			fprintf(stderr, "\n");
		}
		commits.used = 0;
		commits.since = now;
	}
	int i = 0;
	while (i < commits.used && commits.pid[i] != w->pid) i++;
	if (i == commits.used) {
		if (i == 32) return;
		commits.pid[i] = w->pid;
		commits.n[i] = 0;
		commits.used++;
	}
	commits.n[i]++;
}

static void commit_watch_gone(struct wl_listener *listener, void *data) {
	struct commit_watch *w = wl_container_of(listener, w, destroy);
	wl_list_remove(&w->commit.link);
	wl_list_remove(&w->destroy.link);
	free(w);
}

static void commit_watch_new(struct wl_listener *listener, void *data) {
	struct wlr_surface *surface = data;
	struct commit_watch *w = calloc(1, sizeof(*w));
	if (w == NULL) return;
	wl_client_get_credentials(wl_resource_get_client(surface->resource), &w->pid, NULL, NULL);
	w->commit.notify = commit_counted;
	wl_signal_add(&surface->events.commit, &w->commit);
	w->destroy.notify = commit_watch_gone;
	wl_signal_add(&surface->events.destroy, &w->destroy);
}
static struct wl_listener commit_watch_listener = {.notify = commit_watch_new};

// Frame probe (debug): with /tmp/carbonian-debug-frames present, each burst of frames (an
// animation, a drag) is logged when it ends: how many, their spacing, the time the commit took.
static struct {
	bool on;
	long first, last, worst;
	int n;
	double commit_sum, commit_max;
	struct timespec wall;               // when the burst began, on the wall clock
} probe;

static void probe_frame(long t, double commit_ms) {
	if (probe.n > 0 && t - probe.last > 250) {   // the previous burst is over
		if (probe.on && probe.n > 2) {
			struct tm tm;
			localtime_r(&probe.wall.tv_sec, &tm);
			fprintf(stderr, "frames from %02d:%02d:%02d.%03ld: %d in %ld ms, every %.1f ms (worst %ld), "
				"commit %.1f ms (worst %.1f)\n", tm.tm_hour, tm.tm_min, tm.tm_sec, probe.wall.tv_nsec / 1000000,
				probe.n, probe.last - probe.first, (double)(probe.last - probe.first) / (probe.n - 1),
				probe.worst, probe.commit_sum / probe.n, probe.commit_max);
		}
		probe.n = 0;
	}
	if (probe.n == 0) {
		probe.on = access("/tmp/carbonian-debug-frames", F_OK) == 0;
		clock_gettime(CLOCK_REALTIME, &probe.wall);
		probe.first = t;
		probe.worst = 0;
		probe.commit_sum = probe.commit_max = 0;
	} else if (t - probe.last > probe.worst) {
		probe.worst = t - probe.last;
	}
	probe.last = t;
	probe.n++;
	probe.commit_sum += commit_ms;
	if (commit_ms > probe.commit_max) probe.commit_max = commit_ms;
}

static void startup_mark(const char *what);

// the curved screen: on only while the frame of a screen is drawn (the compositor's own offscreen passes, the
// thumbnails and the pictures, are not curved), and the whole screen is damaged: the renderer draws the scene
// into a texture of its own and curves all of it
static void curve_begin(struct shell *shell, struct wlr_scene_output *so) {
	if ((shell->crt_curve > 0 || shell->post_user) && shell->curve_set != NULL && shell->post_on_set != NULL) {
		shell->curve_set(shell->renderer, shell->crt_curve);
		shell->post_on_set(shell->renderer, true);
		if (so != NULL) wlr_damage_ring_add_whole(&so->damage_ring);
	}
}

static void curve_end(struct shell *shell) {
	if (shell->post_on_set != NULL) shell->post_on_set(shell->renderer, false);
}

static void output_frame(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, frame);
	static bool first_frame = true;
	if (first_frame) { first_frame = false; startup_mark("first frame on a screen"); }
	struct wlr_scene_output *scene_output =
		wlr_scene_get_scene_output(output->shell->scene, output->wlr_output);
	struct timespec c0, c1;
	clock_gettime(CLOCK_MONOTONIC, &c0);
	// night light: where the screen has a gamma table (KMS), the table goes with this frame's commit
	// (it stays until changed); elsewhere the renderer applies it (Vulkan does, GLES2 cannot)
	bool shown;
	bool kms_gamma = wlr_output_get_gamma_size(output->wlr_output) > 0 && !output->gamma_refused;
	bool tear = wants_tearing(output->shell, output);
	curve_begin(output->shell, scene_output);
	if ((kms_gamma && output->night_dirty) || tear) {
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		shown = wlr_scene_output_build_state(scene_output, &st, NULL);
		if (shown && tear) {
			st.tearing_page_flip = true;
			if (!wlr_output_test_state(output->wlr_output, &st)) st.tearing_page_flip = false;
		}
		if (shown && kms_gamma && output->night_dirty) wlr_output_state_set_color_transform(&st, output->night);
		if (shown) {
			bool dirty = kms_gamma && output->night_dirty;
			shown = wlr_output_commit_state(output->wlr_output, &st);
			if (!shown && dirty) {   // a table this driver will not take: never again, the frame without it
				output->gamma_refused = true;
				output->night_dirty = false;
				wlr_log(WLR_INFO, "night light: %s takes no gamma table; the renderer's colour transform instead", output->wlr_output->name);
				wlr_output_state_finish(&st);
				wlr_output_state_init(&st);
				struct wlr_scene_output_state_options opts = {.color_transform = output->night};
				shown = wlr_scene_output_commit(scene_output, &opts);
			}
			if (shown && dirty) output->night_dirty = false;
		}
		wlr_output_state_finish(&st);
	} else {
		struct wlr_scene_output_state_options opts = {.color_transform = kms_gamma ? NULL : output->night};
		shown = wlr_scene_output_commit(scene_output, &opts);
	}
	curve_end(output->shell);
	clock_gettime(CLOCK_MONOTONIC, &c1);
	if (shown) {
		probe_frame(c1.tv_sec * 1000L + c1.tv_nsec / 1000000,
			(c1.tv_sec - c0.tv_sec) * 1e3 + (c1.tv_nsec - c0.tv_nsec) / 1e6);
	}
	struct shell *shell = output->shell;
	if (shell->slide_start) {   // how evenly the slide reaches the screen (logged at its end)
		long t = now_ms();
		if (shell->frame_last) {
			long d = t - shell->frame_last;
			shell->frame_sum += d;
			if (d > shell->frame_worst) shell->frame_worst = d;
			shell->frames++;
		}
		shell->frame_last = t;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(scene_output, &now);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, request_state);
	const struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(output->wlr_output, event->state);
}

static void screens_apply(struct shell *shell);
static void displays_load(struct shell *shell);
static void screen_leaves(struct shell *shell, struct output *out, bool in_use);

static void output_destroy(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, destroy);
	struct shell *shell = output->shell;
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->request_state.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	if (shell->primary == output) shell->primary = NULL;
	struct toplevel *g;
	wl_list_for_each(g, &shell->toplevels, link) if (g->out == output) g->out = NULL;
	if (shell->panel_screen == output) shell->panel_screen = NULL;
	if (shell->swipe_screen == output) shell->swipe_screen = NULL;
	if (shell->pointer_screen == output) shell->pointer_screen = NULL;
	screen_slide_end(output);
	if (output->slide_timer) wl_event_source_remove(output->slide_timer);
	if (output->night != NULL) wlr_color_transform_unref(output->night);
	if (output->term != NULL) {
		bool in_use = focus_screen(shell) == output;
		output->term->screen = NULL;
		screen_leaves(shell, output, in_use);
		wlr_xdg_toplevel_send_close(output->term->xdg_toplevel);
	} else if (output->term_pid > 0) {
		kill(output->term_pid, SIGTERM);
	}
	free(output);
	if (!shell->stopping) {
		displays_load(shell);
		screens_apply(shell);
	}
}

// the greeter started the session and faded out: hand the display over to it
static void greeter_done(void *data) {
	struct shell *shell = data;
	wl_display_terminate(shell->display);
}


// ---- screens ----
//
// Several screens, in one of four modes (carbonian-ctl display, Super+P, the quick settings):
//   extend     every screen on, side by side, left to right: the main one first
//   mirror     every screen on, all showing the main one (same size when a screen has the mode)
//   internal   the laptop's own panel only; the others off
//   external   the others only; the panel off (a laptop closed on a desk)
// The main screen (the terminal, the panels) is the one chosen (carbonian-ctl display primary),
// else the laptop's panel when it is on, else the first external one. A mode that would leave no
// screen on (internal without a panel, external without a monitor) shows what there is.
// Remembered per set of screens, each screen known by its make, model and serial number: plug
// the same monitor in again and the mode and the main screen come back. In
// ~/.config/carbonian/displays, a line per set: "<screens> <mode> <main screen or ->". A set never
// seen starts in extend, the panel as the main screen. The login screen uses extend.
static const char *const display_names[] = {"extend", "mirror", "internal", "external"};

static bool output_internal(struct wlr_output *o) {
	return strncmp(o->name, "eDP", 3) == 0 || strncmp(o->name, "LVDS", 4) == 0 || strncmp(o->name, "DSI", 3) == 0;
}

// a screen's identity: make, model and serial (the connector's name when it tells none),
// without spaces
static void output_key(struct wlr_output *o, char *key, size_t n) {
	if (o->make || o->model || o->serial) {
		snprintf(key, n, "%s/%s/%s", o->make ? o->make : "", o->model ? o->model : "", o->serial ? o->serial : "");
	} else {
		snprintf(key, n, "%s", o->name);
	}
	for (char *c = key; *c; c++) if (*c == ' ' || *c == '\t') *c = '_';
}

// the monitor's key, fit for a shell command between single quotes
static void output_home_key(struct wlr_output *o, char *key, size_t n) {
	output_key(o, key, n);
	for (char *c = key; *c; c++) {
		if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
				*c == '.' || *c == '/' || *c == '_' || *c == '-')) *c = '_';
	}
}

static int key_cmp(const void *a, const void *b) {
	return strcmp(*(char *const *)a, *(char *const *)b);
}

// the set of screens connected now, as one word: the identities, sorted, joined with "+"
static void screens_set_key(struct shell *shell, char *out, size_t n) {
	char keys[16][200], *sorted[16];
	int k = 0;
	struct output *o;
	wl_list_for_each(o, &shell->outputs, link) {
		if (k == 16) break;
		output_key(o->wlr_output, keys[k], sizeof keys[k]);
		sorted[k] = keys[k];
		k++;
	}
	qsort(sorted, (size_t)k, sizeof sorted[0], key_cmp);
	out[0] = 0;
	size_t len = 0;
	for (int i = 0; i < k && len < n; i++) len += (size_t)snprintf(out + len, n - len, "%s%s", i ? "+" : "", sorted[i]);
}

static void displays_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/displays", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/displays", home);
	else path[0] = 0;
}

// what was chosen for the screens connected now (nothing kept: extend, the panel). One screen
// has nothing to choose, and is often a moment only: a monitor turned off by the mode sleeps and
// drops off for a while. Then what there is stays as it was.
static void displays_load(struct shell *shell) {
	if (shell->greeter_mode) {
		shell->display_mode = DISPLAY_EXTEND;
		return;
	}
	if (wl_list_length(&shell->outputs) < 2) return;
	shell->display_mode = DISPLAY_EXTEND;
	shell->primary_key[0] = 0;
	char path[512], set[1024], line[1600];
	displays_path(path, sizeof path);
	screens_set_key(shell, set, sizeof set);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	while (fgets(line, sizeof line, f)) {
		char lset[1024], lmode[32], lprim[200];
		if (sscanf(line, "%1023s %31s %199s", lset, lmode, lprim) != 3 || strcmp(lset, set) != 0) continue;
		for (int i = 0; i < 4; i++) if (strcmp(lmode, display_names[i]) == 0) shell->display_mode = i;
		snprintf(shell->primary_key, sizeof shell->primary_key, "%s", strcmp(lprim, "-") == 0 ? "" : lprim);
	}
	fclose(f);
}

// keep the choice for the screens connected now (the line for this set, replaced)
static void displays_save(struct shell *shell) {
	char path[512], set[1024];
	displays_path(path, sizeof path);
	if (!path[0] || wl_list_length(&shell->outputs) < 2) return;
	screens_set_key(shell, set, sizeof set);
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	char tmp[530];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *in = fopen(path, "r"), *out = fopen(tmp, "w");
	if (out == NULL) {
		if (in) fclose(in);
		return;
	}
	char line[1600];
	while (in && fgets(line, sizeof line, in)) {
		char lset[1024];
		if (sscanf(line, "%1023s", lset) == 1 && strcmp(lset, set) == 0) continue;
		fputs(line, out);
	}
	if (in) fclose(in);
	fprintf(out, "%s %s %s\n", set, display_names[shell->display_mode], shell->primary_key[0] ? shell->primary_key : "-");
	fclose(out);
	rename(tmp, path);
}

static void place_toplevel(struct toplevel *toplevel);
static struct toplevel *session_terminal(struct shell *shell);

// The other screens (extend) show the background, over the spaces: a space sliding out of the main
// screen (a swipe, Super+Left/Right) would otherwise slide onto the screen beside it.
static void screen_covers(struct shell *shell) {
	if (shell->covers == NULL) return;
	struct wlr_scene_node *node, *tmp;
	wl_list_for_each_safe(node, tmp, &shell->covers->children, link) wlr_scene_node_destroy(node);
	struct wlr_box main = screen_box(shell);
	float bg[4];
	palette_rgba(PAL_BG, bg);
	struct output *out;
	wl_list_for_each(out, &shell->outputs, link) {
		if (out == shell->primary || !out->wlr_output->enabled) continue;
		struct wlr_box b = {0};
		wlr_output_layout_get_box(shell->output_layout, out->wlr_output, &b);
		if (wlr_box_empty(&b) || (b.x == main.x && b.y == main.y)) continue;   // mirror: the same place
		struct wlr_scene_rect *r = wlr_scene_rect_create(shell->covers, b.width, b.height, bg);
		wlr_scene_node_set_position(&r->node, b.x, b.y);
	}
}

// A screen beside the main one stops showing its spaces (mirror, one screen, unplugged): they join
// the main screen's, at the end, and its session goes. The space it showed comes to the front
// when it was the screen in use.
static void screen_leaves(struct shell *shell, struct output *out, bool in_use) {
	if (!shell->tmux_session[0]) return;
	char cmd[900], home[200];
	output_home_key(out->wlr_output, home, sizeof home);
	snprintf(cmd, sizeof cmd,
		"s='%s-%s'; m='%s'; tmux has-session -t \"=$s\" 2>/dev/null || exit 0; "
		"cur=$(tmux display-message -p -t \"=$s:\" '#{window_id}'); "
		"for w in $(tmux list-windows -t \"=$s\" -F '#{window_id}'); do "
		"tmux set-option -w -t \"$w\" @carbonian-home '%s'; tmux move-window -d -s \"$w\" -t \"=$m:\"; done; "
		"%s",
		shell->tmux_session, out->wlr_output->name, shell->tmux_session, home,
		in_use ? "tmux select-window -t \"$cur\"" : "true");
	spawn(cmd);
}

// Extend: each screen has spaces of its own. The main screen shows the session's tmux; every
// other screen a terminal on a tmux session of its own, "<session>-<screen>", that starts with one
// space. Gestures and Super+Left/Right/Return stay on the screen the pointer is on; Super+Shift+
// Left/Right moves the space on screen to the screen beside it. When the screen goes (mirror, one
// screen, unplugged) its spaces join the main screen's (screen_leaves). Mirror, one screen: none.
static void screens_terms(struct shell *shell) {
	if (shell->greeter_mode || shell->stopping || !shell->tmux_session[0]) return;
	struct output *out;
	wl_list_for_each(out, &shell->outputs, link) {
		bool want = shell->display_mode == DISPLAY_EXTEND && out != shell->primary && out->wlr_output->enabled;
		if (want && out->term != NULL) {
			struct wlr_box b = {0};
			wlr_output_layout_get_box(shell->output_layout, out->wlr_output, &b);
			wlr_xdg_toplevel_set_size(out->term->xdg_toplevel, b.width, b.height);
			wlr_scene_node_set_position(&out->term->frame_tree->node, b.x, b.y);
		} else if (want && out->term_pid == 0) {
			char cmd[1600], home[200];
			output_home_key(out->wlr_output, home, sizeof home);
			snprintf(cmd, sizeof cmd,
				"cfg=; [ -r \"${XDG_CONFIG_HOME:-$HOME/.config}/foot/foot.ini\" ] || "
				"cfg=\"-c /usr/share/carbonian/foot/foot.ini\"; "
				"s='%s-%s'; m='%s'; h='%s'; "
				"if ! tmux has-session -t \"=$s\" 2>/dev/null; then "
				"tmux new-session -d -s \"$s\" -e \"WAYLAND_DISPLAY=$WAYLAND_DISPLAY\" -e XDG_SESSION_TYPE=wayland; "
				"first=$(tmux display-message -p -t \"=$s:\" '#{window_id}'); back=; "
				"for w in $(tmux list-windows -t \"=$m\" -F '#{window_id} #{window_active} #{@carbonian-home}' | "
				"awk -v h=\"$h\" '$2 == 0 && $3 == h {print $1}'); do "
				"tmux set-option -wu -t \"$w\" @carbonian-home; tmux move-window -d -s \"$w\" -t \"=$s:\"; back=${back:-$w}; done; "
				"[ -n \"$back\" ] && tmux select-window -t \"$back\" && tmux kill-window -t \"$first\"; "
				"fi; "
				"exec foot $cfg tmux attach-session -t \"=$s\"",
				shell->tmux_session, out->wlr_output->name, shell->tmux_session, home);
			out->term_pid = spawn(cmd);
		} else if (!want && out->term != NULL) {
			screen_slide_end(out);
			struct toplevel *t = out->term;
			bool in_use = focus_screen(shell) == out;
			out->term = NULL;
			out->term_pid = 0;
			t->screen = NULL;
			screen_leaves(shell, out, in_use);
			wlr_xdg_toplevel_send_close(t->xdg_toplevel);
		} else if (!want && out->term_pid > 0) {
			kill(out->term_pid, SIGTERM);
			out->term_pid = 0;
		}
	}
}

// the screens as they are, told to wlr-output-management's clients (wlr-randr, kanshi, wdisplays)
static void outputs_advertise(struct shell *shell) {
	if (shell->output_manager == NULL) return;
	struct wlr_output_configuration_v1 *config = wlr_output_configuration_v1_create();
	if (config == NULL) return;
	struct output *out;
	wl_list_for_each(out, &shell->outputs, link) {
		struct wlr_output_configuration_head_v1 *head = wlr_output_configuration_head_v1_create(config, out->wlr_output);
		if (head == NULL) continue;
		struct wlr_box b = {0};
		wlr_output_layout_get_box(shell->output_layout, out->wlr_output, &b);
		head->state.enabled = out->wlr_output->enabled && !wlr_box_empty(&b);
		head->state.x = b.x;
		head->state.y = b.y;
	}
	wlr_output_manager_v1_set_configuration(shell->output_manager, config);
}

// everything that is sized or placed by the screen, again: the terminal, the guests, the panels
static void night_reapply(struct shell *shell);

static void screen_changed(struct shell *shell) {
	outputs_advertise(shell);
	night_reapply(shell);
	if (shell->dock != NULL && shell->primary != NULL) dock_set_scale(shell->dock, shell->primary->wlr_output->scale);
	fit_background(shell);
	screen_covers(shell);
	if (shell->pointer_screen != NULL && (!shell->pointer_screen->wlr_output->enabled ||
			shell->pointer_screen == shell->primary || shell->display_mode != DISPLAY_EXTEND)) {
		shell->pointer_screen = NULL;
	}
	if (shell->greeter_mode) return;
	struct wlr_box box = screen_box(shell);
	if (wlr_box_empty(&box)) return;
	struct toplevel *term = session_terminal(shell), *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->out != NULL && (!top->out->wlr_output->enabled || top->out == shell->primary ||
				shell->display_mode != DISPLAY_EXTEND)) top->out = NULL;
	}
	if (shell->panel_screen != NULL && (!shell->panel_screen->wlr_output->enabled ||
			shell->panel_screen == shell->primary || shell->display_mode != DISPLAY_EXTEND)) shell->panel_screen = NULL;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top == term) {
			wlr_xdg_toplevel_set_size(top->xdg_toplevel, box.width, terminal_height(shell));
			wlr_scene_node_set_position(&top->frame_tree->node, box.x, box.y + shell->term_y);
		} else if (top->fullscreen) {
			wlr_xdg_toplevel_set_size(top->xdg_toplevel, box.width, box.height);
			place_toplevel(top);
		} else if (!top->sheet && !top->screen_term) {
			place_toplevel(top);
		}
	}
	screens_terms(shell);
	// the panels open again where the screen now is
	struct sheet *sheets[] = {&shell->drawer, &shell->widgets, &shell->quick, &shell->launcher, &shell->hotspot, &shell->monitor};
	for (int i = 0; i < 6; i++) if (sheets[i]->open) sheet_set(sheets[i], false);
	if (shell->dock != NULL) dock_refresh(shell->dock);
}

// a mode of the output's own as close as there is to w x h (the highest refresh)
static struct wlr_output_mode *mode_sized(struct wlr_output *o, int w, int h) {
	struct wlr_output_mode *m, *best = NULL;
	wl_list_for_each(m, &o->modes, link) {
		if (m->width == w && m->height == h && (best == NULL || m->refresh > best->refresh)) best = m;
	}
	return best;
}

// a screen turned on carries its first frame: a modeset without a buffer is refused. The scene
// draws it, through the output's own swapchain (a screen on the second GPU needs its buffers
// made for that GPU: one drawn here by hand could not be scanned out there)
static struct output *output_of(struct shell *shell, struct wlr_output *o) {
	struct output *out;
	wl_list_for_each(out, &shell->outputs, link) if (out->wlr_output == o) return out;
	return NULL;
}

// Scale per monitor (fractional: 1.25, 1.5...), the monitor's key and the scale on each line of
// ~/.config/carbonian/scales. Clients draw at it exactly (wp-fractional-scale); foot stays sharp.
static void scales_path(char *path, size_t n) {
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && xdg[0]) snprintf(path, n, "%s/carbonian/scales", xdg);
	else if (home) snprintf(path, n, "%s/.config/carbonian/scales", home);
	else path[0] = 0;
}

static void scale_load(struct shell *shell, struct output *out) {
	out->scale = 1;
	if (shell->greeter_mode) return;
	char path[512], key[200], line[300], k[200];
	float v;
	scales_path(path, sizeof path);
	output_key(out->wlr_output, key, sizeof key);
	FILE *f = path[0] ? fopen(path, "r") : NULL;
	if (f == NULL) return;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "%199s %f", k, &v) == 2 && strcmp(k, key) == 0 && v >= 0.5f && v <= 4) out->scale = v;
	}
	fclose(f);
}

static void scale_save(struct shell *shell, struct output *out) {
	char path[512], tmp[520], key[200], line[300], k[200];
	scales_path(path, sizeof path);
	if (!path[0]) return;
	output_key(out->wlr_output, key, sizeof key);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	char dir[512];
	snprintf(dir, sizeof dir, "%s", path);
	char *slash = strrchr(dir, '/');
	if (slash) { *slash = 0; mkdir(dir, 0755); }
	FILE *in = fopen(path, "r"), *o = fopen(tmp, "w");
	if (o == NULL) { if (in) fclose(in); return; }
	if (in != NULL) {   // the other monitors' lines stay
		while (fgets(line, sizeof line, in)) {
			if (sscanf(line, "%199s", k) == 1 && strcmp(k, key) == 0) continue;
			fputs(line, o);
		}
		fclose(in);
	}
	fprintf(o, "%s %.4g\n", key, out->scale);
	fclose(o);
	rename(tmp, path);
	(void)shell;
}

static bool output_turn_on(struct shell *shell, struct wlr_output *o, struct wlr_output_mode *mode) {
	struct wlr_output_state st;
	wlr_output_state_init(&st);
	wlr_output_state_set_enabled(&st, true);
	struct output *out = output_of(shell, o);
	if (out != NULL && out->scale > 0) wlr_output_state_set_scale(&st, out->scale);
	if (mode != NULL) wlr_output_state_set_mode(&st, mode);
	struct wlr_scene_output *so = wlr_scene_get_scene_output(shell->scene, o);
	curve_begin(shell, so);
	bool ok = so != NULL && wlr_scene_output_build_state(so, &st, NULL) && wlr_output_commit_state(o, &st);
	curve_end(shell);
	wlr_output_state_finish(&st);
	if (!ok) wlr_log(WLR_ERROR, "screens: %s would not turn on", o->name);
	return ok;
}

static void screens_apply(struct shell *shell) {
	int n_int = 0, n_ext = 0;
	struct output *out;
	wl_list_for_each(out, &shell->outputs, link) {
		if (output_internal(out->wlr_output)) n_int++; else n_ext++;
	}
	int mode = shell->display_mode;
	if (shell->lid_closed && n_ext > 0 && n_int > 0) mode = DISPLAY_EXTERNAL;   // the lid down: the outside only
	if (mode == DISPLAY_INTERNAL && n_int == 0) mode = DISPLAY_EXTEND;
	if (mode == DISPLAY_EXTERNAL && n_ext == 0) mode = DISPLAY_EXTEND;

	// which are on, and the main one: the panel first, else the first external
	struct output *primary = NULL, *chosen = NULL;
	wl_list_for_each_reverse(out, &shell->outputs, link) {   // the order they came in
		bool internal = output_internal(out->wlr_output);
		bool on = mode == DISPLAY_INTERNAL ? internal : mode == DISPLAY_EXTERNAL ? !internal : true;
		if (!on) continue;
		if (primary == NULL || (internal && !output_internal(primary->wlr_output))) primary = out;
		char key[200];
		output_key(out->wlr_output, key, sizeof key);
		if (shell->primary_key[0] && strcmp(key, shell->primary_key) == 0) chosen = out;
	}
	if (chosen != NULL) primary = chosen;
	shell->primary = primary;
	int pw = 0, ph = 0;
	if (primary != NULL) wlr_output_effective_resolution(primary->wlr_output, &pw, &ph);

	int x = 0;
	struct output *order[16];
	int n = 0;
	if (primary != NULL) order[n++] = primary;
	wl_list_for_each_reverse(out, &shell->outputs, link) if (out != primary && n < 16) order[n++] = out;
	for (int i = 0; i < n; i++) {
		struct wlr_output *o = order[i]->wlr_output;
		bool internal = output_internal(o);
		bool on = mode == DISPLAY_INTERNAL ? internal : mode == DISPLAY_EXTERNAL ? !internal : true;
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		if (!on) {
			if (o->enabled) {
				wlr_output_state_set_enabled(&st, false);
				if (!wlr_output_commit_state(o, &st)) wlr_log(WLR_ERROR, "screens: %s would not turn off", o->name);
			}
			wlr_output_state_finish(&st);
			wlr_output_layout_remove(shell->output_layout, o);
			continue;
		}
		struct wlr_output_mode *want = NULL;
		if (mode == DISPLAY_MIRROR && order[i] != primary) want = mode_sized(o, pw, ph);
		if (want == NULL && !o->enabled) want = wlr_output_preferred_mode(o);
		if (want == NULL && mode != DISPLAY_MIRROR && o->current_mode == NULL) want = wlr_output_preferred_mode(o);
		wlr_output_state_finish(&st);
		if ((!o->enabled || (want != NULL && want != o->current_mode)) && !output_turn_on(shell, o, want)) {
			wlr_output_layout_remove(shell->output_layout, o);
			continue;
		}
		if (order[i]->scale > 0 && o->scale != order[i]->scale) {   // the scale asked for it
			struct wlr_output_state sc;
			wlr_output_state_init(&sc);
			wlr_output_state_set_scale(&sc, order[i]->scale);
			if (!wlr_output_commit_state(o, &sc)) wlr_log(WLR_ERROR, "screens: %s would not take scale %.2f", o->name, order[i]->scale);
			wlr_output_state_finish(&sc);
		}
		int ox = mode == DISPLAY_MIRROR ? 0 : x;
		struct wlr_output_layout_output *lo = wlr_output_layout_add(shell->output_layout, o, ox, 0);
		struct wlr_scene_output *so = wlr_scene_get_scene_output(shell->scene, o);
		if (lo != NULL && so != NULL) wlr_scene_output_layout_add_output(shell->scene_layout, lo, so);
		int w = 0, h = 0;
		wlr_output_effective_resolution(o, &w, &h);
		x += w;
	}
	bool any = false;
	wl_list_for_each(out, &shell->outputs, link) any = any || out->wlr_output->enabled;
	if (!any && mode != DISPLAY_EXTEND && !wl_list_empty(&shell->outputs)) {
		wlr_log(WLR_ERROR, "screens: no screen came on in %s, back to extend", display_names[mode]);
		shell->display_mode = DISPLAY_EXTEND;
		screens_apply(shell);
		return;
	}
	screen_changed(shell);
}

// "next": extend, mirror, external, internal, and round again (with one screen: nothing to change)
static const char *screens_set(struct shell *shell, const char *what, const char *arg2, char *out, size_t n) {
	int count = wl_list_length(&shell->outputs);
	if (what != NULL && strcmp(what, "primary") == 0) {
		if (arg2 == NULL) return "error: primary NAME (eDP-1, HDMI-A-1, ...) or auto";
		if (strcmp(arg2, "auto") == 0) {
			shell->primary_key[0] = 0;
		} else {
			struct output *o, *found = NULL;
			wl_list_for_each(o, &shell->outputs, link) if (strcmp(o->wlr_output->name, arg2) == 0) found = o;
			if (found == NULL) return "error: no such screen (carbonian-ctl display lists them)";
			output_key(found->wlr_output, shell->primary_key, sizeof shell->primary_key);
		}
		displays_save(shell);
		screens_apply(shell);
		what = NULL;   // the answer below
	} else if (what != NULL && strcmp(what, "next") == 0) {
		static const int cycle[] = {DISPLAY_EXTEND, DISPLAY_MIRROR, DISPLAY_EXTERNAL, DISPLAY_INTERNAL};
		int i = 0;
		while (i < 4 && cycle[i] != shell->display_mode) i++;
		shell->display_mode = cycle[(i + 1) % 4];
	} else if (what != NULL) {
		int found = -1;
		for (int i = 0; i < 4; i++) if (strcmp(what, display_names[i]) == 0) found = i;
		if (found < 0) return "error: extend, mirror, internal, external or next";
		shell->display_mode = found;
	}
	if (what != NULL) {
		displays_save(shell);
		screens_apply(shell);
	}
	// the answer: the mode, then each screen (name, on or off, size, and which is the main one)
	int len = snprintf(out, n, "ok %s screens=%d", display_names[shell->display_mode], count);
	struct output *o;
	wl_list_for_each_reverse(o, &shell->outputs, link) {
		if (len < 0 || (size_t)len >= n) break;
		struct wlr_output *w = o->wlr_output;
		len += snprintf(out + len, n - (size_t)len, " %s%s:%s", o == shell->primary ? "*" : "", w->name,
			w->enabled ? "on" : "off");
		if (w->enabled && (size_t)len < n) len += snprintf(out + len, n - (size_t)len, "@%dx%d", w->width, w->height);
	}
	return out;
}

// would the mode keep this screen on (the screens known now, it among them)
static bool output_wanted(struct shell *shell, struct wlr_output *o) {
	if (shell->greeter_mode) return true;
	int n_int = 0, n_ext = 0;
	struct output *out;
	wl_list_for_each(out, &shell->outputs, link) {
		if (output_internal(out->wlr_output)) n_int++; else n_ext++;
	}
	bool internal = output_internal(o);
	if (shell->display_mode == DISPLAY_INTERNAL && n_int > 0) return internal;
	if (shell->display_mode == DISPLAY_EXTERNAL && n_ext > 0) return !internal;
	return true;
}

static bool output_config_check(struct shell *shell, struct wlr_output_configuration_v1 *config, int *mode_out) {
	int on_int = 0, on_ext = 0, n_on = 0, n_lit = 0;
	int x0 = 0, y0 = 0;
	bool same = true;
	struct wlr_output_configuration_head_v1 *head;
	wl_list_for_each(head, &config->heads, link) {
		if (!head->state.enabled) continue;
		n_on++;
		if (output_internal(head->state.output)) on_int++; else on_ext++;
		// a screen being turned on has no place yet (0,0): only those on already say "mirror"
		if (!head->state.output->enabled) continue;
		if (n_lit++ == 0) { x0 = head->state.x; y0 = head->state.y; }
		else if (head->state.x != x0 || head->state.y != y0) same = false;
	}
	if (n_on == 0) return false;   // never every screen off: nothing would show the session
	int mode = DISPLAY_EXTEND;
	if (n_lit > 1 && n_lit == n_on && same) mode = DISPLAY_MIRROR;
	else if (on_ext == 0 && n_on < wl_list_length(&shell->outputs)) mode = DISPLAY_INTERNAL;
	else if (on_int == 0 && n_on < wl_list_length(&shell->outputs)) mode = DISPLAY_EXTERNAL;
	*mode_out = mode;
	return true;
}

static void output_manager_apply(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, output_apply);
	struct wlr_output_configuration_v1 *config = data;
	int mode;
	if (shell->greeter_mode || !output_config_check(shell, config, &mode)) {
		wlr_output_configuration_v1_send_failed(config);
		wlr_output_configuration_v1_destroy(config);
		return;
	}
	shell->display_mode = mode;
	displays_save(shell);
	screens_apply(shell);
	// a size or refresh rate asked for: set on the screens that are on now
	bool ok = true;
	struct wlr_output_configuration_head_v1 *head;
	wl_list_for_each(head, &config->heads, link) {
		struct wlr_output *o = head->state.output;
		if (!head->state.enabled || !o->enabled) continue;
		struct output *oo = output_of(shell, o);
		if (oo != NULL && head->state.scale > 0 && fabsf(head->state.scale - oo->scale) > 0.001f) {
			oo->scale = head->state.scale;
			scale_save(shell, oo);
		}
		struct wlr_output_mode *want = head->state.mode;
		if (want == NULL && head->state.custom_mode.width > 0) {
			struct wlr_output_mode *m;
			wl_list_for_each(m, &o->modes, link) {
				if (m->width == head->state.custom_mode.width && m->height == head->state.custom_mode.height &&
						(head->state.custom_mode.refresh == 0 || m->refresh == head->state.custom_mode.refresh)) {
					want = m;
					break;
				}
			}
		}
		if (want != NULL && want != o->current_mode && !output_turn_on(shell, o, want)) ok = false;
	}
	screens_apply(shell);   // the places again, for the new sizes
	if (ok) wlr_output_configuration_v1_send_succeeded(config);
	else wlr_output_configuration_v1_send_failed(config);
	wlr_output_configuration_v1_destroy(config);
}

static void output_manager_test(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, output_test);
	struct wlr_output_configuration_v1 *config = data;
	int mode;
	if (!shell->greeter_mode && output_config_check(shell, config, &mode)) wlr_output_configuration_v1_send_succeeded(config);
	else wlr_output_configuration_v1_send_failed(config);
	wlr_output_configuration_v1_destroy(config);
}

static void handle_new_output(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_output);
	struct wlr_output *wlr_output = data;

	wlr_output_init_render(wlr_output, shell->allocator, shell->renderer);

	struct output *output = calloc(1, sizeof(*output));
	output->wlr_output = wlr_output;
	output->shell = shell;
	output->frame.notify = output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->request_state.notify = output_request_state;
	wl_signal_add(&wlr_output->events.request_state, &output->request_state);
	output->destroy.notify = output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);
	wl_list_insert(&shell->outputs, &output->link);
	scale_load(shell, output);
	if (shell->night_cur < 6499) night_reapply(shell);

	// A screen the remembered mode keeps off is never turned on, not even for a first frame: a
	// monitor that gets a signal and loses it again goes to sleep, wakes, and plugs itself in
	// again, over and over (the Dell P2219H every 4 s)
	displays_load(shell);
	if (output_wanted(shell, wlr_output)) {
		// Keep the mode the console already uses when it is available: no modeset, no flicker
		// between the boot animation, the login screen and the session.
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, true);
		// the mode the console is in (the kernel's video= choice, or what fbcon picked) when there
		// is one; the monitor's preferred mode otherwise
		struct wlr_output_mode *mode = wlr_output->current_mode;
		if (mode == NULL) {
			mode = wlr_output_preferred_mode(wlr_output);
		}
		if (mode != NULL) {
			wlr_output_state_set_mode(&state, mode);
		}
		// the modeset carries a first frame in the background colour: without a buffer, wlroots
		// presents an empty (black) one, a black flash between the console and us
		struct wlr_buffer *first = NULL;
		if (mode != NULL && wlr_output_configure_primary_swapchain(wlr_output, &state, &wlr_output->swapchain)) {
			first = wlr_swapchain_acquire(wlr_output->swapchain);
		}
		if (first != NULL) {
			struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(shell->renderer, first, NULL);
			if (pass != NULL) {
				float bg[4];
				palette_rgba(PAL_BG, bg);
				wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
					.box = {.width = mode->width, .height = mode->height},
					.color = {.r = bg[0], .g = bg[1], .b = bg[2], .a = 1},
				});
				// the boot's shards, exactly where carbonian-splash left them: no frame without them
				struct handoff h;
				struct wlr_texture *shards = NULL;
				if (shell->handoff && handoff_load(&h, mode->width, mode->height)) {
					shards = wlr_texture_from_pixels(shell->renderer, DRM_FORMAT_ARGB8888,
						h.w * 4, h.w, h.h, h.px);
					if (shards != NULL) {
						wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
							.texture = shards,
							.dst_box = {.x = h.x, .y = h.y, .width = h.w, .height = h.h},
						});
					}
					handoff_free(&h);
				}
				if (wlr_render_pass_submit(pass)) {
					wlr_output_state_set_buffer(&state, first);
				}
				if (shards != NULL) wlr_texture_destroy(shards);
			}
			wlr_buffer_unlock(first);
		}
		if (!wlr_output_commit_state(wlr_output, &state) && first != NULL) {
			// should the backend refuse it, the plain modeset
			wlr_output_state_finish(&state);
			wlr_output_state_init(&state);
			wlr_output_state_set_enabled(&state, true);
			wlr_output_state_set_mode(&state, mode);
			wlr_output_commit_state(wlr_output, &state);
		}
		wlr_output_state_finish(&state);
	}


	wlr_scene_output_create(shell->scene, wlr_output);
	screens_apply(shell);

	if (shell->frame_font == NULL && !shell->greeter_mode) {
		struct wlr_box box = screen_box(shell);
		shell->frame_font = text_font_create("JetBrains Mono", box.height / 60 > 12 ? box.height / 60 : 12);
	}
	if (shell->greeter_mode && shell->greeter == NULL) {
		struct wlr_box box = screen_box(shell);
		shell->greeter = greeter_create(wl_display_get_event_loop(shell->display),
			&shell->scene->tree, box.width, box.height, shell->handoff, greeter_done, shell);
	}
}

// ---- toplevels ----
//
// The session's terminal (the startup command's process) fills the screen. Any other window
// is a guest: it floats over it, centred, with half the screen's area (~71% of each side).

#define GUEST_SIDE 0.7071f

// The window's geometry inside its surface, as the client declared it (xdg_surface
// set_window_geometry). The protocol wants it inside the surface; a client that declares it
// past its own surface gets its whole surface instead, rather than being clipped and shifted.
static void window_geometry(struct toplevel *toplevel, struct wlr_box *geo) {
	struct wlr_xdg_surface *xs = toplevel->xdg_toplevel->base;
	struct wlr_box extents;
	wlr_surface_get_extents(xs->surface, &extents);   // 
	const struct wlr_box *want = &xs->current.geometry;
	bool declared = want->width > 0 && want->height > 0;
	if (declared && want->x >= extents.x && want->y >= extents.y &&
			want->x + want->width <= extents.x + extents.width &&
			want->y + want->height <= extents.y + extents.height) {
		*geo = *want;
	} else if (declared) {
		*geo = extents;
	} else {
		*geo = xs->geometry;
	}
	if (access("/tmp/carbonian-debug-geometry", F_OK) == 0) {   // what the client said, and what is used
		static struct wlr_box last;
		if (memcmp(&last, geo, sizeof last) != 0) {
			last = *geo;
			fprintf(stderr, "geometry %s: declared %d,%d %dx%d, extents %d,%d %dx%d, used %d,%d %dx%d\n",
				toplevel->xdg_toplevel->app_id ? toplevel->xdg_toplevel->app_id : "-", want->x, want->y, want->width,
				want->height, extents.x, extents.y, extents.width, extents.height, geo->x, geo->y, geo->width, geo->height);
		}
	}
}

// Puts the window's surface tree at (x, y) so that its geometry's corner lands there, and clips it to
// the geometry (what a client draws past it, a CSD shadow or margin, is not the window). The tree's
// own origin is already the corner of the geometry wlroots uses (xdg_surface->geometry); only a
// declared geometry that was replaced (see above) differs from it.
static void place_surface(struct toplevel *toplevel, int x, int y, const struct wlr_box *geo) {
	const struct wlr_box *used = &toplevel->xdg_toplevel->base->geometry;
	wlr_scene_node_set_position(&toplevel->scene_tree->node, x + used->x - geo->x, y + used->y - geo->y);
	// the window's own surface is the tree's first child; popups come after it and are not clipped
	struct wl_list *first = toplevel->scene_tree->children.next;
	if (first != &toplevel->scene_tree->children) {
		struct wlr_scene_node *surface = wl_container_of(first, surface, link);
		wlr_scene_subsurface_tree_set_clip(surface, geo);   // surface coordinates
	}
}

static int title_height(struct toplevel *toplevel) {
	return toplevel->frame ? frame_title_height(toplevel->frame) : 0;
}

// full screen: the window's geometry over the whole screen, no frame; a docked one only while
// its space is the one on screen (it slides with it)
static bool fullscreen_place(struct toplevel *toplevel, const struct dock_pane *pane) {
	if (!toplevel->fullscreen) return false;
	struct wlr_box box = toplevel_box(toplevel), geo;
	window_geometry(toplevel, &geo);
	wlr_scene_node_set_enabled(&toplevel->frame_tree->node, pane == NULL || pane->window_active);
	wlr_scene_node_set_position(&toplevel->frame_tree->node, box.x, box.y);
	place_surface(toplevel, 0, 0, &geo);
	return true;
}

// frame around the window's geometry; the frame centred, or at the corner when maximized
static void center_toplevel(struct toplevel *toplevel) {
	if (fullscreen_place(toplevel, NULL)) return;
	struct wlr_box box = toplevel_box(toplevel);
	struct wlr_box geo;
	window_geometry(toplevel, &geo);
	int B = frame_border(toplevel->frame), T = title_height(toplevel);
	if (toplevel->frame) frame_layout(toplevel->frame, geo.width, geo.height);
	int W = geo.width + 2 * B, H = geo.height + 2 * B + T;
	int x = toplevel->maximized ? box.x : box.x + (box.width - W) / 2;
	int y = toplevel->maximized ? box.y : box.y + (box.height - H) / 2;
	wlr_scene_node_set_position(&toplevel->frame_tree->node, x, y);
	place_surface(toplevel, B, B + T, &geo);
}

// asks a docked guest for the size of its pane; the configure's serial, or 0 when it has it
static uint32_t dock_resize(struct toplevel *toplevel, const struct dock_pane *pane) {
	struct wlr_box r;
	dock_rect(toplevel->shell, pane, &r);
	int B = frame_border(toplevel->frame), T = title_height(toplevel);
	int cw = r.width - 2 * B, ch = r.height - 2 * B - T;
	if (cw < 1 || ch < 1 || !toplevel->xdg_toplevel->base->initialized ||
			(cw == toplevel->dock_w && ch == toplevel->dock_h)) return 0;
	toplevel->dock_w = cw;
	toplevel->dock_h = ch;
	return wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, cw, ch);
}

// a docked guest sits over its pane (and shows only when its pane does); any other guest is centred
static void dock_place(struct toplevel *toplevel, const struct dock_pane *pane) {
	struct shell *shell = toplevel->shell;
	if (fullscreen_place(toplevel, pane)) return;   // its pane waits for it
	struct wlr_box r;
	dock_rect(shell, pane, &r);
	bool shown = pane->window_active && !(pane->zoomed && !pane->active) && r.width >= 160 && r.height >= 100;
	wlr_scene_node_set_enabled(&toplevel->frame_tree->node, shown);
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, !toplevel->console);
	if (toplevel->frame) {
		frame_set_console(toplevel->frame, toplevel->console);
		frame_set_maximized(toplevel->frame, pane->zoomed);
		int alone = 0;   // panes in its window: alone, or zoomed, it fills the screen
		const struct dock_state *ds = dock_get(shell->dock);
		for (int i = 0; i < ds->npanes; i++) alone += ds->panes[i].window_index == pane->window_index && !ds->panes[i].floating;
		frame_set_borderless(toplevel->frame, !pane->floating && (pane->zoomed || alone <= 1));
		frame_set_docked(toplevel->frame, true, pane->floating);
		frame_set_space(toplevel->frame, toplevel->home_window[0] != 0);
	}
	int B = frame_border(toplevel->frame), T = title_height(toplevel);
	if (r.width - 2 * B < 1 || r.height - 2 * B - T < 1) return;
	dock_resize(toplevel, pane);
	struct wlr_box geo;
	window_geometry(toplevel, &geo);
	if (toplevel->frame) frame_layout(toplevel->frame, geo.width, geo.height);
	wlr_scene_node_set_position(&toplevel->frame_tree->node, r.x, r.y);
	place_surface(toplevel, B, B + T, &geo);
}

static void place_toplevel(struct toplevel *toplevel) {
	if (toplevel->docked && toplevel->shell->dock != NULL) {
		const struct dock_pane *pane = dock_pane_by_id(toplevel->shell->dock, toplevel->pane);
		if (pane != NULL) {
			dock_place(toplevel, pane);
			return;
		}
	}
	center_toplevel(toplevel);
}

static struct toplevel *session_terminal(struct shell *shell) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->floating && !top->sheet && !top->screen_term) return top;
	}
	return NULL;
}

// Every docked app has a console: its tmux pane. Showing it hides the app (only a handle is
// left over the pane's corner) and gives the keyboard to the terminal on that pane; going back
// shows the app and gives the keyboard to it.
static void set_console(struct toplevel *toplevel, bool console) {
	if (!toplevel->docked || toplevel->console == console) return;
	struct shell *shell = toplevel->shell;
	toplevel->console = console;
	if (toplevel->ftl != NULL) wlr_foreign_toplevel_handle_v1_set_minimized(toplevel->ftl, console);
	place_toplevel(toplevel);
	if (console) {
		struct toplevel *term = session_terminal(shell);
		if (term != NULL) focus_toplevel(term);
		if (toplevel->frame) frame_set_focused(toplevel->frame, false);
	} else {
		focus_toplevel(toplevel);
	}
	dock_command(shell->dock, "select-pane", "-t", toplevel->pane, NULL);
}

// its pane is gone (or tmux is): an ordinary guest again, centred
static void undock(struct toplevel *toplevel) {
	toplevel->docked = false;
	toplevel->maximized = false;
	toplevel->console = false;
	wlr_scene_node_set_enabled(&toplevel->frame_tree->node, true);
	wlr_scene_node_set_enabled(&toplevel->scene_tree->node, true);
	if (toplevel->frame) frame_set_console(toplevel->frame, false);
	if (toplevel->frame) {
		frame_set_docked(toplevel->frame, false, false);
		frame_set_maximized(toplevel->frame, false);
	}
	wlr_xdg_toplevel_set_tiled(toplevel->xdg_toplevel, 0);
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, toplevel->restore_width, toplevel->restore_height);
	center_toplevel(toplevel);
}

static void dock_toggle_float(struct toplevel *toplevel) {
	if (toplevel->shell->dock != NULL) dock_float_pane(toplevel->shell->dock, toplevel->pane);
}

// A space of its own: tmux break-pane moves the guest's pane to a window of its own (the window
// keeps a new shell when the pane was its only one); back home, join-pane puts it next to the
// window it came from. Each switch of window slides (see the spaces below).
static void dock_toggle_space(struct toplevel *toplevel) {
	struct shell *shell = toplevel->shell;
	const struct dock_pane *pane = shell->dock ? dock_pane_by_id(shell->dock, toplevel->pane) : NULL;
	if (pane == NULL) return;
	const struct dock_state *st = dock_get(shell->dock);
	if (toplevel->home_window[0]) {
		bool home_exists = false;
		for (int i = 0; i < st->npanes; i++) {
			if (strcmp(st->panes[i].window, toplevel->home_window) == 0) home_exists = true;
		}
		if (home_exists) {
			dock_command(shell->dock, "join-pane", "-h", "-s", toplevel->pane, "-t", toplevel->home_window,
				";", "select-window", "-t", toplevel->home_window, NULL);
		}
		toplevel->home_window[0] = 0;    // its home is gone: this window is its home now
	} else {
		int in_window = 0;
		for (int i = 0; i < st->npanes; i++) {
			if (strcmp(st->panes[i].window, pane->window) == 0) in_window++;
		}
		snprintf(toplevel->home_window, sizeof toplevel->home_window, "%s", pane->window);
		if (in_window > 1) {
			dock_command(shell->dock, "break-pane", "-s", toplevel->pane, NULL);
		} else {
			dock_command(shell->dock, "split-window", "-d", "-t", toplevel->pane, ";", "break-pane", "-s", toplevel->pane, NULL);
		}
	}
	dock_refresh(shell->dock);
}

// every docked guest goes where its pane is (the ones sliding out stay with the picture), and
// the keyboard follows
static void dock_apply(struct shell *shell, const struct dock_state *st) {
	bool any = false;
	struct toplevel *top, *tmp;
	wl_list_for_each_safe(top, tmp, &shell->toplevels, link) {
		if (!top->docked) continue;
		if (top->leaving) {
			any = true;
			continue;
		}
		const struct dock_pane *pane = st->valid ? dock_pane_by_id(shell->dock, top->pane) : NULL;
		if (pane == NULL) {
			if (st->valid) undock(top);   // no answer at all (tmux gone) leaves things where they are
			continue;
		}
		any = true;
		dock_place(top, pane);
	}
	dock_sync_focus(shell, st);
	dock_poll(shell->dock, any);
}

// ---- spaces: the tmux windows of the session, side by side. When tmux switches windows the
// compositor takes a picture of the terminal at once (before foot draws the new window), and the
// picture slides out while the space on screen slides in, ease-in-out, like the Mac. ----

#define SLIDE_MS 560
#define DOTS_AFTER_MS 700

static float ease_in_out(float t) {
	return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}

// the terminal as it is now, without a copy: its current buffer, held by the picture (the
// terminal draws into new ones meanwhile; a copy of 1920x1080 costs a Pi 2 tens of ms)
static struct wlr_scene_buffer *picture_of(struct toplevel *term, struct wlr_scene_tree *parent) {
	struct wlr_surface *surface = term->xdg_toplevel->base->surface;
	if (surface->buffer == NULL) return NULL;
	struct wlr_scene_buffer *pic = wlr_scene_buffer_create(parent, &surface->buffer->base);
	if (pic == NULL) return NULL;
	wlr_scene_buffer_set_dest_size(pic, surface->current.width, surface->current.height);
	wlr_scene_buffer_set_opaque_region(pic, &surface->opaque_region);
	int x, y;
	wlr_scene_node_coords(&term->scene_tree->node, &x, &y);
	wlr_scene_node_set_position(&pic->node, x, y);
	return pic;
}

static void put_pixel(struct canvas *c, int x, int y, uint32_t rgb, float alpha) {
	if (x < 0 || y < 0 || x >= c->width || y >= c->height || alpha <= 0) return;
	if (alpha > 1) alpha = 1;
	uint32_t *p = &c->data[y * c->width + x];
	float da = ((*p >> 24) & 0xff) / 255.0f;
	float out_a = alpha + da * (1 - alpha);
	uint32_t res = 0;
	for (int sh = 0; sh < 24; sh += 8) {      // premultiplied "over"
		float sc = ((rgb >> sh) & 0xff) / 255.0f * alpha;
		float dc = ((*p >> sh) & 0xff) / 255.0f;
		res |= (uint32_t)lroundf((sc + dc * (1 - alpha)) * 255) << sh;
	}
	*p = res | (uint32_t)lroundf(out_a * 255) << 24;
}

// a filled circle with a soft edge
static void disc(struct canvas *c, float cx, float cy, float r, uint32_t rgb, float alpha) {
	for (int y = (int)(cy - r - 1); y <= (int)(cy + r + 1); y++) {
		for (int x = (int)(cx - r - 1); x <= (int)(cx + r + 1); x++) {
			float d = hypotf(x + 0.5f - cx, y + 0.5f - cy);
			float cover = r + 0.5f - d;
			if (cover > 0) put_pixel(c, x, y, rgb, alpha * (cover > 1 ? 1 : cover));
		}
	}
}

// where tmux's status line is on screen (y of its row), when tmux has said
static bool status_row(struct shell *shell, const struct dock_state *st, int *y) {
	if (!st->valid || st->cell_h <= 0) return false;
	struct wlr_box screen = screen_box(shell);
	int ox, oy;
	dock_grid_origin(shell->dock, screen.width, terminal_height(shell), &ox, &oy);
	*y = screen.y + shell->term_y + oy + (st->status_top ? 0 : st->rows - 1) * st->cell_h;
	return true;
}

// a band of a texture into a canvas the band's size (opaque), as a new picture of it
static bool band_copy(struct canvas *c, struct wlr_texture *tex, int y) {
	if (tex == NULL || y < 0 || y + c->height > (int)tex->height) return false;
	int w = c->width < (int)tex->width ? c->width : (int)tex->width;
	if (!wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
			.data = c->data, .format = DRM_FORMAT_ARGB8888, .stride = (uint32_t)c->stride,
			.src_box = {0, y, w, c->height}})) return false;
	for (size_t i = 0; i < (size_t)c->width * c->height; i++) c->data[i] |= 0xff000000u;
	canvas_commit(c);
	return true;
}

// the terminal drew again: the still status row copies its latest pixels (a band: holding the
// terminal's buffer instead would make each of its frames a new texture, a full upload)
static void status_update(struct shell *shell) {
	struct toplevel *term = terminal_toplevel(shell);
	if (shell->status == NULL || term == NULL || shell->status_seen == shell->term_commits) return;
	shell->status_seen = shell->term_commits;
	band_copy(shell->status, wlr_surface_get_texture(term->xdg_toplevel->base->surface), shell->status_row_y);
}

// The status line stays still while the spaces slide, like the Mac's menu bar: the picture of
// the outgoing space is cut above it, and the terminal's own status row is shown on top, fixed,
// copied from its live buffer (so it shows the space coming in as soon as tmux draws it).
static void status_hold(struct shell *shell, const struct dock_state *st) {
	int y;
	struct toplevel *term = terminal_toplevel(shell);
	if (shell->status != NULL || shell->snap == NULL || term == NULL || !status_row(shell, st, &y)) return;
	int tx, ty;
	wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
	tx -= shell->live->node.x;   // the space coming in waits off screen: the band stays put
	ty -= shell->live->node.y;
	// the band: the status row out to the screen's edge (an underline can reach past the cell)
	int w = shell->snap->buffer->width, h = shell->snap->buffer->height, row = y - ty;
	int b0 = st->status_top ? 0 : row, b1 = st->status_top ? row + st->cell_h : h;
	if (b0 < 0 || b1 > h || b1 <= b0) return;
	struct wlr_client_buffer *held = wlr_client_buffer_get(shell->snap->buffer);
	shell->status = canvas_create(shell->above, w, b1 - b0);
	shell->status_row_y = b0;
	shell->status_seen = shell->term_commits;   // the picture's band until the terminal draws again
	canvas_set_position(shell->status, tx, ty + b0);
	if (held == NULL || !band_copy(shell->status, held->texture, b0)) {
		canvas_destroy(shell->status);
		shell->status = NULL;
		return;
	}
	// the picture without the band
	struct wlr_scene_buffer *pic = shell->snap;
	int k0 = st->status_top ? b1 : 0, k1 = st->status_top ? h : b0;
	wlr_scene_buffer_set_source_box(pic, &(struct wlr_fbox){0, k0, w, k1 - k0});
	wlr_scene_buffer_set_dest_size(pic, w, k1 - k0);
	wlr_scene_node_set_position(&pic->node, pic->node.x, pic->node.y + k0);
}

// ---- pictures for the overview: a space as it was, small ----

static void free_pixels(pixman_image_t *image, void *data) {
	free(data);
}

// A small picture of textures drawn on the GPU, kept there: the first part fills a full_w x full_h
// frame, the others go where they are in it. A buffer with one lock (the caller's), or NULL when
// the renderer cannot. It is not read back: a read back waits for the GPU (1.2-1.5 s in the VM
// for the widgets, hundreds of ms on a Pi 2); the scene shows it, scaled, as it is.
static struct wlr_buffer *gpu_small(struct shell *shell, int full_w, int full_h,
		const struct thumb_part *parts, int n, int w, int h) {
	if (w <= 0 || h <= 0 || full_w <= 0 || full_h <= 0 || n < 1 || parts[0].tex == NULL) return NULL;
	if (wl_list_empty(&shell->outputs)) return NULL;
	struct output *out = wl_container_of(shell->outputs.next, out, link);
	if (out->wlr_output->swapchain == NULL) return NULL;
	struct wlr_buffer *buf = wlr_allocator_create_buffer(shell->allocator, w, h, &out->wlr_output->swapchain->format);
	if (buf == NULL) return NULL;
	wlr_buffer_lock(buf);
	wlr_buffer_drop(buf);   // alive while locked
	struct wlr_render_pass *pass = wlr_renderer_begin_buffer_pass(shell->renderer, buf, NULL);
	if (pass == NULL) {
		wlr_buffer_unlock(buf);
		return NULL;
	}
	double sx = (double)w / full_w, sy = (double)h / full_h;
	for (int i = 0; i < n; i++) {
		struct wlr_texture *t = parts[i].tex;
		if (t == NULL) continue;
		int x0 = (int)lround(parts[i].x * sx), y0 = (int)lround(parts[i].y * sy);
		int x1 = (int)lround((parts[i].x + (int)t->width) * sx), y1 = (int)lround((parts[i].y + (int)t->height) * sy);
		if (x1 <= x0 || y1 <= y0) continue;
		wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
			.texture = t, .dst_box = {x0, y0, x1 - x0, y1 - y0},
			.filter_mode = WLR_SCALE_FILTER_BILINEAR,
			.blend_mode = i == 0 ? WLR_RENDER_BLEND_MODE_NONE : WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
		});
	}
	if (!wlr_render_pass_submit(pass)) {
		wlr_buffer_unlock(buf);
		return NULL;
	}
	return buf;
}

// the same, read back as an image: only where pixels are needed on the CPU (a guest's frame inside
// a text preview); the read back waits for the GPU
static pixman_image_t *gpu_thumb(struct shell *shell, int full_w, int full_h,
		const struct thumb_part *parts, int n, int w, int h) {
	struct wlr_buffer *buf = gpu_small(shell, full_w, full_h, parts, n, w, h);
	if (buf == NULL) return NULL;
	pixman_image_t *img = NULL;
	struct wlr_texture *tex = wlr_texture_from_buffer(shell->renderer, buf);
	if (tex != NULL) {
		img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
		uint32_t *data = pixman_image_get_data(img);
		if (wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
				.data = data, .format = DRM_FORMAT_ARGB8888,
				.stride = (uint32_t)pixman_image_get_stride(img), .src_box = {0, 0, w, h}})) {
			for (size_t i = 0; i < (size_t)w * h; i++) data[i] |= 0xff000000u;
		} else {
			pixman_image_unref(img);
			img = NULL;
		}
		wlr_texture_destroy(tex);
	}
	wlr_buffer_unlock(buf);
	return img;
}

// a client's buffer as an opaque image (ours), or NULL
static pixman_image_t *texture_image(struct wlr_texture *tex) {
	if (tex == NULL || tex->width == 0 || tex->height == 0) return NULL;
	int w = (int)tex->width, h = (int)tex->height;
	uint32_t *data = malloc((size_t)w * h * 4);
	if (data == NULL) return NULL;
	if (!wlr_texture_read_pixels(tex, &(struct wlr_texture_read_pixels_options){
			.data = data, .format = DRM_FORMAT_ARGB8888, .stride = (uint32_t)w * 4,
			.src_box = {0, 0, w, h}})) {
		free(data);
		return NULL;
	}
	for (size_t i = 0; i < (size_t)w * h; i++) data[i] |= 0xff000000u;
	pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, data, w * 4);
	pixman_image_set_destroy_function(img, free_pixels, data);
	return img;
}

static pixman_image_t *scaled_image(pixman_image_t *src, int w) {
	int sw = pixman_image_get_width(src), shh = pixman_image_get_height(src), h = w * shh / sw;
	pixman_image_t *dst = pixman_image_create_bits(PIXMAN_a8r8g8b8, w, h, NULL, 0);
	pixman_transform_t t;
	pixman_transform_init_scale(&t, pixman_double_to_fixed((double)sw / w), pixman_double_to_fixed((double)shh / h));
	pixman_image_set_transform(src, &t);
	pixman_image_set_filter(src, PIXMAN_FILTER_GOOD, NULL, 0);
	pixman_image_composite32(PIXMAN_OP_SRC, src, NULL, dst, 0, 0, 0, 0, 0, 0, w, h);
	pixman_image_set_transform(src, NULL);
	return dst;
}

// the space on screen, small: the terminal, and the docked guests where they are over it
// the width the pictures of the spaces are kept at: OVERVIEW_THUMB_W on a small machine (a Pi 2's GPU memory
// is short), 960 px where there are 3 GiB or more; the swipe shows the next space with it
static int space_thumb_width(void) {
	static int width;
	if (width) return width;
	width = OVERVIEW_THUMB_W;
	FILE *f = fopen("/proc/meminfo", "r");
	if (f != NULL) {
		char line[128];
		long kb = 0;
		while (fgets(line, sizeof line, f)) {
			if (sscanf(line, "MemTotal: %ld kB", &kb) == 1) break;
		}
		fclose(f);
		if (kb >= 3L * 1024 * 1024) width = 960;
	}
	return width;
}

static struct wlr_buffer *space_picture(struct shell *shell) {
	struct toplevel *term = terminal_toplevel(shell);
	if (term == NULL) return NULL;
	struct wlr_texture *base = wlr_surface_get_texture(term->xdg_toplevel->base->surface);
	if (base == NULL || base->width == 0) return NULL;
	{   // on the GPU, small: the terminal, and the docked guests over it
		struct thumb_part parts[1 + DOCK_MAX_PANES] = {{base, 0, 0}};
		int n = 1, tx, ty;
		wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
		struct toplevel *top;
		wl_list_for_each_reverse(top, &shell->toplevels, link) {
			if (n == 1 + DOCK_MAX_PANES) break;
			if (!top->docked || top->console || !top->frame_tree->node.enabled ||
					top->frame_tree->node.parent != shell->live) continue;
			int gx, gy;
			wlr_scene_node_coords(&top->scene_tree->node, &gx, &gy);
			parts[n++] = (struct thumb_part){wlr_surface_get_texture(top->xdg_toplevel->base->surface), gx - tx, gy - ty};
		}
		struct wlr_buffer *small = gpu_small(shell, (int)base->width, (int)base->height, parts, n,
			space_thumb_width(), space_thumb_width() * (int)base->height / (int)base->width);
		if (small != NULL) return small;
	}
	pixman_image_t *full = texture_image(wlr_surface_get_texture(term->xdg_toplevel->base->surface));
	if (full == NULL) return NULL;
	int tx, ty;
	wlr_scene_node_coords(&term->scene_tree->node, &tx, &ty);
	struct toplevel *top;
	wl_list_for_each_reverse(top, &shell->toplevels, link) {   // bottom up, as they are stacked
		if (!top->docked || top->console || !top->frame_tree->node.enabled ||
				top->frame_tree->node.parent != shell->live) continue;
		pixman_image_t *g = texture_image(wlr_surface_get_texture(top->xdg_toplevel->base->surface));
		if (g == NULL) continue;
		int gx, gy;
		wlr_scene_node_coords(&top->scene_tree->node, &gx, &gy);
		pixman_image_composite32(PIXMAN_OP_SRC, g, NULL, full, 0, 0, 0, 0, gx - tx, gy - ty,
			pixman_image_get_width(g), pixman_image_get_height(g));
		pixman_image_unref(g);
	}
	pixman_image_t *small = scaled_image(full, space_thumb_width());
	pixman_image_unref(full);
	struct wlr_buffer *buf = image_buffer(small);
	pixman_image_unref(small);
	return buf;
}

// the dots: a pill in the middle of the status line, one dot per space, the one on screen
// lilac and larger. Not used since 0.21.2: the status line itself shows the spaces.
static void __attribute__((unused)) draw_dots(struct shell *shell, const struct dock_state *st, int count, int active) {
	if (shell->dots) {
		canvas_destroy(shell->dots);
		shell->dots = NULL;
	}
	if (count < 2) return;
	const int d = 8, gap = 10, pad = 6;
	int w = 2 * pad + count * d + (count - 1) * gap, h = 2 * pad + d;
	struct canvas *c = canvas_create(shell->above, w, h);
	canvas_clear(c);
	for (int x = 0; x < w; x++) {               // the pill: two half discs and a band
		for (int y = 0; y < h; y++) {
			float r = h / 2.0f, cx = x < r ? r : x > w - r ? w - r : x + 0.5f;
			float dist = hypotf(x + 0.5f - cx, y + 0.5f - r);
			float cover = r - dist;
			if (cover > 0) put_pixel(c, x, y, pal.surface, 0.86f * (cover > 1 ? 1 : cover));
		}
	}
	for (int i = 0; i < count; i++) {
		float cx = pad + i * (d + gap) + d / 2.0f, cy = h / 2.0f;
		if (i == active) disc(c, cx, cy, d * 0.62f, PAL_HIGHLIGHT, 1);
		else disc(c, cx, cy, d * 0.5f, PAL_MUTED, 1);
	}
	canvas_commit(c);
	struct wlr_box screen = screen_box(shell);
	int y;
	if (status_row(shell, st, &y)) y += (st->cell_h - h) / 2;
	else y = screen.y + screen.height - h - 28;
	canvas_set_position(c, screen.x + (screen.width - w) / 2, y);
	canvas_set_opacity(c, 0);
	shell->dots = c;
}

// A guest whose pane went to the space coming in moves there once it has drawn itself at the
// new size, so it never slides in stretched or cut; until then it stays with the picture.
static void slide_arrive(struct toplevel *top) {
	struct shell *shell = top->shell;
	top->arriving = false;
	top->leaving = false;
	wlr_scene_node_reparent(&top->frame_tree->node, shell->live);
	const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
	if (pane != NULL) dock_place(top, pane);
}

static void slide_go(struct shell *shell) {
	shell->slide_hold = false;
	shell->slide_start = now_ms();
	wl_event_source_timer_update(shell->slide_timer, 1);
}

static void slide_arrive_all(struct shell *shell) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->arriving) slide_arrive(top);
	}
	if (shell->slide_hold) slide_go(shell);
}

// a guest committed: if it was waiting for its new size, it may come in now
static void slide_guest_commit(struct toplevel *top) {
	if (!top->arriving || top->xdg_toplevel->base->current.configure_serial < top->arrive_serial) return;
	struct shell *shell = top->shell;
	slide_arrive(top);
	struct toplevel *other;
	wl_list_for_each(other, &shell->toplevels, link) {
		if (other->arriving) return;
	}
	if (shell->slide_hold) slide_go(shell);
}

static void set_buffer_opacity(struct wlr_scene_buffer *buffer, int sx, int sy, void *data);

static void slide_finish(struct shell *shell) {
	if (shell->slide_start && shell->frames > 0 && access("/tmp/carbonian-debug-slide", F_OK) == 0) {
		fprintf(stderr, "slide: %d frames, %.1f ms apart on average, worst %ld ms\n", shell->frames,
			(double)shell->frame_sum / shell->frames, shell->frame_worst);
	}
	shell->frames = 0;
	shell->frame_last = shell->frame_sum = shell->frame_worst = 0;
	shell->slide_pending = false;
	shell->slide_hold = false;
	shell->slide_start = 0;
	if (shell->snap) {
		wlr_scene_node_destroy(&shell->snap->node);
		shell->snap = NULL;
	}
	if (shell->status) {
		canvas_destroy(shell->status);
		shell->status = NULL;
	}
	float one = 1;   // a reduced slide faded what it held: whole again before it goes back
	wlr_scene_node_for_each_buffer(&shell->leaving->node, set_buffer_opacity, &one);
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->leaving) {
			wlr_scene_node_reparent(&top->frame_tree->node, shell->live);
			top->leaving = false;
		}
		top->arriving = false;
	}
	wlr_scene_node_set_position(&shell->leaving->node, 0, 0);
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	wlr_scene_node_set_enabled(&shell->live->node, true);
	shell->slide_from = 0;
	if (shell->dock) dock_apply(shell, dock_get(shell->dock));   // the ones that left hide now
}

static int slide_tick(void *data) {
	struct shell *shell = data;
	long now = now_ms();
	bool more = false;
	if (shell->slide_pending) {
		if (now > shell->slide_deadline) slide_finish(shell);
		else more = true;
	}
	if (shell->slide_hold) {   // a guest coming in is late with its new size: it comes as it is
		if (now > shell->slide_hold_until) slide_arrive_all(shell);
		more = true;
	}
	status_update(shell);
	if (shell->slide_start) {
		float t = anim_t(now - shell->slide_start, SLIDE_MS);
		if (t > 1) t = 1;
		float e = ease_in_out(t);
		int W = screen_box(shell).width, from = shell->slide_from;
		int out = (int)lroundf(from + (-shell->slide_dir * W - from) * e);   // a swipe left it at `from`
		if (anim_reduced) {   // no motion: the old space fades out over the new one
			float o = 1 - e;
			wlr_scene_node_for_each_buffer(&shell->leaving->node, set_buffer_opacity, &o);
			out = 0;
		}
		wlr_scene_node_set_position(&shell->leaving->node, out, 0);
		wlr_scene_node_set_position(&shell->live->node, anim_reduced ? 0 : out + shell->slide_dir * W, 0);
		if (t >= 1) slide_finish(shell);
		else more = true;
	}
	if (shell->dots) {
		long in = now - shell->dots_start, out = shell->dots_until - now;
		float a = in < 180 ? in / 180.0f : out < 350 ? out / 350.0f : 1;
		if (out <= 0) {
			canvas_destroy(shell->dots);
			shell->dots = NULL;
		} else {
			canvas_set_opacity(shell->dots, a < 0 ? 0 : a);
			more = true;
		}
	}
	if (more) wl_event_source_timer_update(shell->slide_timer, 16);
	return 0;
}

// tmux said the session switched windows: the picture now, the direction with the answer
static void slide_begin(void *data) {
	struct shell *shell = data;
	if (access("/tmp/carbonian-debug-slide", F_OK) == 0) {
		fprintf(stderr, "slide_begin: window %d, pending %d, start %ld\n", shell->window_index,
			shell->slide_pending, shell->slide_start);
	}
	if (shell->greeter != NULL) return;
	if (shell->slide_pending || shell->slide_hold || shell->slide_start) slide_finish(shell);   // a switch on a switch
	struct toplevel *term = terminal_toplevel(shell);
	if (term == NULL) return;
	// the session just began: the terminal is still fading in, and a slide would show a picture of
	// it at full strength over the fade (it blinked); the first window needs no slide
	if (term->fade != NULL) return;
	// a swipe may have the space part way out: the picture is taken where it would be at rest,
	// and the outgoing side starts where the space was
	shell->slide_from = shell->live->node.x;
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	if (shell->overview == NULL && shell->frame_font != NULL) {
		shell->overview = overview_create(wl_display_get_event_loop(shell->display), shell->above, shell->frame_font);
	}
	if (shell->overview != NULL && shell->window_index >= 0) {   // for the overview: as it was left
		overview_keep(shell->overview, shell->window_index, space_picture(shell));
	}
	if (shell->swipe_timer) wl_event_source_timer_update(shell->swipe_timer, 0);
	swipe_peek_hide(shell);
	wlr_scene_node_set_position(&shell->live->node, 0, 0);
	wlr_scene_node_set_position(&shell->leaving->node, shell->slide_from, 0);
	shell->snap = picture_of(term, shell->leaving);
	if (shell->snap == NULL) {
		wlr_scene_node_set_position(&shell->leaving->node, 0, 0);
		shell->slide_from = 0;
		return;
	}
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {   // the guests on screen go with the picture
		if (access("/tmp/carbonian-debug-slide", F_OK) == 0 && top->docked) {
			fprintf(stderr, "slide_begin guest %s: enabled %d, in live %d\n", top->pane,
				top->frame_tree->node.enabled, top->frame_tree->node.parent == shell->live);
		}
		if (top->docked && top->frame_tree->node.enabled && top->frame_tree->node.parent == shell->live) {
			wlr_scene_node_reparent(&top->frame_tree->node, shell->leaving);
			top->leaving = true;
		}
	}
	wlr_scene_node_set_enabled(&shell->live->node, false);   // the picture covers until we know the way
	shell->slide_pending = true;
	shell->slide_deadline = now_ms() + 300;
	wl_event_source_timer_update(shell->slide_timer, 16);
}

// with tmux's answer: which window is on screen now, so which way to slide
static void slide_follow(struct shell *shell, const struct dock_state *st) {
	if (!st->valid) return;
	int active = -1, count = 0, pos = 0;
	int seen[DOCK_MAX_PANES];
	for (int i = 0; i < st->npanes; i++) {
		if (st->panes[i].window_active) active = st->panes[i].window_index;
		bool dup = false;
		for (int j = 0; j < count; j++) dup |= seen[j] == st->panes[i].window_index;
		if (!dup) seen[count++] = st->panes[i].window_index;
	}
	for (int j = 0; j < count; j++) pos += seen[j] < active;
	int before = shell->window_index;
	shell->window_index = active;
	if (access("/tmp/carbonian-debug-slide", F_OK) == 0 && shell->slide_pending) {
		fprintf(stderr, "slide_follow: %d -> %d\n", before, active);
	}
	if (!shell->slide_pending) return;
	if (before < 0 || active < 0 || active == before) {
		slide_finish(shell);
		return;
	}
	shell->slide_pending = false;
	shell->slide_dir = active > before ? 1 : -1;
	// a guest whose pane went to the new window (a space of its own, or home) comes in with it,
	// once it has its new size: the slide waits for it (a little)
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (!top->leaving) continue;
		const struct dock_pane *pane = dock_pane_by_id(shell->dock, top->pane);
		if (pane == NULL || !pane->window_active) continue;
		uint32_t serial = dock_resize(top, pane);
		if (serial == 0) {
			slide_arrive(top);
		} else {
			top->arriving = true;
			top->arrive_serial = serial;
			shell->slide_hold = true;
		}
	}
	int W = screen_box(shell).width;
	wlr_scene_node_set_position(&shell->live->node, shell->slide_dir * W, 0);   // off screen yet
	wlr_scene_node_set_enabled(&shell->live->node, true);
	status_hold(shell, st);
	(void)pos;   // the dots (draw_dots) are off: the status line shows the spaces already
	shell->dots_start = now_ms();
	shell->dots_until = shell->dots_start + SLIDE_MS + DOTS_AFTER_MS + 250;
	if (shell->slide_hold) {
		shell->slide_hold_until = now_ms() + 250;
		wl_event_source_timer_update(shell->slide_timer, 1);
	} else {
		slide_go(shell);
	}
}

// the terminal takes whole rows (tmux's cell height), and the bar's colour fills what is left under it
static void terminal_fit(struct shell *shell) {
	struct toplevel *term = terminal_toplevel(shell);
	if (term == NULL || shell->dock == NULL || shell->bar_fill == NULL) return;
	const struct dock_state *st = dock_get(shell->dock);
	struct wlr_box box = screen_box(shell);
	int avail = box.height - margin_bottom(), h = avail;
	if (st->valid && st->cell_h > 0 && (int)(avail / st->cell_h) > 0) h = (int)lround((int)(avail / st->cell_h) * st->cell_h);
	int y = avail > h ? avail - h : 0;   // the leftover above the first row: the bar stays at the bottom
	if (h != shell->term_h || y != shell->term_y) {
		shell->term_h = h;
		shell->term_y = y;
		if (term->xdg_toplevel->base->initialized) wlr_xdg_toplevel_set_size(term->xdg_toplevel, box.width, h);
		wlr_scene_node_set_position(&term->frame_tree->node, box.x, box.y + y);
	}
	wlr_scene_rect_set_size(shell->bar_fill, box.width, box.height > y + h ? box.height - y - h : 0);
	wlr_scene_node_set_position(&shell->bar_fill->node, box.x, box.y + y + h);
}

// tmux answered: the guests go where their panes are, and a switch of window slides
static void shell_dock_update(void *data, const struct dock_state *st) {
	struct shell *shell = data;
	terminal_fit(shell);
	dock_apply(shell, st);
	slide_follow(shell, st);
	if (shell->handles != NULL) pane_handles_new_layout(shell->handles);
	handles_follow(shell);
	if (shell->seat->pointer_state.focused_surface == NULL) process_cursor_motion(shell, (uint32_t)now_ms());
}

static void toggle_maximize(struct toplevel *toplevel) {
	if (toplevel->docked) {   // the tmux zoom
		dock_command(toplevel->shell->dock, "resize-pane", "-Z", "-t", toplevel->pane, NULL);
		dock_refresh(toplevel->shell->dock);
		return;
	}
	if (!toplevel->floating) return;
	struct wlr_box box = toplevel_box(toplevel);
	int B = frame_border(toplevel->frame), T = title_height(toplevel);
	toplevel->maximized = !toplevel->maximized;
	wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, toplevel->maximized);
	if (toplevel->maximized) {
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width - 2 * B, box.height - 2 * B - T);
	} else {
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, toplevel->restore_width, toplevel->restore_height);
	}
	if (toplevel->frame) frame_set_maximized(toplevel->frame, toplevel->maximized);
}

// ---- the terminal fades in: the login screen faded out to the same background, and the
// console in between shows that colour too (cleared, palette entry 0), so nothing flashes ----

#define FADE_IN_MS 350

static long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void set_buffer_opacity(struct wlr_scene_buffer *buffer, int sx, int sy, void *data) {
	wlr_scene_buffer_set_opacity(buffer, *(float *)data);
}

static int fade_step(void *data) {
	struct toplevel *toplevel = data;
	float t = anim_t(now_ms() - toplevel->fade_start, FADE_IN_MS);
	if (t > 1) t = 1;
	float o = t * t * (3 - 2 * t);   // smoothstep
	wlr_scene_node_for_each_buffer(&toplevel->scene_tree->node, set_buffer_opacity, &o);
	if (t < 1) {
		wl_event_source_timer_update(toplevel->fade, 16);
	} else {
		wl_event_source_remove(toplevel->fade);
		toplevel->fade = NULL;
	}
	return 0;
}

static void start_fade_in(struct toplevel *toplevel) {
	float zero = 0;
	wlr_scene_node_for_each_buffer(&toplevel->scene_tree->node, set_buffer_opacity, &zero);
	toplevel->fade_start = now_ms();
	toplevel->fade = wl_event_loop_add_timer(wl_display_get_event_loop(toplevel->shell->display), fade_step, toplevel);
	wl_event_source_timer_update(toplevel->fade, 16);
}

static long startup_t0;
static int startup_probe = -1;   // -1: not asked yet
static void startup_mark(const char *what) {
	if (startup_probe < 0) startup_probe = access("/tmp/carbonian-debug-startup", F_OK) == 0;
	if (!startup_probe) return;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	long now = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
	fprintf(stderr, "startup +%ld ms: %s\n", now - startup_t0, what);
}

// ---- foreign toplevel management: bars, switchers and docks made by others see the windows,
// bring one forward, close it, minimize it (to its pane's console) ----

static void ftl_request_activate(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, ftl_activate);
	if (toplevel->console) set_console(toplevel, false);
	focus_toplevel(toplevel);
}

static void ftl_request_close(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, ftl_close);
	wlr_xdg_toplevel_send_close(toplevel->xdg_toplevel);
}

static void ftl_request_minimize(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, ftl_minimize);
	struct wlr_foreign_toplevel_handle_v1_minimized_event *event = data;
	set_console(toplevel, event->minimized);
}

static void toplevel_set_app_id(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, set_app_id);
	if (toplevel->ftl != NULL && toplevel->xdg_toplevel->app_id != NULL) {
		wlr_foreign_toplevel_handle_v1_set_app_id(toplevel->ftl, toplevel->xdg_toplevel->app_id);
	}
}

static void ftl_create(struct toplevel *toplevel) {
	if (toplevel->shell->ftl_manager == NULL || toplevel->ftl != NULL || toplevel->sheet || toplevel->screen_term) return;
	toplevel->ftl = wlr_foreign_toplevel_handle_v1_create(toplevel->shell->ftl_manager);
	if (toplevel->ftl == NULL) return;
	if (toplevel->xdg_toplevel->title != NULL) wlr_foreign_toplevel_handle_v1_set_title(toplevel->ftl, toplevel->xdg_toplevel->title);
	if (toplevel->xdg_toplevel->app_id != NULL) wlr_foreign_toplevel_handle_v1_set_app_id(toplevel->ftl, toplevel->xdg_toplevel->app_id);
	wlr_foreign_toplevel_handle_v1_set_minimized(toplevel->ftl, toplevel->console);
	toplevel->ftl_activate.notify = ftl_request_activate;
	wl_signal_add(&toplevel->ftl->events.request_activate, &toplevel->ftl_activate);
	toplevel->ftl_close.notify = ftl_request_close;
	wl_signal_add(&toplevel->ftl->events.request_close, &toplevel->ftl_close);
	toplevel->ftl_minimize.notify = ftl_request_minimize;
	wl_signal_add(&toplevel->ftl->events.request_minimize, &toplevel->ftl_minimize);
}

// no listener may be left on a handle that goes (wlroots 0.20 asserts it)
static void ftl_destroy(struct toplevel *toplevel) {
	if (toplevel->ftl == NULL) return;
	wl_list_remove(&toplevel->ftl_activate.link);
	wl_list_remove(&toplevel->ftl_close.link);
	wl_list_remove(&toplevel->ftl_minimize.link);
	wlr_foreign_toplevel_handle_v1_destroy(toplevel->ftl);
	toplevel->ftl = NULL;
}

// ---- window rules: rules.conf, `rule PATTERN ACTION`, the user's first (~/.config/carbonian), then
// /etc/carbonian; the first rule that matches a new window wins. PATTERN is a glob on the app_id,
// or title:GLOB on the title; ACTION is space (a space of its own), fullscreen, or console (starts
// minimized, in its pane's console) ----

static void rules_load(struct shell *shell) {
	shell->nrules = 0;
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char user[512] = "";
	if (xdg && xdg[0]) snprintf(user, sizeof user, "%s/carbonian/rules.conf", xdg);
	else if (home) snprintf(user, sizeof user, "%s/.config/carbonian/rules.conf", home);
	const char *files[] = {user, "/etc/carbonian/rules.conf"};
	for (int i = 0; i < 2; i++) {
		FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
		if (f == NULL) continue;
		char line[300];
		while (fgets(line, sizeof line, f) && shell->nrules < MAX_RULES) {
			char key[16], pat[96], act[16];
			if (line[0] == '#' || sscanf(line, "%15s %95s %15s", key, pat, act) != 3 || strcmp(key, "rule") != 0) continue;
			struct window_rule *r = &shell->rules[shell->nrules];
			if (strncmp(pat, "title:", 6) == 0) { r->title = true; snprintf(r->pat, sizeof r->pat, "%s", pat + 6); }
			else { r->title = false; snprintf(r->pat, sizeof r->pat, "%s", pat); }
			if (strcmp(act, "space") == 0) r->action = RULE_SPACE;
			else if (strcmp(act, "fullscreen") == 0) r->action = RULE_FULLSCREEN;
			else if (strcmp(act, "console") == 0) r->action = RULE_CONSOLE;
			else if (strcmp(act, "keys") == 0) r->action = RULE_KEYS;
			else continue;
			shell->nrules++;
		}
		fclose(f);
	}
}

static bool rule_matches(const struct window_rule *r, struct toplevel *toplevel) {
	const char *what = r->title ? toplevel->xdg_toplevel->title : toplevel->xdg_toplevel->app_id;
	if (what == NULL) return false;
	char lw[200], lp[96];   // the match ignores case
	snprintf(lw, sizeof lw, "%s", what);
	snprintf(lp, sizeof lp, "%s", r->pat);
	for (char *c = lw; *c; c++) *c = (char)tolower((unsigned char)*c);
	for (char *c = lp; *c; c++) *c = (char)tolower((unsigned char)*c);
	return fnmatch(lp, lw, 0) == 0;
}

// `rule PATTERN keys`: the app keeps the tmux prefix (Ctrl+B) for itself; Alt+key stays tmux's
static bool rules_keep_prefix(struct toplevel *toplevel) {
	struct shell *shell = toplevel->shell;
	for (int i = 0; i < shell->nrules; i++) {
		if (shell->rules[i].action == RULE_KEYS && rule_matches(&shell->rules[i], toplevel)) return true;
	}
	return false;
}

static void rules_apply(struct toplevel *toplevel) {
	struct shell *shell = toplevel->shell;
	for (int i = 0; i < shell->nrules; i++) {
		const struct window_rule *r = &shell->rules[i];
		if (r->action == RULE_KEYS || !rule_matches(r, toplevel)) continue;
		switch (r->action) {
		case RULE_SPACE: if (toplevel->docked && toplevel->home_window[0] == 0) dock_toggle_space(toplevel); break;
		case RULE_FULLSCREEN: set_fullscreen(toplevel, true); break;
		case RULE_CONSOLE: set_console(toplevel, true); break;
		}
		return;
	}
}

static void toplevel_map(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, map);
	static bool first_terminal = true;
	if (!toplevel->floating && !toplevel->sheet && !toplevel->screen_term && first_terminal) {
		first_terminal = false;
		startup_mark("the terminal's first frame (mapped)");
		start_fade_in(toplevel);
	}
	if (toplevel->floating) {
		place_toplevel(toplevel);
	}
	wl_list_insert(&toplevel->shell->toplevels, &toplevel->link);
	if (toplevel->sheet) {
		startup_mark(toplevel->sheet == &toplevel->shell->drawer ? "panel mapped: drawer" :
			toplevel->sheet == &toplevel->shell->widgets ? "panel mapped: widgets" :
			toplevel->sheet == &toplevel->shell->quick ? "panel mapped: quick" : "panel mapped: launcher");
		sheet_mapped(toplevel);
		return;
	}
	if (toplevel->screen_term) return;   // it shows; the keyboard stays where it is (a click gives it)
	ftl_create(toplevel);
	focus_toplevel(toplevel);
	if (toplevel->docked) dock_refresh(toplevel->shell->dock);
}

static void toplevel_unmap(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, unmap);
	ftl_destroy(toplevel);
	wl_list_remove(&toplevel->link);
	wl_list_init(&toplevel->link);   // a later wl_list_remove (a second unmap, a focus) is then harmless
	if (toplevel->sheet) sheet_gone(toplevel);
	// give the keyboard to the next one down that shows (not an app behind its console)
	struct toplevel *next;
	wl_list_for_each(next, &toplevel->shell->toplevels, link) {
		if (!next->console) {
			focus_toplevel(next);
			break;
		}
	}
}

// Does the client draw its own title bar? The protocols say: it chose client-side in the KDE
// server-decoration protocol, or its window geometry starts inside its buffer (a shadow).
// Never which app it is (docs/vision.md, principle 8).
static bool client_draws_bar(struct toplevel *toplevel) {
	struct wlr_surface *surface = toplevel->xdg_toplevel->base->surface;
	struct wlr_server_decoration *deco;
	wl_list_for_each(deco, &toplevel->shell->server_decorations->decorations, link) {
		if (deco->surface == surface) {
			if (deco->mode == WLR_SERVER_DECORATION_MANAGER_MODE_CLIENT) return true;
			break;
		}
	}
	struct wlr_box geo;
	window_geometry(toplevel, &geo);
	return geo.x > 0 || geo.y > 0;
}

// the app's own minimize: back to its pane's console
static void toplevel_request_minimize(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, request_minimize);
	set_console(toplevel, true);
}

static void toplevel_commit(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, commit);
	if (!toplevel->floating && !toplevel->sheet && !toplevel->screen_term) toplevel->shell->term_commits++;
	if (toplevel->screen != NULL && toplevel->screen->slide_waiting) screen_slide_frame(toplevel->screen);
	if (toplevel->xdg_toplevel->base->initial_commit) {
		toplevel->out = focus_screen(toplevel->shell);
		struct wlr_box box = toplevel_box(toplevel);
		pid_t pid = 0;
		wl_client_get_credentials(wl_resource_get_client(toplevel->xdg_toplevel->resource), &pid, NULL, NULL);
		toplevel->floating = toplevel->shell->child != 0 && pid != toplevel->shell->child;
		struct output *so;
		wl_list_for_each(so, &toplevel->shell->outputs, link) {
			if (so->term_pid != 0 && so->term_pid == pid && so->term == NULL) {
				toplevel->screen = so;
				toplevel->screen_term = true;
				so->term = toplevel;
				toplevel->floating = false;
			}
		}
		if (toplevel->screen != NULL || !toplevel->floating) toplevel->out = NULL;
		if (toplevel->screen != NULL) {   // full size on its screen, in its own tree: no slide moves it
			struct wlr_box b = {0};
			wlr_output_layout_get_box(toplevel->shell->output_layout, toplevel->screen->wlr_output, &b);
			wlr_scene_node_reparent(&toplevel->frame_tree->node, toplevel->shell->others);
			wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, true);
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, b.width, b.height);
			wlr_scene_node_set_position(&toplevel->frame_tree->node, b.x, b.y);
			return;
		}
		struct sheet *sheet = sheet_of_pid(toplevel->shell, pid);
		if (sheet != NULL) {
			sheet_configure(sheet, toplevel);
		} else if (toplevel->floating) {
			if (toplevel->shell->frame_font != NULL) {
				toplevel->frame = frame_create(toplevel->frame_tree, toplevel->shell->frame_font,
					wl_display_get_event_loop(toplevel->shell->display));
				frame_set_title(toplevel->frame, toplevel->xdg_toplevel->title);
			}
			// the whole frame takes half the screen's area
			int B = frame_border(toplevel->frame), T = title_height(toplevel);
			toplevel->restore_width = (int)(box.width * GUEST_SIDE) - 2 * B;
			toplevel->restore_height = (int)(box.height * GUEST_SIDE) - 2 * B - T;
			int init_w = toplevel->restore_width, init_h = toplevel->restore_height;
			// a dialog (it has a parent, or its size is fixed: a message box, a question) keeps the
			// size it asks for, centred, and is not docked: it is a moment, not a pane's app
			struct wlr_xdg_toplevel_state *cur = &toplevel->xdg_toplevel->current;
			bool dialog = toplevel->xdg_toplevel->parent != NULL ||
				wlr_xdg_dialog_v1_try_from_wlr_xdg_toplevel(toplevel->xdg_toplevel) != NULL || (cur->min_width > 0 &&
				cur->min_width == cur->max_width && cur->min_height == cur->max_height);
			if (dialog) {
				init_w = init_h = 0;      // the client's own size
				toplevel->restore_width = toplevel->restore_height = 0;
				if (toplevel->frame != NULL) frame_set_dialog(toplevel->frame, true);
			}
			if (!dialog && toplevel->out == NULL && toplevel->frame != NULL && toplevel->shell->dock != NULL &&
					dock_refresh_sync(toplevel->shell->dock)) {
				// started from a tmux pane? then it lives there
				const struct dock_pane *pane = dock_find_pane(toplevel->shell->dock, pid);
				// one guest per pane: an app's second window (a dialog GTK names late, a palette)
				// floats over it instead
				struct toplevel *held;
				wl_list_for_each(held, &toplevel->shell->toplevels, link) {
					if (pane != NULL && held != toplevel && held->docked && strcmp(held->pane, pane->id) == 0) pane = NULL;
				}
				if (pane != NULL) {
					struct wlr_box r;
					dock_rect(toplevel->shell, pane, &r);
					toplevel->docked = true;
					snprintf(toplevel->pane, sizeof toplevel->pane, "%s", pane->id);
					wlr_xdg_toplevel_set_tiled(toplevel->xdg_toplevel, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
					if (r.width - 2 * B > 0 && r.height - 2 * B - T > 0) {
						init_w = r.width - 2 * B;
						init_h = r.height - 2 * B - T;
					}
					toplevel->dock_w = init_w;
					toplevel->dock_h = init_h;
				}
			}
			wlr_log(WLR_DEBUG, "guest \"%s\" (pid %d): %s%s, %dx%d", toplevel->xdg_toplevel->title ? toplevel->xdg_toplevel->title : "",
				(int)pid, dialog ? "dialog" : "window", toplevel->docked ? ", docked" : "", init_w, init_h);
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, init_w, init_h);
			if (!toplevel->docked) {   // a guest of its own does not belong to a space
				wlr_scene_node_reparent(&toplevel->frame_tree->node, toplevel->shell->above);
			}
			if (toplevel->xdg_toplevel->requested.fullscreen) set_fullscreen(toplevel, true);
			rules_apply(toplevel);
		} else {
			wlr_xdg_toplevel_set_maximized(toplevel->xdg_toplevel, true);
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width, terminal_height(toplevel->shell));
			wlr_scene_node_set_position(&toplevel->frame_tree->node, box.x, box.y + toplevel->shell->term_y);
		}
	} else if (toplevel->floating && toplevel->xdg_toplevel->base->surface->mapped) {
		// a dialog known only after the first commit: a fixed size declared late (GIMP's splash and
		// welcome), or a parent (wlroots drops one named before the parent is mapped): out of the
		// pane, at its own size, centred over everything
		struct wlr_xdg_toplevel_state *cur = &toplevel->xdg_toplevel->current;
		if (toplevel->docked && (toplevel->xdg_toplevel->parent != NULL ||
				wlr_xdg_dialog_v1_try_from_wlr_xdg_toplevel(toplevel->xdg_toplevel) != NULL || (cur->min_width > 0 &&
				cur->min_width == cur->max_width && cur->min_height == cur->max_height))) {
			undock(toplevel);
			toplevel->restore_width = toplevel->restore_height = 0;
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, 0, 0);
			if (toplevel->frame != NULL) frame_set_dialog(toplevel->frame, true);
			wlr_scene_node_reparent(&toplevel->frame_tree->node, toplevel->shell->above);
			wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
		}
		slide_guest_commit(toplevel);
		if (toplevel->arriving) return;   // stays as it was, with the picture, until it has its size
		if (toplevel->frame != NULL && client_draws_bar(toplevel) != frame_minimal(toplevel->frame)) {
			frame_set_minimal(toplevel->frame, !frame_minimal(toplevel->frame));
		}
		place_toplevel(toplevel);   // it may have picked another size
	}
}

static void toplevel_request_state(struct wl_listener *listener, void *data) {
	// the terminal is always full screen: it gets the same configure again
	struct toplevel *toplevel = wl_container_of(listener, toplevel, request_maximize);
	if (toplevel->docked) {   // the pane decides the size; the app's own maximize is the tmux zoom
		const struct dock_pane *pane = dock_pane_by_id(toplevel->shell->dock, toplevel->pane);
		if (pane != NULL && toplevel->xdg_toplevel->requested.maximized != pane->zoomed) {
			toggle_maximize(toplevel);
		}
		if (toplevel->xdg_toplevel->base->initialized) wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
		return;
	}
	if (toplevel->floating && toplevel->xdg_toplevel->base->initialized &&
			toplevel->xdg_toplevel->requested.maximized != toplevel->maximized) {
		toggle_maximize(toplevel);
		return;
	}
	if (toplevel->xdg_toplevel->base->initialized) {
		wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
	}
}

// Full screen, as the app asks (a game, a video), the way a Mac does it: a docked app goes to a
// space of its own, to the right, and takes the whole screen there, status line included; the
// other spaces are still there (Super+Left/Right, Alt+1..9) and it slides with its own. Back, it
// goes home next to the panes it left, its pane's size again. A guest of its own has no space:
// it covers the screen, over everything, until it comes back. The session's terminal is always
// full screen already.
static void set_fullscreen(struct toplevel *toplevel, bool on) {
	struct shell *shell = toplevel->shell;
	if (!toplevel->floating || toplevel->sheet || toplevel->fullscreen == on) {
		if (toplevel->xdg_toplevel->base->initialized) wlr_xdg_surface_schedule_configure(toplevel->xdg_toplevel->base);
		return;
	}
	toplevel->fullscreen = on;
	wlr_xdg_toplevel_set_fullscreen(toplevel->xdg_toplevel, on);
	if (toplevel->frame) frame_set_hidden(toplevel->frame, on);
	const struct dock_pane *pane = toplevel->docked && shell->dock ? dock_pane_by_id(shell->dock, toplevel->pane) : NULL;
	if (on) {
		struct wlr_box box = toplevel_box(toplevel);
		if (pane != NULL) {
			if (pane->home[0] == 0 && toplevel->home_window[0] == 0) {   // not in a space of its own yet
				dock_space_pane(shell->dock, toplevel->pane);
				toplevel->fs_spaced = true;
			}
		} else {
			toplevel->fs_from = toplevel->frame_tree->node.parent;
			wlr_scene_node_reparent(&toplevel->frame_tree->node, shell->above);
			wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
		}
		wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width, box.height);
	} else {
		if (toplevel->fs_from) wlr_scene_node_reparent(&toplevel->frame_tree->node, toplevel->fs_from);
		toplevel->fs_from = NULL;
		if (toplevel->docked) {
			if (toplevel->fs_spaced && pane != NULL && pane->home[0]) dock_space_pane(shell->dock, toplevel->pane);
			toplevel->fs_spaced = false;
			toplevel->dock_w = toplevel->dock_h = 0;   // its pane's size again (dock_place asks)
		} else if (toplevel->maximized) {
			struct wlr_box box = toplevel_box(toplevel);
			int B = frame_border(toplevel->frame), T = title_height(toplevel);
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, box.width - 2 * B, box.height - 2 * B - T);
		} else {
			wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, toplevel->restore_width, toplevel->restore_height);
		}
	}
	place_toplevel(toplevel);
	if (toplevel->xdg_toplevel->base->surface->mapped) focus_toplevel(toplevel);
}

static void toplevel_request_fullscreen(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, request_fullscreen);
	if (!toplevel->xdg_toplevel->base->initialized) return;   // the initial commit sees to it
	struct wlr_output *want = toplevel->xdg_toplevel->requested.fullscreen_output;
	if (want != NULL && toplevel->floating && !toplevel->docked) {
		struct output *o;
		wl_list_for_each(o, &toplevel->shell->outputs, link) {
			if (o->wlr_output == want) toplevel->out = o == toplevel->shell->primary ? NULL : o;
		}
	}
	set_fullscreen(toplevel, toplevel->xdg_toplevel->requested.fullscreen);
}

static void toplevel_set_title(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, set_title);
	if (toplevel->frame) frame_set_title(toplevel->frame, toplevel->xdg_toplevel->title);
	if (toplevel->ftl != NULL && toplevel->xdg_toplevel->title != NULL) wlr_foreign_toplevel_handle_v1_set_title(toplevel->ftl, toplevel->xdg_toplevel->title);
}

static void toplevel_destroy(struct wl_listener *listener, void *data) {
	struct toplevel *toplevel = wl_container_of(listener, toplevel, destroy);
	if (toplevel->screen != NULL) {
		toplevel->screen->term = NULL;
		toplevel->screen->term_pid = 0;
	}
	ftl_destroy(toplevel);
	wl_list_remove(&toplevel->set_title.link);
	wl_list_remove(&toplevel->set_app_id.link);
	if (toplevel->fade) wl_event_source_remove(toplevel->fade);
	// every panel, the hot spot and the monitor too: one left pointing at a freed toplevel is read at the next open
	struct sheet *sheets[] = {&toplevel->shell->drawer, &toplevel->shell->widgets, &toplevel->shell->quick,
		&toplevel->shell->launcher, &toplevel->shell->hotspot, &toplevel->shell->monitor};
	for (int i = 0; i < 6; i++) {
		if (sheets[i]->top == toplevel) sheets[i]->top = NULL;   // gone before it mapped
		if (sheets[i]->back == toplevel) sheets[i]->back = NULL;
	}
	if (toplevel->shell->hover_top == toplevel) toplevel->shell->hover_top = NULL;
	frame_destroy(toplevel->frame);
	wlr_scene_node_destroy(&toplevel->frame_tree->node);
	wl_list_remove(&toplevel->map.link);
	wl_list_remove(&toplevel->unmap.link);
	wl_list_remove(&toplevel->commit.link);
	wl_list_remove(&toplevel->destroy.link);
	wl_list_remove(&toplevel->request_maximize.link);
	wl_list_remove(&toplevel->request_fullscreen.link);
	wl_list_remove(&toplevel->request_minimize.link);
	free(toplevel);
}

static void handle_new_toplevel(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, new_toplevel);
	struct wlr_xdg_toplevel *xdg_toplevel = data;

	struct toplevel *toplevel = calloc(1, sizeof(*toplevel));
	toplevel->shell = shell;
	wl_list_init(&toplevel->link);   // in the windows' list only while mapped; never a zeroed link
	toplevel->xdg_toplevel = xdg_toplevel;
	toplevel->frame_tree = wlr_scene_tree_create(shell->live);
	toplevel->frame_tree->node.data = toplevel;
	toplevel->scene_tree = wlr_scene_xdg_surface_create(toplevel->frame_tree, xdg_toplevel->base);
	toplevel->scene_tree->node.data = toplevel;
	xdg_toplevel->base->data = toplevel->scene_tree;

	toplevel->map.notify = toplevel_map;
	wl_signal_add(&xdg_toplevel->base->surface->events.map, &toplevel->map);
	toplevel->unmap.notify = toplevel_unmap;
	wl_signal_add(&xdg_toplevel->base->surface->events.unmap, &toplevel->unmap);
	toplevel->commit.notify = toplevel_commit;
	wl_signal_add(&xdg_toplevel->base->surface->events.commit, &toplevel->commit);
	toplevel->destroy.notify = toplevel_destroy;
	wl_signal_add(&xdg_toplevel->events.destroy, &toplevel->destroy);
	toplevel->set_title.notify = toplevel_set_title;
	wl_signal_add(&xdg_toplevel->events.set_title, &toplevel->set_title);
	toplevel->set_app_id.notify = toplevel_set_app_id;
	wl_signal_add(&xdg_toplevel->events.set_app_id, &toplevel->set_app_id);
	toplevel->request_maximize.notify = toplevel_request_state;
	wl_signal_add(&xdg_toplevel->events.request_maximize, &toplevel->request_maximize);
	toplevel->request_fullscreen.notify = toplevel_request_fullscreen;
	wl_signal_add(&xdg_toplevel->events.request_fullscreen, &toplevel->request_fullscreen);
	toplevel->request_minimize.notify = toplevel_request_minimize;
	wl_signal_add(&xdg_toplevel->events.request_minimize, &toplevel->request_minimize);
}

// the toplevel a popup (or a popup of a popup) belongs to
static struct toplevel *popup_toplevel(struct wlr_xdg_popup *popup) {
	struct wlr_xdg_surface *xs = wlr_xdg_surface_try_from_wlr_surface(popup->parent);
	while (xs != NULL && xs->role == WLR_XDG_SURFACE_ROLE_POPUP && xs->popup != NULL) {
		xs = wlr_xdg_surface_try_from_wlr_surface(xs->popup->parent);
	}
	if (xs == NULL || xs->role != WLR_XDG_SURFACE_ROLE_TOPLEVEL || xs->data == NULL) return NULL;
	return ((struct wlr_scene_tree *)xs->data)->node.data;
}

static void popup_commit(struct wl_listener *listener, void *data) {
	struct popup *popup = wl_container_of(listener, popup, commit);
	if (popup->xdg_popup->base->initial_commit) {
		// menus and pickers stay on screen: flipped or slid back inside it (the box is in the
		// toplevel's window coordinates)
		struct toplevel *top = popup_toplevel(popup->xdg_popup);
		if (top != NULL) {
			struct wlr_box box = toplevel_box(top);
			int x, y;
			wlr_scene_node_coords(&top->scene_tree->node, &x, &y);
			box.x -= x;   // the tree's origin is the geometry's corner
			box.y -= y;
			wlr_xdg_popup_unconstrain_from_box(popup->xdg_popup, &box);
		}
		wlr_xdg_surface_schedule_configure(popup->xdg_popup->base);
	}
}

// a client asks for another of its windows to get the keyboard (xdg-activation: a link opened
// from the terminal raises the browser): the shell brings it, and its tmux pane
static void request_activate(struct wl_listener *listener, void *data) {
	struct shell *shell = wl_container_of(listener, shell, request_activate);
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	struct wlr_xdg_toplevel *xt = wlr_xdg_toplevel_try_from_wlr_surface(event->surface);
	if (xt == NULL || xt->base->data == NULL || !xt->base->surface->mapped) return;
	struct toplevel *top = ((struct wlr_scene_tree *)xt->base->data)->node.data;
	if (top == NULL) return;
	if (top->console) set_console(top, false);
	focus_toplevel(top);
	if (top->docked && shell->dock != NULL) {
		dock_command(shell->dock, "select-window", "-t", top->pane, ";", "select-pane", "-t", top->pane, NULL);
	}
}

static void popup_destroy(struct wl_listener *listener, void *data) {
	struct popup *popup = wl_container_of(listener, popup, destroy);
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	free(popup);
}

static void handle_new_popup(struct wl_listener *listener, void *data) {
	struct wlr_xdg_popup *xdg_popup = data;
	struct popup *popup = calloc(1, sizeof(*popup));
	popup->xdg_popup = xdg_popup;
	struct wlr_xdg_surface *parent = wlr_xdg_surface_try_from_wlr_surface(xdg_popup->parent);
	assert(parent != NULL);
	struct wlr_scene_tree *parent_tree = parent->data;
	xdg_popup->base->data = wlr_scene_xdg_surface_create(parent_tree, xdg_popup->base);
	popup->commit.notify = popup_commit;
	wl_signal_add(&xdg_popup->base->surface->events.commit, &popup->commit);
	popup->destroy.notify = popup_destroy;
	wl_signal_add(&xdg_popup->events.destroy, &popup->destroy);
}

// ---- decorations: none. The shell draws no frames and asks clients not to either ----

static void decoration_set_mode(struct decoration *deco) {
	if (deco->wlr->toplevel->base->initialized) {
		wlr_xdg_toplevel_decoration_v1_set_mode(deco->wlr,
			WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
}

static void decoration_request_mode(struct wl_listener *listener, void *data) {
	struct decoration *deco = wl_container_of(listener, deco, request_mode);
	decoration_set_mode(deco);
}

static void decoration_destroy(struct wl_listener *listener, void *data) {
	struct decoration *deco = wl_container_of(listener, deco, destroy);
	wl_list_remove(&deco->request_mode.link);
	wl_list_remove(&deco->destroy.link);
	free(deco);
}

static void handle_new_decoration(struct wl_listener *listener, void *data) {
	struct decoration *deco = calloc(1, sizeof(*deco));
	deco->wlr = data;
	deco->request_mode.notify = decoration_request_mode;
	wl_signal_add(&deco->wlr->events.request_mode, &deco->request_mode);
	deco->destroy.notify = decoration_destroy;
	wl_signal_add(&deco->wlr->events.destroy, &deco->destroy);
	decoration_set_mode(deco);
}

// ---- the session's lifetime is the startup command's ----

static int handle_sigchld(int signal, void *data) {
	struct shell *shell = data;
	int status;
	pid_t pid;
	while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
		if (pid == shell->drawer.pid) shell->drawer.pid = 0;
		if (pid == shell->widgets.pid) shell->widgets.pid = 0;
		if (pid == shell->quick.pid) shell->quick.pid = 0;
		if (pid == shell->launcher.pid) shell->launcher.pid = 0;
		if (pid == shell->child) {
			shell->child_status = status;
			shell->child = 0;
			wl_display_terminate(shell->display);
		}
	}
	return 0;
}

// Stop: the login screen fades out first (at shutdown it is the last thing on screen
// before the shutdown animation). SIGTERM often comes twice (systemd signals the whole
// group, carbonian-greeter passes its own on): more of them wait for the fade; SIGINT, or
// SIGTERM without a login screen, stops at once.
static int terminate_now(void *data) {
	struct shell *shell = data;
	wl_display_terminate(shell->display);
	return 0;
}

static int handle_terminate(int signal, void *data) {
	struct shell *shell = data;
	static bool asked;
	if (shell->greeter != NULL && signal == SIGTERM) {
		if (!asked) {
			asked = true;
			greeter_leave(shell->greeter);
			// whatever happens, never hold a shutdown up: gone 2 s from now
			struct wl_event_source *t = wl_event_loop_add_timer(
				wl_display_get_event_loop(shell->display), terminate_now, shell);
			wl_event_source_timer_update(t, 2000);
			return 0;
		}
		if (greeter_fading(shell->greeter)) return 0;   // the fade first
	}
	wl_display_terminate(shell->display);
	return 0;
}

static pid_t spawn(const char *cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		// wl_event_loop_add_signal() blocked these for the compositor; not for the child
		sigset_t none;
		sigemptyset(&none);
		sigprocmask(SIG_SETMASK, &none, NULL);
		signal(SIGPIPE, SIG_DFL);   // the compositor ignores it (main); a child does not
		setsid();
		execl("/bin/sh", "/bin/sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	return pid;
}

// ---- the sheets: the drawer (from the right) and the widgets (from the top) ----
//
// Each is a terminal on tmux's session of its name, built by its script from its .conf (one pane
// per slot). The drawer: Super+N, a click on the clock, a three-finger tap (tmux runs
// "carbonian-drawer toggle", a SIGUSR2); it covers the right edge down to the status line. The
// widgets: Super+W, three fingers down (following them), "carbonian-widgets toggle" (SIGUSR1);
// they cover the space down to the status line. A click outside closes a sheet; three fingers
// up close the widgets. One sheet at a time. They stay running when closed.

#define SHEET_MS 280

static int drawer_width_percent(void) {
	char path[512];
	const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	if (xdg && *xdg) snprintf(path, sizeof path, "%s/carbonian/drawer.conf", xdg);
	else snprintf(path, sizeof path, "%s/.config/carbonian/drawer.conf", home ? home : "");
	FILE *f = fopen(path, "r");
	if (f == NULL) f = fopen("/etc/carbonian/drawer.conf", "r");
	int pct = 31;
	if (f != NULL) {
		char line[256];
		while (fgets(line, sizeof line, f)) {
			int v;
			if (sscanf(line, " width %d", &v) == 1 && v >= 10 && v <= 90) pct = v;
		}
		fclose(f);
	}
	return pct;
}

// where it sits when open: down to tmux's status line (or from under it, when it is on top);
// the drawer at the right edge, the widgets across
static struct wlr_box sheet_box(struct sheet *sheet) {
	struct shell *shell = sheet->shell;
	struct wlr_box screen = output_box(shell, shell->panel_screen), b = screen;
	if (sheet->edge == 'c') {   // 72 x 18 cells, in the middle, a little above it
		const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
		double cw = st && st->cell_w > 0 ? st->cell_w : 10, ch = st && st->cell_h > 0 ? st->cell_h : 22;
		b.width = (int)ceil(72 * cw);
		b.height = (int)ceil(18 * ch);
		b.x = screen.x + (screen.width - b.width) / 2;
		b.y = screen.y + (screen.height - b.height) * 2 / 5;
		return b;
	}
	if (sheet->edge == 'q') {   // 64 x 32 cells (the panel's size), over the status line's right end
		const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
		double cw = st && st->cell_w > 0 ? st->cell_w : 10, ch = st && st->cell_h > 0 ? st->cell_h : 22;
		b.width = (int)ceil(64 * cw);
		b.height = (int)ceil(32 * ch);
		int y = screen.y + screen.height - ch;
		if (st != NULL) status_row(shell, st, &y);
		b.x = screen.x + screen.width - b.width - 2 * cw;
		b.y = y - b.height - ch / 2;
		if (st != NULL && st->status_top) b.y = y + ch + ch / 2;
		return b;
	}
	if (sheet->edge == 'h') {   // the hot spot: 80% of the screen, in the middle
		int pct = sheet->shell->hotspot_size_pct > 0 ? sheet->shell->hotspot_size_pct : 80;   // hotspot.conf "size"
		b.width = screen.width * pct / 100;
		b.height = screen.height * pct / 100;
		b.x = screen.x + (screen.width - b.width) / 2;
		b.y = screen.y + (screen.height - b.height) / 2;
		return b;
	}
	if (sheet->edge == 'r') {
		b.width = screen.width * drawer_width_percent() / 100;
		b.x = screen.x + screen.width - b.width;
	}
	// the widgets come down over the whole screen, the status line too (as on the Mac): no strips
	// of different sizes above and below them, whichever side the status line is on
	if (sheet->edge == 't') {
		b.height -= GRIP_STRIP;   // the strip under it holds the grip, so the pill covers none of its content
		return b;
	}
	int y;
	const struct dock_state *st = shell->dock ? dock_get(shell->dock) : NULL;
	if (st != NULL && status_row(shell, st, &y)) {
		if (st->status_top) {
			b.y = y + st->cell_h;
			b.height = screen.y + screen.height - b.y;
		} else {
			b.height = y - screen.y;
		}
	}
	return b;
}

// the accent line around a panel, at an opacity (the panel's own, as it fades)
static void sheet_edges_alpha(struct sheet *sheet, float o) {
	float c[4];
	palette_rgba(PAL_ACCENT, c);
	for (int i = 0; i < 4; i++) c[i] *= o;   // premultiplied
	for (int i = 0; i < sheet->nedges; i++) wlr_scene_rect_set_color(sheet->edges[i], c);
	if (sheet->edge != 'h') return;
	// the hot spot also dims what is under it and casts a shadow, both fading in with it
	static const float shadow_a[3] = {0.18f, 0.10f, 0.05f};
	float d[4] = {0, 0, 0, 0.38f * o};
	if (sheet->dim != NULL) wlr_scene_rect_set_color(sheet->dim, d);
	for (int i = 0; i < 3; i++) {
		float sh[4] = {0, 0, 0, shadow_a[i] * o};
		if (sheet->shadow[i] != NULL) wlr_scene_rect_set_color(sheet->shadow[i], sh);
	}
}

// the hot spot's dimmed screen: one rect over the whole screen in use, just under the panel
static void sheet_dim_fit(struct sheet *sheet) {
	if (sheet->edge != 'h') return;
	struct wlr_box sc = output_box(sheet->shell, sheet->shell->panel_screen);
	if (sheet->dim == NULL) {
		float none[4] = {0, 0, 0, 0};
		sheet->dim = wlr_scene_rect_create(sheet->shell->above, sc.width, sc.height, none);
		if (sheet->dim == NULL) return;
		if (!sheet->open) wlr_scene_node_set_enabled(&sheet->dim->node, false);
	}
	wlr_scene_rect_set_size(sheet->dim, sc.width, sc.height);
	wlr_scene_node_set_position(&sheet->dim->node, sc.x, sc.y);
}

// the widgets' strip and grip (see grip_hit): children of the panel's tree, so they slide with it; the
// colours again at each placement (a palette may have changed)
static void sheet_grip(struct sheet *sheet) {
	struct shell *shell = sheet->shell;
	if (sheet != &shell->widgets || sheet->top == NULL) return;
	if (shell->widgets_strip == NULL) {
		float none[4] = {0, 0, 0, 0};
		shell->widgets_strip = wlr_scene_rect_create(sheet->top->frame_tree, 1, GRIP_STRIP, none);
		shell->widgets_grip = wlr_scene_rect_create(sheet->top->frame_tree, GRIP_W, GRIP_H, none);
		if (shell->widgets_strip == NULL || shell->widgets_grip == NULL) return;
	}
	struct wlr_box b = sheet_box(sheet);
	float c[4];
	palette_rgba(PAL_BG, c);
	wlr_scene_rect_set_color(shell->widgets_strip, c);
	wlr_scene_rect_set_size(shell->widgets_strip, b.width, GRIP_STRIP);
	wlr_scene_node_set_position(&shell->widgets_strip->node, 0, b.height);
	palette_rgba(PAL_ACCENT, c);
	for (int i = 0; i < 4; i++) c[i] *= 0.85f;   // premultiplied
	wlr_scene_rect_set_color(shell->widgets_grip, c);
	wlr_scene_node_set_position(&shell->widgets_grip->node, (b.width - GRIP_W) / 2, b.height + (GRIP_STRIP - GRIP_H) / 2);
}

static void sheet_place(struct sheet *sheet, float out) {   // out: 0 open, 1 off screen
	if (sheet->top == NULL) return;
	sheet_grip(sheet);
	struct wlr_box b = sheet_box(sheet);
	int x = b.x, y = b.y;
	if (sheet->edge == 'q' || sheet->edge == 'c' || sheet->edge == 'h' || anim_reduced) {   // it rises a little as it fades in
		float o = 1 - out;
		wlr_scene_node_for_each_buffer(&sheet->top->frame_tree->node, set_buffer_opacity, &o);
		sheet_edges_alpha(sheet, o);
		wlr_scene_node_set_position(&sheet->top->frame_tree->node, x, y + (anim_reduced ? 0 : (int)lroundf(out * 24)));
		return;
	}
	float whole = 1;   // after a reduced fade: whole again
	wlr_scene_node_for_each_buffer(&sheet->top->frame_tree->node, set_buffer_opacity, &whole);
	sheet_edges_alpha(sheet, 1);
	if (sheet->edge == 'r') x += (int)lroundf(out * (b.width + 2));
	else y -= (int)lroundf(out * (b.y - output_box(sheet->shell, sheet->shell->panel_screen).y + b.height + 2));
	wlr_scene_node_set_position(&sheet->top->frame_tree->node, x, y);
}

static float sheet_out(struct sheet *sheet) {   // how far out it is now (0..1)
	if (sheet->held >= 0) return sheet->held;
	if (!sheet->start) return sheet->open ? 0 : 1;
	float t = anim_t(now_ms() - sheet->start, SHEET_MS);
	if (t > 1) t = 1;
	float to = sheet->open ? 0 : 1;
	return sheet->from + (to - sheet->from) * ease_in_out(t);
}

static int sheet_tick(void *data) {
	struct sheet *sheet = data;
	if (sheet->top == NULL || !sheet->start) return 0;
	sheet_place(sheet, sheet_out(sheet));
	if (anim_t(now_ms() - sheet->start, SHEET_MS) < 1) {
		wl_event_source_timer_update(sheet->timer, 16);
	} else {
		sheet->start = 0;
		if (!sheet->open) {
			wlr_scene_node_set_enabled(&sheet->top->frame_tree->node, false);
			if (sheet->dim != NULL) wlr_scene_node_set_enabled(&sheet->dim->node, false);
			process_cursor_motion(sheet->shell, (uint32_t)now_ms());   // over what it uncovered
		}
	}
	return 0;
}

static bool toplevel_alive(struct shell *shell, struct toplevel *want) {
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top == want) return true;
	}
	return false;
}

// the sheets, all of them (one shows at a time)
static struct sheet *sheet_n(struct shell *shell, int i) {
	return i == 0 ? &shell->drawer : i == 1 ? &shell->widgets : i == 2 ? &shell->quick :
		i == 3 ? &shell->launcher : i == 4 ? &shell->hotspot : i == 5 ? &shell->monitor : NULL;
}

static void sheets_close_others(struct sheet *sheet) {
	for (int i = 0; sheet_n(sheet->shell, i); i++) {
		struct sheet *o = sheet_n(sheet->shell, i);
		if (o != sheet && o->open) sheet_set(o, false);
	}
}

// slide from where it is now (the fingers may have it part way)
static void sheet_slide(struct sheet *sheet, float from) {
	if (sheet->top == NULL) return;
	sheet->from = from;
	sheet->start = now_ms();
	wl_event_source_timer_update(sheet->timer, 1);
}

static void sheet_set(struct sheet *sheet, bool open) {
	struct shell *shell = sheet->shell;
	if (open && !sheet->open) {
		// the screen in use: a panel opened from another panel stays on that panel's screen
		bool from_panel = false;
		struct wlr_surface *focused = shell->seat->keyboard_state.focused_surface;
		struct toplevel *t;
		wl_list_for_each(t, &shell->toplevels, link) {
			if (t->sheet && t->xdg_toplevel->base->surface == focused) from_panel = true;
		}
		if (!from_panel) {
			shell->panel_screen = focus_screen(shell);
		}
		// its size for the screen it opens on, as that screen is now (another screen, another
		// scale: the terminal's cells changed)
		sheet_resize(sheet);
	}
	if (shell->greeter != NULL || shell->dock == NULL) return;
	if (open == sheet->open && sheet->held < 0) return;
	float from = sheet_out(sheet);
	sheet->held = -1;
	sheet->open = open;
	if (open) {
		sheets_close_others(sheet);   // one at a time
		struct toplevel *cur = wl_list_empty(&shell->toplevels) ? NULL :
			wl_container_of(shell->toplevels.next, cur, link);
		sheet->back = cur != NULL && !cur->sheet ? cur : NULL;
		if (sheet->top == NULL) {   // the first time: start it; it slides in once it maps
			if (sheet->pid == 0) sheet->pid = spawn(sheet->command);
			return;
		}
		wlr_scene_node_set_enabled(&sheet->top->frame_tree->node, true);
		if (sheet->dim != NULL) {   // the hot spot's dimmed screen, just under it
			wlr_scene_node_set_enabled(&sheet->dim->node, true);
			wlr_scene_node_raise_to_top(&sheet->dim->node);
		}
		wlr_scene_node_raise_to_top(&sheet->top->frame_tree->node);
		focus_toplevel(sheet->top);
	} else if (sheet->top != NULL) {
		struct wlr_buffer **slot = sheet == &shell->widgets ? &shell->widgets_picture :
			sheet == &shell->hotspot ? &shell->hotspot_picture : sheet == &shell->monitor ? &shell->monitor_picture : NULL;
		if (slot != NULL) {   // the overview shows the widgets, the hot spot and the monitor as they were
			struct wlr_texture *tex = wlr_surface_get_texture(sheet->top->xdg_toplevel->base->surface);
			struct wlr_buffer *small = tex == NULL || tex->width == 0 ? NULL :
				gpu_small(shell, (int)tex->width, (int)tex->height, &(struct thumb_part){tex, 0, 0}, 1,
					OVERVIEW_THUMB_W, OVERVIEW_THUMB_W * (int)tex->height / (int)tex->width);
			if (small == NULL) {   // no GPU picture: copied (slow)
				pixman_image_t *full = texture_image(tex), *scaled = full ? scaled_image(full, OVERVIEW_THUMB_W) : NULL;
				if (scaled) small = image_buffer(scaled);
				if (full) pixman_image_unref(full);
				if (scaled) pixman_image_unref(scaled);
			}
			if (small != NULL) {
				if (*slot) wlr_buffer_unlock(*slot);
				*slot = small;
			}
		}
		struct toplevel *back = sheet->back;
		if (back == NULL || !toplevel_alive(shell, back) || back->console) back = terminal_toplevel(shell);
		focus_toplevel(back);
		if (shell->dock) dock_refresh(shell->dock);   // the keyboard follows tmux again
	}
	sheet_slide(sheet, from);
}

static struct sheet *sheet_of_pid(struct shell *shell, pid_t pid) {
	if (shell->drawer.pid != 0 && pid == shell->drawer.pid) return &shell->drawer;
	if (shell->widgets.pid != 0 && pid == shell->widgets.pid) return &shell->widgets;
	if (shell->quick.pid != 0 && pid == shell->quick.pid) return &shell->quick;
	if (shell->launcher.pid != 0 && pid == shell->launcher.pid) return &shell->launcher;
	if (shell->hotspot.pid != 0 && pid == shell->hotspot.pid) return &shell->hotspot;
	if (shell->monitor.pid != 0 && pid == shell->monitor.pid) return &shell->monitor;
	return NULL;
}

// its terminal's first commit: the sheet's size, off screen; a lilac line on its inner edge
// a panel's size again (the screen or its scale changed): the terminal, and the line around it
static void sheet_resize(struct sheet *sheet) {
	if (sheet->top == NULL) return;
	struct wlr_box b = sheet_box(sheet);
	wlr_xdg_toplevel_set_size(sheet->top->xdg_toplevel, b.width, b.height);
	if (sheet->nedges == 4) {
		int bw = sheet->bw > 0 ? sheet->bw : 2;
		wlr_scene_rect_set_size(sheet->edges[0], b.width + 2 * bw, bw);
		wlr_scene_rect_set_size(sheet->edges[1], b.width + 2 * bw, bw);
		wlr_scene_rect_set_size(sheet->edges[2], bw, b.height);
		wlr_scene_rect_set_size(sheet->edges[3], bw, b.height);
		wlr_scene_node_set_position(&sheet->edges[0]->node, -bw, -bw);
		wlr_scene_node_set_position(&sheet->edges[1]->node, -bw, b.height);
		wlr_scene_node_set_position(&sheet->edges[2]->node, -bw, 0);
		wlr_scene_node_set_position(&sheet->edges[3]->node, b.width, 0);
		if (sheet->edge == 'h') {
			static const int grow[3] = {8, 18, 30};
			for (int i = 0; i < 3; i++) {
				if (sheet->shadow[i] == NULL) continue;
				wlr_scene_rect_set_size(sheet->shadow[i], b.width + 2 * (bw + grow[i]), b.height + 2 * (bw + grow[i]));
				wlr_scene_node_set_position(&sheet->shadow[i]->node, -bw - grow[i], -bw - grow[i] + 8);
			}
			sheet_dim_fit(sheet);
		}
	}
	sheet_place(sheet, sheet_out(sheet));
}

static void sheet_configure(struct sheet *sheet, struct toplevel *toplevel) {
	struct shell *shell = sheet->shell;
	toplevel->sheet = sheet;
	toplevel->floating = false;
	sheet->top = toplevel;
	wlr_scene_node_reparent(&toplevel->frame_tree->node, shell->above);
	struct wlr_box b = sheet_box(sheet);
	wlr_xdg_toplevel_set_tiled(toplevel->xdg_toplevel, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
	wlr_xdg_toplevel_set_size(toplevel->xdg_toplevel, b.width, b.height);
	float lilac[4];
	palette_rgba(PAL_ACCENT, lilac);
	if (sheet->edge == 'q' || sheet->edge == 'c' || sheet->edge == 'h') {
		int bw = sheet->edge == 'h' ? 4 : 2;   // the hot spot's edge is thicker
		sheet->bw = bw;
		struct wlr_scene_rect *e[4] = {
			wlr_scene_rect_create(toplevel->frame_tree, b.width + 2 * bw, bw, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, b.width + 2 * bw, bw, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, bw, b.height, lilac),
			wlr_scene_rect_create(toplevel->frame_tree, bw, b.height, lilac),
		};
		for (int i = 0; i < 4; i++) sheet->edges[i] = e[i];
		sheet->nedges = 4;
		wlr_scene_node_set_position(&e[0]->node, -bw, -bw);
		wlr_scene_node_set_position(&e[1]->node, -bw, b.height);
		wlr_scene_node_set_position(&e[2]->node, -bw, 0);
		wlr_scene_node_set_position(&e[3]->node, b.width, 0);
		if (sheet->edge == 'h') {
			// the shadow: three black layers under the panel, each wider and fainter, a little lower
			static const int grow[3] = {8, 18, 30};
			float none[4] = {0, 0, 0, 0};
			for (int i = 0; i < 3; i++) {
				sheet->shadow[i] = wlr_scene_rect_create(toplevel->frame_tree, b.width + 2 * (bw + grow[i]),
					b.height + 2 * (bw + grow[i]), none);
				if (sheet->shadow[i] == NULL) continue;
				wlr_scene_node_set_position(&sheet->shadow[i]->node, -bw - grow[i], -bw - grow[i] + 8);
				wlr_scene_node_lower_to_bottom(&sheet->shadow[i]->node);
			}
			sheet_dim_fit(sheet);
		}
		sheet_place(sheet, 1);
		if (!sheet->open) {   // started ahead: hidden
			wlr_scene_node_set_enabled(&toplevel->frame_tree->node, false);
			if (sheet->dim != NULL) wlr_scene_node_set_enabled(&sheet->dim->node, false);
		}
		return;
	}
	struct wlr_scene_rect *edge = sheet->edge == 'r' ?
		wlr_scene_rect_create(toplevel->frame_tree, 2, b.height, lilac) :
		wlr_scene_rect_create(toplevel->frame_tree, b.width, 2, lilac);
	sheet->edges[0] = edge;
	sheet->nedges = 1;
	if (sheet->edge == 'r') wlr_scene_node_set_position(&edge->node, -2, 0);
	else wlr_scene_node_set_position(&edge->node, 0, b.height);
	sheet_place(sheet, 1);
	if (!sheet->open) wlr_scene_node_set_enabled(&toplevel->frame_tree->node, false);   // started ahead: hidden
}

static void sheet_mapped(struct toplevel *toplevel) {
	struct sheet *sheet = toplevel->sheet;
	struct shell *shell = sheet->shell;
	if (sheet->dim != NULL && sheet->open) wlr_scene_node_raise_to_top(&sheet->dim->node);
	wlr_scene_node_raise_to_top(&toplevel->frame_tree->node);
	if (!sheet->open) {   // started ahead, or closed again while it started: it waits, hidden
		wlr_scene_node_set_enabled(&toplevel->frame_tree->node, false);
		if (sheet->dim != NULL) wlr_scene_node_set_enabled(&sheet->dim->node, false);
		wl_list_remove(&toplevel->link);   // at the bottom of the list: the keyboard stays where it is
		wl_list_insert(shell->toplevels.prev, &toplevel->link);
		return;
	}
	focus_toplevel(toplevel);
	sheet_slide(sheet, 1);
}

// its terminal went away (tmux or foot quit): it starts again at the next opening
static void sheet_gone(struct toplevel *toplevel) {
	struct sheet *sheet = toplevel->sheet;
	struct shell *shell = sheet->shell;
	if (sheet->top != toplevel) return;
	sheet->top = NULL;
	sheet->open = false;
	sheet->start = 0;
	sheet->held = -1;
	sheet->pid = 0;
	sheet->nedges = 0;   // they went with its tree
	if (sheet == &shell->widgets) shell->widgets_strip = shell->widgets_grip = NULL;
	for (int i = 0; i < 3; i++) sheet->shadow[i] = NULL;
	if (sheet->dim != NULL) wlr_scene_node_destroy(&sheet->dim->node);
	sheet->dim = NULL;
	struct toplevel *term = terminal_toplevel(shell);
	if (term != NULL) focus_toplevel(term);
}

// a few seconds into the session the sheets start, hidden, so they open at once the first time
static int sheets_warm(void *data) {
	struct shell *shell = data;
	startup_mark("panels started (warm)");
	struct sheet *sheets[] = {&shell->drawer, &shell->widgets, &shell->quick, &shell->launcher};
	for (int i = 0; i < 4; i++) {
		if (shell->greeter == NULL && shell->child != 0 && shell->dock != NULL &&
				sheets[i]->top == NULL && sheets[i]->pid == 0) {
			sheets[i]->pid = spawn(sheets[i]->command);
		}
	}
	return 0;
}

static int handle_drawer_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->drawer, !shell->drawer.open);
	return 0;
}

// carbonian-palette changed the palette (SIGRTMIN+3): what the compositor draws takes it now; the
// terminals are recoloured by carbonian-palette itself
static int handle_palette_signal(int signal, void *data) {
	struct shell *shell = data;
	if (!palette_load()) return 0;
	corner_glow_drop(shell);   // the hot corner's glow is in the accent: drawn again at its next use
	float c[4];
	palette_rgba(PAL_BG, c);
	wlr_scene_rect_set_color(shell->background, c);
	palette_rgba(PAL_BG, c);
	wlr_scene_rect_set_color(shell->bar_fill, c);
	screen_covers(shell);
	struct toplevel *top;
	wl_list_for_each(top, &shell->toplevels, link) {
		if (top->frame) frame_repaint(top->frame);
	}
	palette_rgba(PAL_ACCENT, c);
	for (int i = 0; sheet_n(shell, i); i++) {
		struct sheet *s = sheet_n(shell, i);
		for (int k = 0; k < s->nedges; k++) wlr_scene_rect_set_color(s->edges[k], c);
	}
	if (shell->handles) pane_handles_repaint(shell->handles);
	if (shell->greeter) greeter_repaint(shell->greeter);
	if (shell->dock) dock_refresh(shell->dock);   // the floating panes' frames are drawn again with it
	return 0;
}

// ---- the control socket: $XDG_RUNTIME_DIR/carbonian-shell.sock ----
// One line in, one line out ("ok ..." or "error: ..."), and the connection closes: what
// carbonian-ctl says. The panels (drawer, widgets, quick, launcher) and the overview open or close
// (alone: the other way; or "open", "close"), "palette" reads the palette again, "state" tells
// what is open. The login screen has one too (its palette).
struct ctl_client {
	struct shell *shell;
	int fd;
	struct wl_event_source *source;
	char buf[2048];
	size_t len;
};

static void ctl_close(struct ctl_client *c) {
	wl_event_source_remove(c->source);
	close(c->fd);
	free(c);
}

static bool ctl_want(const char *arg, bool now, bool *want) {   // "open", "close", or the other way
	if (arg == NULL) *want = !now;
	else if (strcmp(arg, "open") == 0) *want = true;
	else if (strcmp(arg, "close") == 0) *want = false;
	else return false;
	return true;
}

static int handle_palette_signal(int signal, void *data);
static void overview_open(struct shell *shell);
static void overview_close(struct shell *shell);

static const char *ctl_run(struct shell *shell, char *line, char *out, size_t n) {
	if (strncmp(line, "toast\t", 6) == 0) {   // toast\tid\turgency\tapp\tsummary\tbody
		char *f[6] = {0}, *rest = line, *tok;
		int k = 0;
		while (k < 6 && rest != NULL) {
			tok = rest;
			char *tab = k < 5 ? strchr(rest, '\t') : NULL;   // the body keeps whatever follows
			if (tab) { *tab = 0; rest = tab + 1; } else rest = NULL;
			f[k++] = tok;
		}
		if (k < 5) return "error: toast\tid\turgency\tapp\tsummary\tbody";
		toast_add(shell, (uint32_t)strtoul(f[1], NULL, 10), atoi(f[2]), f[3], f[4], k > 5 ? f[5] : "");
		return "ok";
	}
	char *save = NULL, *verb = strtok_r(line, " \t\r", &save), *arg = strtok_r(NULL, " \t\r", &save);
	if (verb == NULL) return "error: nothing asked";
	if (strcmp(verb, "lock") == 0) {   // the locker draws (carbonian-lock); already locked: nothing
		if (shell->greeter_mode || shell->greeter != NULL) return "error: no session here";
		if (shell->locked) return "ok locked";
		spawn("exec carbonian-lock");
		return "ok locking";
	}
	if (strcmp(verb, "idle") == 0) {   // on: idle comes (lock, screens off); off: stay awake
		if (arg != NULL) {
			if (strcmp(arg, "on") == 0) shell->awake = false;
			else if (strcmp(arg, "off") == 0) shell->awake = true;
			else if (strcmp(arg, "toggle") == 0) shell->awake = !shell->awake;
			else return "error: on, off or toggle";
			awake_save(shell);
			idle_inhibit_update(shell, NULL);
		}
		return shell->awake ? "ok off" : "ok on";
	}
	if (strcmp(verb, "scale") == 0) {   // scale [SCREEN] [1|1.25|1.5|1.75|2|next]: the screen in use by default
		char *arg2 = strtok_r(NULL, " \t\r", &save);
		struct output *target = NULL, *o;
		const char *value = arg;
		if (arg != NULL) wl_list_for_each(o, &shell->outputs, link) if (strcmp(o->wlr_output->name, arg) == 0) target = o;
		if (target != NULL) value = arg2;
		if (target == NULL) target = focus_screen(shell) ? focus_screen(shell) : shell->primary;
		if (target == NULL) return "error: no screen";
		if (value != NULL) {
			static const float steps[] = {1, 1.25f, 1.5f, 1.75f, 2};
			float want = -1;
			if (strcmp(value, "next") == 0) {
				// the next scale that gives whole logical pixels for this mode, and round again
				struct wlr_output *w = target->wlr_output;
				int at = 0;
				for (int i = 0; i < 5; i++) if (fabsf(steps[i] - target->scale) < 0.01f) at = i;
				for (int k = 1; k <= 5 && want < 0; k++) {
					float c = steps[(at + k) % 5];
					float lw = w->width / c, lh = w->height / c;
					if (fabsf(lw - roundf(lw)) < 0.01f && fabsf(lh - roundf(lh)) < 0.01f) want = c;
				}
			} else {
				want = strtof(value, NULL);
			}
			if (want < 0.5f || want > 4) return "error: a scale from 0.5 to 4, or next";
			target->scale = want;
			scale_save(shell, target);
			screens_apply(shell);
		}
		snprintf(out, n, "ok %s %.4g", target->wlr_output->name, target->wlr_output->scale);
		return out;
	}
	if (strcmp(verb, "caps") == 0) {   // what this machine gives the shell (carbonian-hwcheck, the survey)
		struct wlr_renderer *r = shell->renderer;
		size_t k = (size_t)snprintf(out, n, "ok renderer=%s explicit-sync=%s colour-transform=%s screens=",
			wlr_renderer_is_gles2(r) ? "gles2" : wlr_renderer_is_pixman(r) ? "pixman" : "vulkan",
			shell->explicit_sync ? "yes" : "no", r->features.output_color_transform ? "yes" : "no");
		struct output *o;
		bool first = true;
		wl_list_for_each(o, &shell->outputs, link) {
			struct wlr_output *w = o->wlr_output;
			if (k >= n) break;
			k += (size_t)snprintf(out + k, n - k, "%s%s:%dx%d@%d:scale%.2f:gamma%zu:vrr-%s:%s:%s", first ? "" : ",",
				w->name, w->width, w->height, (w->refresh + 500) / 1000, w->scale, wlr_output_get_gamma_size(w),
				w->adaptive_sync_supported ? "yes" : "no", output_internal(w) ? "internal" : "external", w->enabled ? "on" : "off");
			first = false;
		}
		return out;
	}
	if (strcmp(verb, "shot") == 0) {   // the area picker (the Print key)
		shot_begin(shell);
		return "ok";
	}
	if (strcmp(verb, "night") == 0) {   // night [on|off|auto|toggle|next] [KELVIN]
		char *arg2 = strtok_r(NULL, " \t\r", &save);
		if (arg != NULL) {
			if (strcmp(arg, "on") == 0) shell->night_mode = 1;
			else if (strcmp(arg, "off") == 0) shell->night_mode = 0;
			else if (strcmp(arg, "auto") == 0) shell->night_mode = 2;
			else if (strcmp(arg, "toggle") == 0) shell->night_mode = shell->night_mode ? 0 : 1;
			else if (strcmp(arg, "next") == 0) shell->night_mode = (shell->night_mode + 1) % 3;
			else return "error: on, off, auto, toggle or next, and a temperature (1500..6500 K)";
			if (arg2 != NULL) {
				int k = atoi(arg2);
				if (k < 1500 || k > 6500) return "error: a temperature from 1500 to 6500 K";
				shell->night_temp = k;
			}
			night_save(shell);
			night_kick(shell);
		}
		static const char *names[] = {"off", "on", "auto"};
		snprintf(out, n, "ok %s %d %02d:%02d %02d:%02d", names[shell->night_mode], shell->night_temp,
			shell->night_from / 60, shell->night_from % 60, shell->night_to / 60, shell->night_to % 60);
		return out;
	}
	if (strcmp(verb, "rules") == 0) {   // rules [reload]: the window rules again; how many there are
		if (arg != NULL && strcmp(arg, "reload") == 0) rules_load(shell);
		snprintf(out, n, "ok %d rules", shell->nrules);
		return out;
	}
	if (strcmp(verb, "filter") == 0) {   // filter [NAME|next|toggle|reload]: the names are filters.conf's and the built-in ones
		if (arg != NULL && strcmp(arg, "reload") == 0) {   // filters.conf again; the one on screen follows its (new) matrix
			char cur[32];
			snprintf(cur, sizeof cur, "%s", FILTERS[shell->filter].name);
			filters_load();
			int again = 0;
			for (int i = 0; i < NFILTERS; i++) if (strcmp(cur, FILTERS[i].name) == 0) again = i;
			if (shell->filter_set != NULL) filter_go(shell, again, false);
			snprintf(out, n, "ok %d filters", NFILTERS);
			return out;
		}
		if (arg != NULL) {
			if (shell->filter_set == NULL) return "error: this renderer has no colour filter (Carbonian's wlroots patch, GLES2)";
			int want = -1;
			if (strcmp(arg, "next") == 0) want = (shell->filter + 1) % NFILTERS;
			else if (strcmp(arg, "toggle") == 0) want = shell->filter ? 0 : 1;
			else for (int i = 0; i < NFILTERS; i++) if (strcmp(arg, FILTERS[i].name) == 0) want = i;
			if (want < 0) return "error: a filter of filters.conf (off, grayscale, eink, sepia, invert...), next, toggle or reload";
			filter_go(shell, want, true);
			filter_save(shell);
		}
		snprintf(out, n, "%s %s", shell->filter_set != NULL ? "ok" : "unavailable", FILTERS[shell->filter].name);
		return out;
	}
	if (strcmp(verb, "style") == 0) {   // style [NAME|next|toggle|reload]: the styles are style.conf's and the built-in ones
		if (arg != NULL && strcmp(arg, "reload") == 0) {
			char cur[32];
			snprintf(cur, sizeof cur, "%s", CRTS[shell->crt].name);
			crts_load();
			int again = 0;
			for (int i = 0; i < NCRTS; i++) if (strcmp(cur, CRTS[i].name) == 0) again = i;
			crt_go(shell, again);
			snprintf(out, n, "ok %d styles", NCRTS);
			return out;
		}
		if (arg != NULL) {
			if (shell->crt_set == NULL) return "error: this renderer has no style (Carbonian's wlroots patch, GLES2)";
			int want = -1;
			if (strcmp(arg, "next") == 0) want = (shell->crt + 1) % NCRTS;
			else if (strcmp(arg, "toggle") == 0) want = shell->crt ? 0 : 3;
			else for (int i = 0; i < NCRTS; i++) if (strcmp(arg, CRTS[i].name) == 0) want = i;
			if (want < 0) return "error: a style of style.conf (off, scanlines, soft, crt, aperture, phosphor...), next, toggle or reload";
			crt_go(shell, want);
			crt_save(shell);
		}
		if (shell->crt != 0) {   // the values now, for whoever wants them (the quick settings' tile reads the name only)
			float g = CRT_OV_GLOW >= 0 ? CRT_OV_GLOW : CRTS[shell->crt].glow, b = CRT_OV_BOOST >= 0 ? CRT_OV_BOOST : CRTS[shell->crt].boost;
			const char *err = shell->post_error_get != NULL && shell->post_user ? shell->post_error_get(shell->renderer) : "";
			snprintf(out, n, "%s %.31s glow=%.0f%% boost=%.0f%% curve=%.0f%%%s%.39s%s%.120s", shell->crt_set != NULL ? "ok" : "unavailable", CRTS[shell->crt].name,
				g * 100, b * 100, shell->crt_curve * 100, shell->post_shader[0] ? " shader=" : "", shell->post_shader, err[0] ? " error=" : "", err);
		} else {
			snprintf(out, n, "%s %.31s", shell->crt_set != NULL ? "ok" : "unavailable", CRTS[shell->crt].name);
		}
		return out;
	}
	if (strcmp(verb, "power") == 0) {   // the screens off and on again (idle), the layout kept
		if (arg == NULL) return shell->powered_off ? "ok off" : "ok on";
		bool off = strcmp(arg, "off") == 0;
		if (!off && strcmp(arg, "on") != 0) return "error: on or off";
		if (off == shell->powered_off) return off ? "ok off" : "ok on";
		struct output *o;
		wl_list_for_each(o, &shell->outputs, link) {
			struct wlr_box b = {0};
			wlr_output_layout_get_box(shell->output_layout, o->wlr_output, &b);
			if (wlr_box_empty(&b)) continue;   // left out by the mode: stays as it is
			if (off && o->wlr_output->enabled) {
				struct wlr_output_state st;
				wlr_output_state_init(&st);
				wlr_output_state_set_enabled(&st, false);
				wlr_output_commit_state(o->wlr_output, &st);
				wlr_output_state_finish(&st);
			} else if (!off && !o->wlr_output->enabled) {
				output_turn_on(shell, o->wlr_output, NULL);
			}
		}
		shell->powered_off = off;
		if (!off) night_reapply(shell);
		return off ? "ok off" : "ok on";
	}
	if (shell->locked && strcmp(verb, "state") != 0) return "error: locked";
	struct sheet *sheet = strcmp(verb, "drawer") == 0 ? &shell->drawer : strcmp(verb, "widgets") == 0 ? &shell->widgets :
		strcmp(verb, "quick") == 0 ? &shell->quick : strcmp(verb, "launcher") == 0 ? &shell->launcher :
		strcmp(verb, "hotspot") == 0 ? &shell->hotspot : strcmp(verb, "monitor") == 0 ? &shell->monitor : NULL;
	bool want;
	if (strcmp(verb, "hotspot") == 0 && arg != NULL && strcmp(arg, "reload") == 0) {   // hotspot.conf again
		hotspot_conf_load(shell);
		if (shell->hotspot.top != NULL) sheet_resize(&shell->hotspot);
		if (shell->monitor.top != NULL) sheet_resize(&shell->monitor);
		return "ok reloaded";
	}
	if (sheet != NULL || strcmp(verb, "overview") == 0) {
		if (shell->greeter != NULL || shell->dock == NULL) return "error: no session here";
		bool now = sheet != NULL ? sheet->open : overview_up(shell);
		if (!ctl_want(arg, now, &want)) return "error: open or close";
		if (sheet != NULL) sheet_set(sheet, want);
		else if (want != now) want ? overview_open(shell) : overview_close(shell);
		return want ? "ok open" : "ok closed";
	}
	if (strcmp(verb, "palette") == 0) {
		handle_palette_signal(0, shell);
		return "ok";
	}
	if (strcmp(verb, "dnd") == 0) {   // do not disturb: on, off, toggle
		if (arg != NULL) {
			if (strcmp(arg, "on") == 0) shell->dnd = true;
			else if (strcmp(arg, "off") == 0) shell->dnd = false;
			else if (strcmp(arg, "toggle") == 0) shell->dnd = !shell->dnd;
			else return "error: on, off or toggle";
			dnd_save(shell);
			dnd_tell(shell);
			if (shell->dnd) {   // the toasts on screen go too
				for (struct toast *t = shell->toasts; t; t = t->next) {
					if (!t->leaving && t->urgency != 2) t->leaving = t->shown ? now_ms() : 1;
				}
				if (shell->toast_timer) wl_event_source_timer_update(shell->toast_timer, 1);
			}
		}
		return shell->dnd ? "ok on" : "ok off";
	}
	if (strcmp(verb, "toasts") == 0) {   // top|bottom, pile|queue, or next: the four in turn
		if (arg != NULL) {
			if (strcmp(arg, "top") == 0) shell->toast_bottom = false;
			else if (strcmp(arg, "bottom") == 0) shell->toast_bottom = true;
			else if (strcmp(arg, "pile") == 0) shell->toast_queue = false;
			else if (strcmp(arg, "queue") == 0) shell->toast_queue = true;
			else if (strcmp(arg, "next") == 0) {
				int k = (shell->toast_bottom ? 2 : 0) + (shell->toast_queue ? 1 : 0);
				k = (k + 1) % 4;
				shell->toast_bottom = k >= 2;
				shell->toast_queue = k % 2;
			} else return "error: top, bottom, pile, queue or next";
			toasts_save(shell);
		}
		snprintf(out, n, "ok %s %s", shell->toast_bottom ? "bottom" : "top", shell->toast_queue ? "queue" : "pile");
		return out;
	}
	if (strcmp(verb, "animations") == 0) {
		if (arg != NULL) {
			int found = -1;
			for (int i = 0; i < ANIM_MODES; i++) if (strcmp(arg, anim_names[i]) == 0) found = i;
			if (strcmp(arg, "next") == 0) found = (anim_index() + 1) % ANIM_MODES;
			if (found < 0) return "error: normal, fast, reduced, off or next";
			anim_set(found);
			anim_save();
			anim_tell_apps();
		}
		snprintf(out, n, "ok %s", anim_names[anim_index()]);
		return out;
	}
	if (strcmp(verb, "hints") == 0) {
		if (arg != NULL && strcmp(arg, "on") != 0 && strcmp(arg, "off") != 0) return "error: on or off";
		if (arg != NULL) {
			shell->hints_off = strcmp(arg, "off") == 0;
			hints_save(shell);
			if (shell->hints_off) hints_hide(shell);
		}
		return shell->hints_off ? "ok off" : "ok on";
	}
	if (strcmp(verb, "display") == 0) return screens_set(shell, arg, strtok_r(NULL, " \t\r", &save), out, n);
	if (strcmp(verb, "state") == 0) {
		snprintf(out, n, "ok %s drawer=%d widgets=%d quick=%d launcher=%d overview=%d hotspot=%d monitor=%d",
			shell->greeter != NULL ? "login" : "session", shell->drawer.open, shell->widgets.open,
			shell->quick.open, shell->launcher.open, overview_up(shell), shell->hotspot.open, shell->monitor.open);
		return out;
	}
	return "error: unknown (widgets, drawer, quick, launcher, hotspot, monitor, overview, palette, display, hints, animations, toasts, toast, dnd, state)";
}

static int ctl_readable(int fd, uint32_t mask, void *data) {
	struct ctl_client *c = data;
	ssize_t r = (mask & WL_EVENT_READABLE) ? read(fd, c->buf + c->len, sizeof c->buf - 1 - c->len) : 0;
	if (r <= 0) {
		ctl_close(c);
		return 0;
	}
	c->len += (size_t)r;
	c->buf[c->len] = 0;
	char *nl = strchr(c->buf, '\n');
	if (nl == NULL && c->len < sizeof c->buf - 1) return 0;   // the rest of the line is coming
	if (nl != NULL) *nl = 0;
	char out[512];
	const char *reply = ctl_run(c->shell, c->buf, out, sizeof out);
	char line[560];
	int len = snprintf(line, sizeof line, "%s\n", reply);
	if (write(fd, line, (size_t)len) < 0) { /* it went away: nothing to tell */ }
	ctl_close(c);
	return 0;
}

static int ctl_accept(int fd, uint32_t mask, void *data) {
	struct shell *shell = data;
	int cfd = accept(fd, NULL, NULL);
	if (cfd < 0) return 0;
	fcntl(cfd, F_SETFD, FD_CLOEXEC);
	fcntl(cfd, F_SETFL, O_NONBLOCK);
	struct ctl_client *c = calloc(1, sizeof(*c));
	if (c == NULL) {
		close(cfd);
		return 0;
	}
	c->shell = shell;
	c->fd = cfd;
	c->source = wl_event_loop_add_fd(wl_display_get_event_loop(shell->display), cfd, WL_EVENT_READABLE,
		ctl_readable, c);
	return 0;
}

// the socket, owner only; path gets where it is (empty when there is none)
static void ctl_listen(struct shell *shell, char *path, size_t n) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	struct sockaddr_un addr = {.sun_family = AF_UNIX};
	path[0] = 0;
	if (rt == NULL || snprintf(addr.sun_path, sizeof addr.sun_path, "%s/carbonian-shell.sock", rt) >= (int)sizeof addr.sun_path)
		return;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return;
	unlink(addr.sun_path);
	mode_t old = umask(0177);
	bool ok = bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0 && listen(fd, 8) == 0;
	umask(old);
	if (!ok) {
		wlr_log(WLR_ERROR, "control socket %s: %s", addr.sun_path, strerror(errno));
		close(fd);
		return;
	}
	wl_event_loop_add_fd(wl_display_get_event_loop(shell->display), fd, WL_EVENT_READABLE, ctl_accept, shell);
	snprintf(path, n, "%s", addr.sun_path);
}

static int handle_overview_signal(int signal, void *data) {
	struct shell *shell = data;
	if (overview_up(shell)) overview_close(shell);
	else overview_open(shell);
	return 0;
}

static int handle_launcher_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->launcher, !shell->launcher.open);
	return 0;
}

static int handle_quick_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->quick, !shell->quick.open);
	return 0;
}

static int handle_widgets_signal(int signal, void *data) {
	struct shell *shell = data;
	sheet_set(&shell->widgets, !shell->widgets.open);
	return 0;
}

static void sheet_init(struct shell *shell, struct sheet *sheet, const char *name, const char *command,
		char edge, struct wl_event_loop *loop) {
	sheet->shell = shell;
	sheet->name = name;
	sheet->command = command;
	sheet->edge = edge;
	sheet->held = -1;
	sheet->timer = wl_event_loop_add_timer(loop, sheet_tick, sheet);
}

// Clients' buffers: shared memory, and with a GPU renderer dmabufs. wlroots tests each dmabuf
// by importing it into the DRM device; VMware's vmwgfx (VirtualBox, VMware) fails that test
// while the buffer works, so there the test is skipped and the renderer is the judge.
static bool accept_dmabuf(struct wlr_dmabuf_attributes *attribs, void *data) {
	return true;
}

static void init_buffer_protocols(struct shell *shell) {
	int fd = wlr_renderer_get_drm_fd(shell->renderer);
	drmVersion *v = fd >= 0 ? drmGetVersion(fd) : NULL;
	bool vmwgfx = v != NULL && strcmp(v->name, "vmwgfx") == 0;
	if (v != NULL) drmFreeVersion(v);
	if (!vmwgfx) {
		wlr_renderer_init_wl_display(shell->renderer, shell->display);
		return;
	}
	wlr_renderer_init_wl_shm(shell->renderer, shell->display);
	struct wlr_linux_dmabuf_v1 *dmabuf = wlr_linux_dmabuf_v1_create_with_renderer(shell->display, 4, shell->renderer);
	if (dmabuf != NULL) {
		wlr_linux_dmabuf_v1_set_check_dmabuf_callback(dmabuf, accept_dmabuf, NULL);
	}
}

// a listener off its signal, if it was ever on one (some are only hooked up when the machine
// has the feature)
static void unlisten(struct wl_listener *l) {
	if (l->link.prev != NULL) wl_list_remove(&l->link);
	wl_list_init(&l->link);
}

int main(int argc, char *argv[]) {
	// A write to a socket or pipe the other side closed (the tmux control client, a control-socket client
	// that gave up) must fail with EPIPE, not kill the compositor: SIGPIPE's default action ends the session.
	signal(SIGPIPE, SIG_IGN);
	{
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		startup_t0 = ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
	}
	const char *startup_cmd = NULL;
	const char *tmux_session = NULL;   // -t: the tmux session the compositor owns
	enum wlr_log_importance log = WLR_ERROR;
	int c;
	bool greeter_mode = false;
	while ((c = getopt(argc, argv, "s:t:gdh")) != -1) {
		switch (c) {
		case 's':
			startup_cmd = optarg;
			break;
		case 't':
			tmux_session = optarg;
			break;
		case 'g':
			greeter_mode = true;
			break;
		case 'd':
			log = WLR_DEBUG;
			break;
		default:
			printf("Usage: %s [-d] [-g] [-t tmux session] [-s startup command]\n", argv[0]);
			return c == 'h' ? 0 : 1;
		}
	}
	wlr_log_init(log, NULL);

	struct shell shell = {0};
	shell.ov_press = -1;
	shell.greeter_mode = greeter_mode;
	shell.handoff = greeter_mode && handoff_pending();
	shell.display = wl_display_create();
	struct wl_event_loop *loop = wl_display_get_event_loop(shell.display);
	shell.backend = wlr_backend_autocreate(loop, &shell.session);
	if (shell.backend == NULL) {
		wlr_log(WLR_ERROR, "failed to create the backend");
		return 1;
	}
	// GLES2 on the GPU (the lean Carbonian Mesa), pixman on the CPU when that fails. With GLES2,
	// init_wl_display also offers linux-dmabuf: GL clients hand over GPU buffers directly.
	shell.renderer = wlr_renderer_autocreate(shell.backend);
	if (shell.renderer == NULL && getenv("WLR_RENDERER") == NULL) {
		wlr_log(WLR_ERROR, "no GPU renderer, falling back to pixman");
		setenv("WLR_RENDERER", "pixman", 1);
		shell.renderer = wlr_renderer_autocreate(shell.backend);
	}
	if (shell.renderer == NULL) {
		wlr_log(WLR_ERROR, "failed to create the renderer");
		return 1;
	}
	init_buffer_protocols(&shell);
	shell.allocator = wlr_allocator_autocreate(shell.backend, shell.renderer);
	if (shell.allocator == NULL) {
		wlr_log(WLR_ERROR, "failed to create the allocator");
		return 1;
	}

	struct wlr_compositor *compositor = wlr_compositor_create(shell.display, 5, shell.renderer);
	wl_signal_add(&compositor->events.new_surface, &commit_watch_listener);
	wlr_subcompositor_create(shell.display);
	wlr_data_device_manager_create(shell.display);

	shell.output_layout = wlr_output_layout_create(shell.display);
	wl_list_init(&shell.outputs);
	hints_load(&shell);
	anim_load(&shell);
	toasts_load(&shell);
	dnd_load(&shell);
	awake_load(&shell);
	night_load(&shell);
	shell.new_output.notify = handle_new_output;
	wl_signal_add(&shell.backend->events.new_output, &shell.new_output);

	shell.scene = wlr_scene_create();
	shell.scene_layout = wlr_scene_attach_output_layout(shell.scene, shell.output_layout);
	filter_init(&shell);
	palette_load();   // before anything is drawn: the login screen too
	float bg[4];
	palette_rgba(PAL_BG, bg);
	shell.background = wlr_scene_rect_create(&shell.scene->tree, 0, 0, bg);
	float surf[4];
	palette_rgba(PAL_BG, surf);
	shell.bar_fill = wlr_scene_rect_create(&shell.scene->tree, 0, 0, surf);
	shell.live = wlr_scene_tree_create(&shell.scene->tree);
	shell.handles_tree = wlr_scene_tree_create(&shell.scene->tree);
	shell.leaving = wlr_scene_tree_create(&shell.scene->tree);
	shell.covers = wlr_scene_tree_create(&shell.scene->tree);
	shell.others = wlr_scene_tree_create(&shell.scene->tree);
	shell.slides = wlr_scene_tree_create(&shell.scene->tree);
	shell.above = wlr_scene_tree_create(&shell.scene->tree);
	shell.window_index = -1;
	shell.slide_timer = wl_event_loop_add_timer(loop, slide_tick, &shell);

	wl_list_init(&shell.toplevels);
	shell.xdg_shell = wlr_xdg_shell_create(shell.display, 3);
	shell.new_toplevel.notify = handle_new_toplevel;
	wl_signal_add(&shell.xdg_shell->events.new_toplevel, &shell.new_toplevel);
	shell.new_popup.notify = handle_new_popup;
	wl_signal_add(&shell.xdg_shell->events.new_popup, &shell.new_popup);

	shell.decorations = wlr_xdg_decoration_manager_v1_create(shell.display);
	shell.new_decoration.notify = handle_new_decoration;
	wl_signal_add(&shell.decorations->events.new_toplevel_decoration, &shell.new_decoration);
	// the older protocol GTK 3 (Firefox) asks: server side, so it draws no shadow and no title bar
	shell.server_decorations = wlr_server_decoration_manager_create(shell.display);
	wlr_server_decoration_manager_set_default_mode(shell.server_decorations,
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);

	// screen capture for clients like grim (screenshots, recordings, QA of the animations)
	shell.screencopy = wlr_screencopy_manager_v1_create(shell.display);
	wlr_xdg_output_manager_v1_create(shell.display, shell.output_layout);  // output geometry for clients
	shell.output_manager = wlr_output_manager_v1_create(shell.display);
	shell.output_apply.notify = output_manager_apply;
	wl_signal_add(&shell.output_manager->events.apply, &shell.output_apply);
	shell.output_test.notify = output_manager_test;
	wl_signal_add(&shell.output_manager->events.test, &shell.output_test);

	// what browsers and toolkits expect: cropped/scaled surfaces (video), one-colour buffers,
	// frame timing (smooth scrolling and video), the primary selection, and activation
	wlr_viewporter_create(shell.display);
	wlr_single_pixel_buffer_manager_v1_create(shell.display);
	wlr_presentation_create(shell.display, shell.backend, 2);   // the scene sends the feedback
	wlr_primary_selection_v1_device_manager_create(shell.display);
	shell.activation = wlr_xdg_activation_v1_create(shell.display);
	// a portal's dialog over the window that asked for it (xdg-foreign: Flatpak, Firefox)
	struct wlr_xdg_foreign_registry *foreign = wlr_xdg_foreign_registry_create(shell.display);
	wlr_xdg_foreign_v1_create(shell.display, foreign);
	shell.ftl_manager = wlr_foreign_toplevel_manager_v1_create(shell.display);
	rules_load(&shell);
	wlr_xdg_foreign_v2_create(shell.display, foreign);
	shell.idle = wlr_idle_notifier_v1_create(shell.display);
	shell.idle_inhibit = wlr_idle_inhibit_v1_create(shell.display);
	shell.new_idle_inhibitor.notify = new_idle_inhibitor;
	wl_signal_add(&shell.idle_inhibit->events.new_inhibitor, &shell.new_idle_inhibitor);
	idle_inhibit_update(&shell, NULL);   // "stay awake" from the last session
	shell.relative_pointer = wlr_relative_pointer_manager_v1_create(shell.display);
	wlr_fractional_scale_manager_v1_create(shell.display, 1);
	wlr_scene_set_gamma_control_manager_v1(shell.scene, wlr_gamma_control_manager_v1_create(shell.display));
	shell.lock_manager = wlr_session_lock_manager_v1_create(shell.display);
	shell.new_lock.notify = new_lock;
	wl_signal_add(&shell.lock_manager->events.new_lock, &shell.new_lock);
	shell.constraints = wlr_pointer_constraints_v1_create(shell.display);
	shell.new_constraint.notify = new_constraint;
	wl_signal_add(&shell.constraints->events.new_constraint, &shell.new_constraint);
	shell.constraint_destroy.notify = constraint_destroy;
	shell.request_activate.notify = request_activate;
	wl_signal_add(&shell.activation->events.request_activate, &shell.request_activate);

	shell.cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(shell.cursor, shell.output_layout);
	shell.cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
	shell.cursor_shape = wlr_cursor_shape_manager_v1_create(shell.display, 1);
	shell.request_set_shape.notify = request_set_shape;
	wl_signal_add(&shell.cursor_shape->events.request_set_shape, &shell.request_set_shape);
	shell.cursor_motion.notify = cursor_motion;
	wl_signal_add(&shell.cursor->events.motion, &shell.cursor_motion);
	shell.cursor_motion_absolute.notify = cursor_motion_absolute;
	wl_signal_add(&shell.cursor->events.motion_absolute, &shell.cursor_motion_absolute);
	shell.cursor_button.notify = cursor_button;
	wl_signal_add(&shell.cursor->events.button, &shell.cursor_button);
	shell.cursor_axis.notify = cursor_axis;
	wl_signal_add(&shell.cursor->events.axis, &shell.cursor_axis);
	shell.cursor_frame.notify = cursor_frame;
	shell.gestures = wlr_pointer_gestures_v1_create(shell.display);
	shell.swipe_timer = wl_event_loop_add_timer(loop, swipe_back_tick, &shell);
	shell.swipe_begin.notify = handle_swipe_begin;
	wl_signal_add(&shell.cursor->events.swipe_begin, &shell.swipe_begin);
	shell.swipe_update.notify = handle_swipe_update;
	wl_signal_add(&shell.cursor->events.swipe_update, &shell.swipe_update);
	shell.swipe_end.notify = handle_swipe_end;
	wl_signal_add(&shell.cursor->events.swipe_end, &shell.swipe_end);
	shell.pinch_begin.notify = handle_pinch_begin;
	wl_signal_add(&shell.cursor->events.pinch_begin, &shell.pinch_begin);
	shell.pinch_update.notify = handle_pinch_update;
	wl_signal_add(&shell.cursor->events.pinch_update, &shell.pinch_update);
	shell.pinch_end.notify = handle_pinch_end;
	wl_signal_add(&shell.cursor->events.pinch_end, &shell.pinch_end);
	shell.hold_begin.notify = handle_hold_begin;
	wl_signal_add(&shell.cursor->events.hold_begin, &shell.hold_begin);
	shell.hold_end.notify = handle_hold_end;
	wl_signal_add(&shell.cursor->events.hold_end, &shell.hold_end);
	wl_signal_add(&shell.cursor->events.frame, &shell.cursor_frame);

	wl_list_init(&shell.keyboards);
	shell.lid_closed = lid_closed_now();
	shell.new_input.notify = handle_new_input;
	wl_signal_add(&shell.backend->events.new_input, &shell.new_input);
	shell.seat = wlr_seat_create(shell.display, "seat0");
	shell.request_cursor.notify = seat_request_cursor;
	wl_signal_add(&shell.seat->events.request_set_cursor, &shell.request_cursor);
	shell.ime = ime_create(shell.display, shell.seat, shell.above);
	shell.kbd_inhibit = wlr_keyboard_shortcuts_inhibit_v1_create(shell.display);
	shell.new_kbd_inhibitor.notify = new_kbd_inhibitor;
	wl_signal_add(&shell.kbd_inhibit->events.new_inhibitor, &shell.new_kbd_inhibitor);
	shell.tearing = wlr_tearing_control_manager_v1_create(shell.display, 1);
	shell.security = wlr_security_context_manager_v1_create(shell.display);
	wl_display_set_global_filter(shell.display, global_filter, &shell);
	wlr_content_type_manager_v1_create(shell.display, 1);
	wlr_alpha_modifier_v1_create(shell.display);
	struct wlr_virtual_pointer_manager_v1 *vptr = wlr_virtual_pointer_manager_v1_create(shell.display);
	shell.new_virtual_pointer.notify = new_virtual_pointer;
	wl_signal_add(&vptr->events.new_virtual_pointer, &shell.new_virtual_pointer);
	struct wlr_output_power_manager_v1 *power = wlr_output_power_manager_v1_create(shell.display);
	shell.power_set_mode.notify = power_set_mode;
	wl_signal_add(&power->events.set_mode, &shell.power_set_mode);
	wlr_xdg_wm_dialog_v1_create(shell.display, 1);
	struct wlr_xdg_system_bell_v1 *bell = wlr_xdg_system_bell_v1_create(shell.display, 1);
	shell.bell_ring.notify = bell_ring;
	wl_signal_add(&bell->events.ring, &shell.bell_ring);
	struct wlr_xdg_toplevel_icon_manager_v1 *icons = wlr_xdg_toplevel_icon_manager_v1_create(shell.display, 1);
	int icon_sizes[] = {16, 24, 32, 48};
	wlr_xdg_toplevel_icon_manager_v1_set_sizes(icons, icon_sizes, 4);
	wlr_xdg_toplevel_tag_manager_v1_create(shell.display, 1);
	struct wlr_ext_image_copy_capture_manager_v1 *capture = wlr_ext_image_copy_capture_manager_v1_create(shell.display, 1);
	shell.new_capture.notify = new_capture;
	wl_signal_add(&capture->events.new_session, &shell.new_capture);
	wlr_ext_output_image_capture_source_manager_v1_create(shell.display, 1);
	wlr_ext_data_control_manager_v1_create(shell.display, 1);
	// explicit sync where the GPU and the display both can (the renderer and the DRM backend)
	if (shell.renderer->features.timeline && shell.backend->features.timeline && wlr_renderer_get_drm_fd(shell.renderer) >= 0) {
		shell.explicit_sync = wlr_linux_drm_syncobj_manager_v1_create(shell.display, 1, wlr_renderer_get_drm_fd(shell.renderer)) != NULL;
	}
	shell.tablets = wlr_tablet_v2_create(shell.display);
	shell.tool_axis.notify = tool_axis;
	wl_signal_add(&shell.cursor->events.tablet_tool_axis, &shell.tool_axis);
	shell.tool_proximity.notify = tool_proximity;
	wl_signal_add(&shell.cursor->events.tablet_tool_proximity, &shell.tool_proximity);
	shell.tool_tip.notify = tool_tip;
	wl_signal_add(&shell.cursor->events.tablet_tool_tip, &shell.tool_tip);
	shell.tool_button.notify = tool_button;
	wl_signal_add(&shell.cursor->events.tablet_tool_button, &shell.tool_button);
	shell.focus_change.notify = keyboard_focus_change;
	wl_signal_add(&shell.seat->keyboard_state.events.focus_change, &shell.focus_change);
	shell.request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&shell.seat->events.request_set_selection, &shell.request_set_selection);
	shell.request_set_primary_selection.notify = seat_request_set_primary_selection;
	wl_signal_add(&shell.seat->events.request_set_primary_selection, &shell.request_set_primary_selection);

	// the clipboard for programs without a window (wl-copy from a script, the launcher's sums)
	wlr_data_control_manager_v1_create(shell.display);
	shell.virtual_keyboards = wlr_virtual_keyboard_manager_v1_create(shell.display);
	shell.new_virtual_keyboard.notify = handle_new_virtual_keyboard;
	wl_signal_add(&shell.virtual_keyboards->events.new_virtual_keyboard, &shell.new_virtual_keyboard);

	wl_event_loop_add_signal(loop, SIGCHLD, handle_sigchld, &shell);
	sheet_init(&shell, &shell.drawer, "drawer", "exec carbonian-drawer terminal", 'r', loop);
	sheet_init(&shell, &shell.widgets, "widgets", "exec carbonian-widgets terminal", 't', loop);
	wl_event_loop_add_signal(loop, SIGUSR2, handle_drawer_signal, &shell);    // carbonian-drawer toggle
	wl_event_loop_add_signal(loop, SIGUSR1, handle_widgets_signal, &shell);   // carbonian-widgets toggle
	sheet_init(&shell, &shell.quick, "quick", "exec carbonian-quick terminal", 'q', loop);
	wl_event_loop_add_signal(loop, SIGRTMIN, handle_quick_signal, &shell);    // carbonian-quick toggle
	hotspot_conf_load(&shell);
	sheet_init(&shell, &shell.launcher, "launcher", "exec carbonian-launch terminal", 'c', loop);
	sheet_init(&shell, &shell.hotspot, "hotspot", "exec carbonian-hotspot terminal", 'h', loop);
	sheet_init(&shell, &shell.monitor, "monitor", "exec carbonian-monitor terminal", 'h', loop);
	wl_event_loop_add_signal(loop, SIGRTMIN + 1, handle_launcher_signal, &shell);   // carbonian-launch toggle
	wl_event_loop_add_signal(loop, SIGRTMIN + 2, handle_overview_signal, &shell);   // carbonian-launch overview
	wl_event_loop_add_signal(loop, SIGRTMIN + 3, handle_palette_signal, &shell);    // carbonian-palette
	wl_event_source_timer_update(wl_event_loop_add_timer(loop, sheets_warm, &shell), 4000);
	wl_event_loop_add_signal(loop, SIGTERM, handle_terminate, &shell);
	wl_event_loop_add_signal(loop, SIGINT, handle_terminate, &shell);

	const char *socket = wl_display_add_socket_auto(shell.display);
	if (!socket) {
		wlr_backend_destroy(shell.backend);
		return 1;
	}
	startup_mark("renderer and allocator ready; backend starting");
	if (!wlr_backend_start(shell.backend)) {
		wlr_backend_destroy(shell.backend);
		wl_display_destroy(shell.display);
		return 1;
	}
	startup_mark("backend started (screens and inputs found)");

	shell.shutdown = shutdown_watch_create(loop, &shell.scene->tree);
	if (!greeter_mode) {
		shell.dock = dock_create(loop, shell_dock_update, &shell);
		if (shell.primary != NULL) dock_set_scale(shell.dock, shell.primary->wlr_output->scale);
		dock_on_window_change(shell.dock, slide_begin);
		shell.handles = pane_handles_create(loop, shell.handles_tree, shell.live, shell.dock, pane_covered, &shell);
	}

	setenv("WAYLAND_DISPLAY", socket, true);
	setenv("XDG_SESSION_TYPE", "wayland", true);
	if (!greeter_mode) {
		setenv("XDG_CURRENT_DESKTOP", "carbonian", true);
		setenv("XDG_SESSION_DESKTOP", "carbonian", true);
		spawn("vars='WAYLAND_DISPLAY XDG_SESSION_TYPE XDG_CURRENT_DESKTOP XDG_SESSION_DESKTOP'; "
			"dbus-update-activation-environment --systemd $vars >/dev/null 2>&1 || "
			"systemctl --user import-environment $vars >/dev/null 2>&1; "
			"tmux set-environment -g XDG_CURRENT_DESKTOP carbonian 2>/dev/null; "
			"tmux set-environment -g XDG_SESSION_TYPE wayland 2>/dev/null");
	}
	if (shell.dock != NULL && tmux_session != NULL) {
		// the panes get this environment (the Wayland display above): create the session now,
		// the terminal only attaches to it
		if (!dock_ensure_session(shell.dock, tmux_session)) {
			wlr_log(WLR_ERROR, "could not create the tmux session %s: guests will not be docked", tmux_session);
		} else {
			snprintf(shell.tmux_session, sizeof shell.tmux_session, "%s", tmux_session);
			dnd_tell(&shell);   // the bell by the date: crossed or not
			spawn("command -v carbonian-idle >/dev/null 2>&1 && exec carbonian-idle");
			shell.share_timer = wl_event_loop_add_timer(loop, share_poll, &shell);
			wl_event_source_timer_update(shell.share_timer, 1000);
			spawn("tmux set-option -g @carbonian-sharing 0 2>/dev/null");
			night_kick(&shell);
			screens_terms(&shell);   // the other screens' terminals, now that their session can group with it
		}
	}
	// the control socket (carbonian-ctl): the panels, the overview, the palette
	char ctl_path[256];
	ctl_listen(&shell, ctl_path, sizeof ctl_path);
	if (startup_cmd) {
		shell.child = spawn(startup_cmd);
		startup_mark("the terminal started (foot)");
	}
	wl_display_run(shell.display);
	shell.stopping = true;
	if (ctl_path[0]) unlink(ctl_path);
	// wlroots 0.20 checks that nothing still listens when an object goes: what main() hooked up
	// comes off first, or the login screen aborts on its way out (and the console shows)
	unlisten(&shell.new_output);
	unlisten(&shell.new_toplevel);
	unlisten(&shell.new_popup);
	unlisten(&shell.new_decoration);
	unlisten(&shell.output_apply);
	unlisten(&shell.output_test);
	unlisten(&shell.new_idle_inhibitor);
	unlisten(&shell.new_lock);
	unlisten(&shell.new_constraint);
	unlisten(&shell.request_activate);
	unlisten(&shell.request_set_shape);
	unlisten(&shell.cursor_motion);
	unlisten(&shell.cursor_motion_absolute);
	unlisten(&shell.cursor_button);
	unlisten(&shell.cursor_axis);
	unlisten(&shell.swipe_begin);
	unlisten(&shell.swipe_update);
	unlisten(&shell.swipe_end);
	unlisten(&shell.pinch_begin);
	unlisten(&shell.pinch_update);
	unlisten(&shell.pinch_end);
	unlisten(&shell.hold_begin);
	unlisten(&shell.hold_end);
	unlisten(&shell.cursor_frame);
	unlisten(&shell.new_input);
	unlisten(&shell.request_cursor);
	unlisten(&shell.new_kbd_inhibitor);
	unlisten(&shell.tool_axis);
	unlisten(&shell.tool_proximity);
	unlisten(&shell.tool_tip);
	unlisten(&shell.tool_button);
	unlisten(&shell.focus_change);
	unlisten(&shell.request_set_selection);
	unlisten(&shell.request_set_primary_selection);
	unlisten(&shell.new_virtual_keyboard);
	unlisten(&shell.new_virtual_pointer);
	unlisten(&shell.power_set_mode);
	unlisten(&shell.bell_ring);
	unlisten(&shell.new_capture);
	unlisten(&commit_watch_listener);
	ime_finish(shell.ime);

	wl_display_destroy_clients(shell.display);
	dock_destroy(shell.dock);
	greeter_destroy(shell.greeter);
	shutdown_watch_destroy(shell.shutdown);
	text_font_destroy(shell.frame_font);
	wlr_scene_node_destroy(&shell.scene->tree.node);
	wlr_xcursor_manager_destroy(shell.cursor_mgr);
	wlr_cursor_destroy(shell.cursor);
	wlr_allocator_destroy(shell.allocator);
	wlr_renderer_destroy(shell.renderer);
	wlr_backend_destroy(shell.backend);
	wl_display_destroy(shell.display);
	// the terminal's own exit status is the user's business (foot leaves with 143 on SIGTERM);
	// only 126/127, "could not run", make carbonian-session fall back to the plain login shell
	if (WIFEXITED(shell.child_status) &&
			(WEXITSTATUS(shell.child_status) == 126 || WEXITSTATUS(shell.child_status) == 127)) {
		return 1;
	}
	return 0;
}
