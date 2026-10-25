// The overview's glue (overview_glue.c). overview_open, overview_close and overview_up are declared in
// shell.h with the other core entry points. See the top of overview_glue.c for the owners.
#pragma once

struct shell;

void overview_reorder(struct shell *shell, int dx);   // Shift+arrow: move the chosen space
void overview_go(struct shell *shell, int choice);    // go to a space, or open a panel (a negative choice)
