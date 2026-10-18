project('carbonian-shell', 'c',
  version: '0.20.1',
  license: 'MIT',
  meson_version: '>=0.60',
  default_options: ['c_std=c11', 'warning_level=2', 'buildtype=release'])

add_project_arguments('-DWLR_USE_UNSTABLE', '-Wno-unused-parameter', language: 'c')

wlroots = dependency('wlroots-0.18')
wayland_server = dependency('wayland-server')
xkbcommon = dependency('xkbcommon')
fcft = dependency('fcft')
pixman = dependency('pixman-1')
libdrm = dependency('libdrm')
libsystemd = dependency('libsystemd')
libinput = dependency('libinput')
libm = meson.get_compiler('c').find_library('m')
wl_protocols = dependency('wayland-protocols')
scanner = find_program(
  dependency('wayland-scanner', native: true).get_variable('wayland_scanner'), native: true)

# the wlroots headers include the generated server headers of these protocols
protodir = wl_protocols.get_variable('pkgdatadir')
protocol_headers = []
foreach x : ['virtual-keyboard-unstable-v1']
  protocol_headers += custom_target(x + '-protocol.h',
    input: 'protocols' / x + '.xml', output: x + '-protocol.h',
    command: [scanner, 'server-header', '@INPUT@', '@OUTPUT@'])
endforeach
protocol_headers += custom_target('wlr-screencopy-unstable-v1-protocol.h',
  input: 'protocols/wlr-screencopy-unstable-v1.xml', output: 'wlr-screencopy-unstable-v1-protocol.h',
  command: [scanner, 'server-header', '@INPUT@', '@OUTPUT@'])
foreach p : [
    ['stable/xdg-shell/xdg-shell.xml', 'xdg-shell-protocol.h'],
    ['unstable/xdg-decoration/xdg-decoration-unstable-v1.xml', 'xdg-decoration-unstable-v1-protocol.h'],
    ['unstable/xdg-output/xdg-output-unstable-v1.xml', 'xdg-output-unstable-v1-protocol.h'],
  ]
  protocol_headers += custom_target(p[1],
    input: protodir / p[0], output: p[1],
    command: [scanner, 'server-header', '@INPUT@', '@OUTPUT@'])
endforeach

executable('carbonian-shell',
  ['src/carbonian-shell.c', 'src/text.c', 'src/canvas.c', 'src/greeter.c', 'src/frame.c', 'src/shutdown.c', 'src/handoff.c', 'src/dock.c', 'src/panes.c', 'src/controls.c', 'src/overview.c', 'src/palette.c', protocol_headers],
  dependencies: [wlroots, wayland_server, xkbcommon, fcft, pixman, libdrm, libm, libsystemd, libinput],
  install: true)

install_data('carbonian-session', 'carbonian-greeter', 'carbonian-drawer', 'carbonian-widgets', 'carbonian-quick', 'carbonian-launch', 'carbonian-respawn', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')

# the way out of a hung graphical session (a root service, apart from the compositor)
executable('carbonian-rescue', 'src/carbonian-rescue.c', install: true, install_dir: get_option('sbindir'))
executable('carbonian-ctl', 'src/carbonian-ctl.c', install: true)
