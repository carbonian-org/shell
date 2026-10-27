// The control socket (ctl.c): $XDG_RUNTIME_DIR/carbonian-shell.sock and every verb of carbonian-ctl.
// See the top of ctl.c for the owners.
#pragma once

#include <stddef.h>

struct shell;

// start listening; the path is written to `path` (empty when it could not be bound); main() unlinks it
void ctl_listen(struct shell *shell, char *path, size_t n);
// "watch": the connections that stay open and get the state line again whenever it changes
void ctl_notify(struct shell *shell);   // the state may have changed: tell the watchers that saw another one
void ctl_watchers_close(void);          // main(), on the way out
