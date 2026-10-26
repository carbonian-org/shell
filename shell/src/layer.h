// wlr-layer-shell (layer.c): surfaces that sit on a layer of the screen. Needed by lan-mouse, which captures the
// pointer and keyboard at the edge of the screen with an overlay surface to hand them to another machine.
#pragma once

struct shell;

void layer_init(struct shell *shell);       // the global; main() calls it once the scene exists
void layer_finish(struct shell *shell);     // main() calls it before the teardown (removes the listener)
