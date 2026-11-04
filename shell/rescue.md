# When the graphics break

Carbonian lives in tmux, so a broken video driver or a hung GPU never takes your work with it:
the session, its windows and panes keep running underneath. Three ways back to a terminal,
from the gentlest:

1. **Ctrl+Alt+F2 … F6** — a text console with its own login. Works while the graphical session
   still answers. `tmux attach` there brings your session back.
2. **Ctrl+Alt+Backspace, held for a second or pressed twice** — for a session that froze (the screen stops,
   Ctrl+Alt+F2 does nothing). `carbonian-rescue`, a small service running apart from the
   graphics, reads the keyboard directly, stops the compositor (never your programs) and
   switches to tty2, where a line says what happened. tty1 carries on in text, with the same
   tmux session.
3. **"Carbonian (text, no graphics: the GPU free for CUDA)" in the boot menu** (hold Shift or Esc
   while booting) — when the graphics fail at every boot (a driver update gone wrong), or to leave
   the GPU whole to computing. The kernel starts with `nomodeset`, and the login goes straight to
   tmux on the console: fix, then reboot normally. NVIDIA's `nvidia.ko` still loads, so CUDA works
   with no compositor holding the GPU's memory. `GRUB_CARBONIAN_TEXT_KERNEL` in
   `/etc/default/grub.d/` picks its kernel (default the newest); `GRUB_GFXPAYLOAD_LINUX` its mode.

Last resorts, from the kernel itself: **Alt+SysRq+K** kills whatever holds the current console
(the compositor) and frees it; **Alt+SysRq+B** reboots at once. Over the network, `ssh` always
works.

In VirtualBox the host takes Ctrl+Alt+F*: use the host key (Right Ctrl) + F2, and Right Ctrl +
Backspace twice for the rescue.
