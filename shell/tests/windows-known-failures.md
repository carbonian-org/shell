# Known failures of the window tests

Found by `tests/run.sh windows` (tests/windows.sh, client tests/winclient), pixman renderer, headless 1280x720. The
assertions that are still real compositor bugs are listed in `tests/windows-known.txt` (a known one prints KNOWN and
does not fail the run; when it passes it prints FIXED). Today the list is empty. "Second window" means the pane was
held by another window of the app (the test's `holder`), so the window under test floats.

## Fixed

- A floating window's first size ignored its min/max (float_min, float_max, float_minmax): `toplevel_commit` now
  clamps the size the compositor picks into [min, max] (the minimum wins); dialogs and docked guests are untouched.
- A window bigger than the screen was centred past the top-left corner (dialog_huge, float_bigmin, resize_big):
  `center_toplevel` now keeps the frame's corner on the screen, so the title bar stays reachable.
- `rule title:GLOB console` with a title set late (rule_late): fixed by `rules_title_changed` (060f7dd).

## Observations, not failures

- A window started from outside a pane docks to the (only) pane anyway; the tests rely on it (`holder`).
- The position of a small, parentless, floating window (like Chromium's share bar) is always the screen's centre;
  nothing in the protocol asks for another, so no assertion exists for "not in the middle".
- Popups (menu in a floating window, slide/flip/resize adjustments, from a docked window) all stay on screen when the
  positioner allows an adjustment. With `constraint_adjustment none` the compositor does nothing, as the protocol says.
