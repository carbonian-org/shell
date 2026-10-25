// The sheets (sheets.c): the panels that slide in over the session (drawer, widgets, quick settings,
// launcher, hot spot, monitor). See the top of sheets.c for the owners. sheet_set, the one call most
// of the shell makes, is declared in shell.h with the other core entry points.
#pragma once

#include <sys/types.h>

struct shell;
struct sheet;
struct toplevel;

int sheet_tick(void *data);                       // the slide's timer
int handle_drawer_signal(int signal, void *data); // SIGUSR1: toggle the drawer
int handle_palette_signal(int signal, void *data);
int sheets_warm(void *data);                      // start the panels' terminals ahead of the first use
void sheet_mapped(struct toplevel *toplevel);     // a panel's terminal showed its first frame
void sheet_gone(struct toplevel *toplevel);       // a panel's terminal went away
struct sheet *sheet_of_pid(struct shell *shell, pid_t pid);
void sheet_configure(struct sheet *sheet, struct toplevel *toplevel);
void sheet_resize(struct sheet *sheet);           // the screen or its scale changed
