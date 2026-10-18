# carbonian-shell

The desktop of [Carbonian](https://github.com/carbonian-org/carbonian): a Wayland compositor
(wlroots 0.18) built around tmux. Panes, windows and floating panes are tmux's; the compositor
frames them, gives their edges handles, docks a graphical program into the pane that started it,
and draws the panels around them: the drawer, the widgets, quick settings, the launcher and the
overview of spaces. It answers on a socket, `carbonian-ctl`.

| Directory | Package | What |
|---|---|---|
| `shell/` | carbonian-shell | the compositor, carbonian-ctl, the session and the panel scripts |
| `notify/` | carbonian-notify | the notification daemon, into the drawer |
| `tray/` | carbonian-tray | StatusNotifierItem tray in the tmux status line |
| `gears/` | carbonian-gears | the three gears in OpenGL ES, a GPU check and a demo |

Each directory is a Debian source package (meson): `dpkg-buildpackage -b` in it, or
`meson setup out && ninja -C out` to work on it. It runs on a PC (Debian 13, amd64) and on a
Raspberry Pi 2 (vc4, KMS).

MIT, see `LICENSE`. `shell/src/carbonian-shell.c` began as tinywl (wlroots, CC0 1.0).
