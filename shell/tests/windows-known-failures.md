# Known failures of the window tests

Found by `tests/run.sh windows` (tests/windows.sh, client tests/winclient) on origin/main, pixman renderer, headless
1280x720. None is fixed here: the assertions are listed in `tests/windows-known.txt` so the run stays green and
prints `FIXED` when one starts to pass. "Second window" means the pane was held by another window of the app (the
test's `holder`), so the window under test floats.

## 1. A floating window gets its first size without regard to min/max (float_min, float_max, float_minmax)

- `winclient --size 400x300 --max 300x200` (second window): every configure is 901x477 (expected <= 300x200).
- `--min 900x600`: configure 901x477 (expected height >= 600). `--min 500x400 --max 700x500`: 901x477 (> max).
- Cause (reading `toplevel_commit`, carbonian-shell.c): the first size is 0.7071 of the screen minus the frame; it is
  only left to the client when the window counts as a dialog (parent, xdg_dialog, or min == max). A window with only
  a min or only a max keeps the half-screen size. The final size is right here only because winclient clamps itself;
  a client that trusts the configure (Chromium, DBeaver's popups) would not.

## 2. A window bigger than the screen is centred, so its title bar leaves the screen (dialog_huge, float_bigmin, resize_big)

- `--dialog --size 1500x900`: frame at -112,-106 (expected the top-left corner, with the title bar, on screen).
- `--min 1500x900` (second window): same position. `--resize-after 600 1600x900`: frame at -162,-106.
- `center_toplevel` centres without clamping to the screen's top-left, so the controls cannot be reached. Moving it
  by dragging the bar is impossible. Expected: clamp x and y to >= the screen's corner (the window then overflows
  right and bottom only).

## 3. Late title: `rule title:GLOB console` does not apply (rule_late.flag_console)

- Rule file `rule title:Sharing* console`, `ctl rules reload`; `winclient --title "" --title-late 500 "Sharing your screen"`
  (the first window of the app, so docked): after 1 s the window is `floating,docked,frame`, expected `console` too.
  The same title from the start works (case rule_early passes).
- Cause: `rules_apply` runs only on the first commit; `toplevel_set_title` only updates the frame and the foreign
  toplevel handle. This is the Chromium screen-share bar case: it names itself after it is mapped.

## Observations, not failures

- A window started from outside a pane docks to the (only) pane anyway; the tests rely on it (`holder`).
- The position of a small, parentless, floating window (like Chromium's share bar) is always the screen's centre;
  nothing in the protocol asks for another, so no assertion exists for "not in the middle".
- Popups (menu in a floating window, slide/flip/resize adjustments, from a docked window) all stay on screen when the
  positioner allows an adjustment. With `constraint_adjustment none` the compositor does nothing, as the protocol says.
