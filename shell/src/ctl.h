// The control socket (ctl.c): $XDG_RUNTIME_DIR/carbonian-shell.sock and every verb of carbonian-ctl.
// See the top of ctl.c for the owners.
#pragma once

#include <stddef.h>

struct shell;

// start listening; the path is written to `path` (empty when it could not be bound); main() unlinks it
void ctl_listen(struct shell *shell, char *path, size_t n);
