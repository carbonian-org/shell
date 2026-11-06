// The shell's shared types: `struct shell` (the compositor's one state) and what it embeds or points at.
// Moved out of carbonian-shell.c so that modules (toasts.c, ...) can see them; nothing here is a
// module's private business. Each module's header says who owns what it creates.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/box.h>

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

// the hot zones (hotcorner.c, corners.conf): the pointer rests in one and its action toggles
#define HOT_ZONES 8   // 0 bottom-left, 1 bottom-right, 2 top-left, 3 top-right, 4 top-center, 5 bottom-center, 6 left-center, 7 right-center
enum hot_action { HOT_NONE, HOT_HOTSPOT, HOT_WIDGETS, HOT_DRAWER, HOT_QUICK, HOT_LAUNCHER, HOT_MONITOR, HOT_OVERVIEW };
struct hot_zone {
	int action;                      // enum hot_action
	bool in;                         // the pointer is in it now (it acts once per visit)
	struct wl_event_source *timer;   // the pointer rested here this long
	struct canvas *glow;             // the faint glow in that zone, brighter as the pointer nears it
	struct shell *shell;
};

struct shell {
	struct wl_display *display;
	struct wlr_backend *backend;
	struct wlr_backend *headless;   // the headless backend of the virtual screens (screens.c): NULL until the first `screen add`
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
	struct wlr_drm_lease_v1_manager *drm_lease;     // wp-drm-lease-v1: a VR headset (a non-desktop output) is leased to the XR runtime (Monado), never a screen of the session; NULL without a DRM backend
	struct wl_listener drm_lease_request;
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
	bool share_armed;                  // the share timer will fire (it sleeps while nobody captures)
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
	int refresh_mhz;          // display.conf "refresh": 0 the highest at the preferred size (max), -1 the preferred mode itself, else the rate wanted (mHz)
	bool powered_off;         // carbonian-ctl power off (idle): the screens dark, the layout kept
	// VR mode (carbonian-ctl vr on|off, called by the XR runtime while a session runs): the desktop, out of
	// sight in the headset, is drawn and its apps let draw at vr.conf's desktop_rate only
	bool vr_active;
	int vr_desktop_hz;        // vr.conf "desktop_rate" (10Hz; 0: unchanged, full rate)
	bool vr_gaze_mouse;       // vr.conf "gaze mouse": the mouse is the VR apps' gaze while one runs (xr.c)
	bool vr_exclusive;        // the VR home is exclusive (xr.c): the screens show "look in the headset", at 2 Hz
	struct wl_event_source *vr_timer;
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
	struct toplevel *drag_top;         // the guest being dragged by its title (a dialog, a popup)
	double drag_dx, drag_dy;           // the pointer's place inside its frame when the drag began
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
	struct hot_zone hot[HOT_ZONES];  // the hot zones (hotcorner.c): the four corners and the middle of the four edges, each with its action
	int hotcorner_ms;                // "dwell": how long the pointer rests in a zone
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
	bool virt;                 // a virtual screen (screens.c): placed by screens.conf, never the main one or a laptop panel
	struct wlr_color_transform *night;   // night light's warmer colours (or NULL)
	long vr_last_ms;           // VR mode: when this screen last had a frame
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
	pid_t pid;              // the client's process
	bool suspend_wanted;    // out of sight on the desktop (toplevel_suspend); the VR home may still show it
	int vr_panel;           // > 0: a panel of its own in the VR home (xr.c), hidden on the desktop
	char blocked[16];       // the pane it would dock in, held by another window of its app
	char pane[16];
	int dock_w, dock_h;     // the content size last asked for
	bool leaving;           // sliding out with the picture of its space
	bool console;           // docked, and its pane's console shows instead of it
	bool minimized;         // a guest of its own (a dialog, a popup) put away: hidden, the keyboard back to the terminal
	bool title_ruled;       // a `console` rule has been applied (at the map, or on a title that came later): once per window
	bool moved;             // dragged by its title: stays at (move_x, move_y), the frame's corner, in layout coordinates
	int move_x, move_y;
	bool fullscreen;        // the whole screen, no frame (docked: in a space of its own)
	bool fs_spaced;         // full screen sent its pane to a space of its own: back home after
	bool space_track;       // its pane is on its way to (space_want) or from a space of its own: follow
	bool space_want;        //   that, not tmux's last answer, until tmux has done it
	bool space_moving;      // tmux was asked to move it (away: space_away) and has not said it did yet
	bool space_away;
	long space_moved_at;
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

struct thumb_part {   // see gpu_thumb
	struct wlr_texture *tex;
	int x, y;
};

#define GRIP_W 72
#define GRIP_H 6
#define GRIP_REACH_X 110
#define GRIP_REACH_Y 44
#define GRIP_STRIP 16   // the strip under the widgets' content that holds the pill (px)

#define ANIM_MODES 4
extern const char *const anim_names[];   // the animation speeds, by index (anim_index)
struct wlr_idle_inhibitor_v1;

#ifndef SLIDE_MS
#define SLIDE_MS 560
void vr_mode_set(struct shell *shell, bool on);

#endif
#define DOTS_AFTER_MS 700

// Functions of the core (carbonian-shell.c) that modules split out of it call.
pid_t spawn(const char *cmd);
long now_ms(void);
struct wlr_box output_box(struct shell *shell, struct output *o);
struct output *focus_screen(struct shell *shell);
void sheet_set(struct sheet *sheet, bool open);
float ease_out(float t);   // the animation curve (animations.conf) at t in 0..1
void set_fullscreen(struct toplevel *toplevel, bool on);
void set_console(struct toplevel *toplevel, bool console);
void set_minimized(struct toplevel *toplevel, bool minimized);
void dock_toggle_space(struct toplevel *toplevel);
void dock_space_rule(struct toplevel *toplevel);
bool node_in_tree(struct wlr_scene_node *node, struct wlr_scene_tree *tree);
void process_cursor_motion(struct shell *shell, uint32_t time);
void idle_activity(struct shell *shell);
void shell_add_keyboard(struct shell *shell, struct wlr_input_device *device);
void vr_rate_changed(struct shell *shell);   // the screens' rate in VR changed: a frame now
struct toplevel *terminal_toplevel(struct shell *shell);
struct wlr_box screen_box(struct shell *shell);
int terminal_height(struct shell *shell);
bool overview_up(struct shell *shell);
struct output *output_at(struct shell *shell, double x, double y);
void overview_close(struct shell *shell);
void overview_open(struct shell *shell);
void screen_slide(struct shell *shell, struct output *o, const char *what, int dir);
bool status_row(struct shell *shell, const struct dock_state *st, int *y);
bool band_copy(struct canvas *c, struct wlr_texture *tex, int y);
void set_buffer_opacity(struct wlr_scene_buffer *buffer, int sx, int sy, void *data);
float ease_in_out(float t);
void focus_toplevel(struct toplevel *toplevel);
void toplevel_suspend(struct toplevel *toplevel, bool suspended);
struct wlr_buffer *gpu_small(struct shell *shell, int full_w, int full_h, const struct thumb_part *parts, int n, int w, int h);
pixman_image_t *texture_image(struct wlr_texture *tex);
pixman_image_t *scaled_image(pixman_image_t *src, int w);
void startup_mark(const char *what);
void corner_glow_drop(struct shell *shell);
void screen_covers(struct shell *shell);
void awake_save(struct shell *shell);
void idle_inhibit_update(struct shell *shell, struct wlr_idle_inhibitor_v1 *going);
void scale_save(struct shell *shell, struct output *out);
void screens_apply(struct shell *shell);
extern bool touchpad_off;      // the touchpad switched off from the quick settings
void touchpad_set(bool off);
bool output_internal(struct wlr_output *o);
bool output_turn_on(struct shell *shell, struct wlr_output *o, struct wlr_output_mode *mode);
void hotspot_conf_load(struct shell *shell);
void display_conf_load(struct shell *shell);
struct wlr_output_mode *output_mode_wanted(struct shell *shell, struct wlr_output *o);
bool widgets_enabled(bool reload);   // widgets.conf "enabled yes|no" (sheets.c); read once, again with reload
int anim_index(void);
void anim_set(int mode);
void anim_save(void);
void anim_tell_apps(void);
const char *screens_set(struct shell *shell, const char *what, const char *arg2, char *out, size_t n);
struct toplevel *session_terminal(struct shell *shell);
pixman_image_t *gpu_thumb(struct shell *shell, int full_w, int full_h, const struct thumb_part *parts, int n, int w, int h);
struct wlr_buffer *space_picture(struct shell *shell);
void dock_place(struct toplevel *toplevel, const struct dock_pane *pane);
void dock_apply(struct shell *shell, const struct dock_state *st);
void status_update(struct shell *shell);
struct wlr_scene_buffer *picture_of(struct toplevel *term, struct wlr_scene_tree *parent);
uint32_t dock_resize(struct toplevel *toplevel, const struct dock_pane *pane);

// wlr_xdg_toplevel_set_size asserts on a negative side, and a size worked out as box - frame on a small or
// empty box (an output changing mode, a fullscreen game switching its mode) can be negative: 0 means "the
// client chooses", which is what a box without room should ask for.
static inline uint32_t shell_toplevel_set_size(struct wlr_xdg_toplevel *toplevel, int32_t width, int32_t height) {
	return wlr_xdg_toplevel_set_size(toplevel, width < 0 ? 0 : width, height < 0 ? 0 : height);
}

void status_hold(struct shell *shell, const struct dock_state *st);
