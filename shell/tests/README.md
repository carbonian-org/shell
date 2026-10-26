# Regression net of carbonian-shell

Goal (docs/adr/0003): catch crashes like the double `wlr_buffer_unlock` in `overview.c` (fixed in e44c7b6)
before a release, without touching the user's session.

## How it works

`run.sh` builds the shell with AddressSanitizer + UBSan in its own directory (`../../shell-build-asan`, via
`build-asan.sh`), starts a **headless** instance (`WLR_BACKENDS=headless`, GLES2 on llvmpipe with
`WLR_RENDERER_ALLOW_SOFTWARE=1`) and drives it with `carbonian-ctl`. The instance is fully isolated: its own
`XDG_RUNTIME_DIR`, `HOME`, `TMUX_TMPDIR` and `XDG_CONFIG_HOME` under `/run/user/UID/ct.XXXXXX` (short: socket
paths are limited to 108 bytes), started with `env -i` in its own session. The installed
`/usr/bin/carbonian-shell` and its socket `/run/user/1000/carbonian-shell.sock` are never used. Only the PID
the script started is signalled; the work directory is removed at exit (on failure the log and pictures are
copied to `/tmp/carbonian-shell-tests-last`).

A run fails (exit 1, with the first sanitizer lines and the log tail) when: the shell dies or exits; a ctl verb
gets no reply in 15 s (hang) or an answer that is not `ok`/`unavailable`; a panel's state (`ctl state`) does not
follow open/close; the log contains `ERROR: AddressSanitizer`, `runtime error:`, `Assertion`, `Segmentation`,
`Aborted`, ...; a golden picture differs beyond its threshold.

## Levels

| Command | What | Time |
|---|---|---|
| `tests/run.sh quick` | build, smoke, churn of every panel, overview 110 times + 60 toggles, overview with panels in between (the e44c7b6 sequence), style/filter/animations/hints/dnd/toasts cycling, rules reload, junk on the socket | about 95 s (+ the build the first time) |
| `tests/run.sh soak N` | the churn loop for N minutes (rounds are about 90 s; the last round finishes) | N min |
| `tests/run.sh golden` | grim screenshots of 6 states against `golden/*.png` | about 17 s |
| `tests/run.sh windows [PREFIX]` | placement and size of windows with `tests/winclient` (below), no sanitizers, software renderer (`TEST_RENDERER`, default pixman here) | about 50 s |
| `tests/run.sh update-golden` | rewrite `golden/*.png` from the current build (check them by eye before committing) | about 17 s |
| `meson setup B -Dtests=true && meson test -C B --suite unit` / `--suite net` | the C unit tests / the `quick` level through meson (off by default: the Debian build does not run it) | |

Environment: `NO_BUILD=1` (reuse the build), `BUILD_DIR`, `SRC_DIR` (test another source tree, e.g. a worktree),
`CYCLES=N` (multiply the loops), `KEEP=1` (keep the work dir), `LEAKS=1` (LeakSanitizer at exit; off by
default, `lsan.supp` is empty and ready for suppressions), `GOLDEN_THRESHOLD` (percent of pixels, default 1.0).

## Window tests (`tests/run.sh windows`)

`winclient/winclient.c` is a toolkit-free Wayland client (wayland-client, xdg-shell, xdg-dialog, wl_shm; built by meson
with `-Dtests=true`, never installed). It makes windows of the kinds real apps make from its command line (`--size`,
`--min`, `--max`, `--fixed`, `--parent N` with `--next` for a second window, `--dialog`, `--title-late MS T`,
`--resize-after MS WxH`, `--shadow N`, `--popup WxH` with a positioner, `--fullscreen`, `--maximize`; the head of the
file lists them), draws its size on a solid colour and prints every configure, map, commit and popup position.
`windows.sh` starts an isolated headless shell (own build dir `../../shell-build-wintest`, `WIN_BUILD_DIR`), runs the
client for each case and asserts on `carbonian-ctl windows` (one line per mapped window: geometry, frame, flags, app_id,
title; read only) and on the client's own log. Cases hold the pane with a first window so the one under test floats; the
`dialog_alone`, `rule_*` and `popup_docked` cases use the free pane. `tests/run.sh windows float_` runs the cases
whose name starts with `float_`; `VERBOSE=1` prints the passes. A failing id listed in `windows-known.txt` is a bug already
written in `windows-known-failures.md`: it prints KNOWN and does not fail; one that passes prints FIXED. `yad` (GTK) is
used for one case when installed. A new case: a `case_win_NAME` function in `windows.sh` (`begin`, `hold`, `cl_start`,
`cl_wait`, `settle`, `chk*`, `finish`).

`run.sh` waits for the control socket and 8 s of warm-up instead of the `panels started` line (that line is only printed
with the `/tmp/carbonian-debug-startup` probe file, which the tests must not create).

## Sanitizer notes

Address + undefined sanitizers work with the system libwlroots/libwayland (not instrumented, so frames inside
them show as bare addresses, but the shell's own frames are symbolised). `-Db_lundef=false` is needed. The
shell runs with `halt_on_error=0` so UBSan reports are logged and counted by the scan instead of stopping the
run. `-Wall -Wextra` (meson `warning_level=2`, `-Wno-unused-parameter`): **0 warnings** in a fresh build.

## Golden pictures

Six states: empty session, `style scanlines`, `style crt`, `filter sepia|grayscale|invert`, at 1280x720 with
animations off. `compare.py` counts pixels differing by more than 24 in any channel, ignores the top 40 rows
(status line with the clock), and passes under 1.0%. Measured noise between runs is 0.01 to 0.03%, so the
threshold has a wide margin; widgets/overview goldens were left out because their content (tmux, clock,
monitor values) moves. llvmpipe output is deterministic enough here, but a different machine's rasteriser may
need `update-golden` once.

## Adding a case

Add a function `case_xxx` to `cases.sh` using `expect VERB ARG` (fails the run unless the reply is `ok`),
`ctl VERB` (sets `$reply`), `state_of PANEL`, `fail "msg"` (counts, continues) and `check_log "where"` (dies at
the first sanitizer report). Call it from the `quick` and `soak` branches of `run.sh`. For a pure function add
a `tests/unit/test_*.c` modelled on `test_anim.c` and list it in `tests/meson.build`.

## Never used (they act on the real machine or the user's files)

`palette` (writes system files), `lock`, `idle`, `power`, `display`, `scale` (change the real outputs/config),
`shot` (opens the picker), `night`, `hotspot reload`; and everything that touches /etc, /var, systemd, greetd,
autologin, carbonian-sync. `style`/`filter`/`animations`/`hints`/`dnd`/`toasts`/`rules reload` run, but against
the test instance's own `XDG_CONFIG_HOME`.

## Not covered / needs a real display

Multiple tmux windows (spaces) and gestures (no ctl verb for them; needs virtual devices, see
`control/tools/devices`), real guests (Chromium, GIMP), the NVIDIA/Pi renderers, GL features of the curve
shader on real hardware, the login greeter, touch and pen, timing under real vsync. The headless backend has
one 1280x720 output with no input devices.

## Proof that the net catches e44c7b6

In a scratch worktree at 7bff405 with the pre-fix `overview_show` put back (the two extra
`if (o->hotspot) wlr_buffer_unlock(...)` / `if (o->monitor) wlr_buffer_unlock(...)` lines, and the matching
unlocks removed from `overview_destroy`), `BUILD_DIR=... SRC_DIR=<worktree>/shell tests/run.sh quick`:

```
case smoke
case panels
case overview
FAIL: the shell is gone or gave no reply at 'carbonian-ctl overview open' ()
==...==ERROR: AddressSanitizer: SEGV on unknown address 0x000000000adc ... READ memory access
    #0 wlr_buffer_unlock (libwlroots-0.20.so)
    #4 tiles_destroy ../tree/shell/src/overview.c:286
    #5 overview_show ../tree/shell/src/overview.c:392
    #6 overview_open carbonian-shell.c:3855
evidence (log, pictures): /tmp/carbonian-shell-tests-last          (exit 1, 44 s)
```

On the current tree (7bff405):

```
case smoke / panels / overview / overview+panels / looks / misc
PASS (quick, 95 s)
```

(With the system libwlroots the failure shows as this SEGV in the second overview opening; a wlroots built
with assertions would print `Assertion buffer->n_locks > 0` instead. Either is caught.)
