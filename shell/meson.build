project('carbonian-shell', 'c',
  version: '0.24.1',
  license: 'MIT',
  meson_version: '>=0.60',
  default_options: ['c_std=c11', 'warning_level=2', 'buildtype=release'])

add_project_arguments('-DWLR_USE_UNSTABLE', '-Wno-unused-parameter', language: 'c')
# floating windows and panes (float button, Super+T): off by default until the mode is reworked
add_project_arguments('-DCARBONIAN_FLOATING=' + (get_option('floating') ? '1' : '0'), language: 'c')

wlroots = dependency('wlroots-0.20')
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
foreach x : ['virtual-keyboard-unstable-v1', 'wlr-output-management-unstable-v1', 'input-method-unstable-v2', 'wlr-virtual-pointer-unstable-v1', 'wlr-output-power-management-unstable-v1', 'wlr-gamma-control-unstable-v1', 'wlr-data-control-unstable-v1']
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
    ['staging/cursor-shape/cursor-shape-v1.xml', 'cursor-shape-v1-protocol.h'],
    ['unstable/tablet/tablet-unstable-v2.xml', 'tablet-unstable-v2-protocol.h'],
    ['unstable/tablet/tablet-unstable-v2.xml', 'tablet-v2-protocol.h'],
    ['unstable/xdg-foreign/xdg-foreign-unstable-v1.xml', 'xdg-foreign-unstable-v1-protocol.h'],
    ['unstable/xdg-foreign/xdg-foreign-unstable-v2.xml', 'xdg-foreign-unstable-v2-protocol.h'],
    ['unstable/idle-inhibit/idle-inhibit-unstable-v1.xml', 'idle-inhibit-unstable-v1-protocol.h'],
    ['staging/ext-idle-notify/ext-idle-notify-v1.xml', 'ext-idle-notify-v1-protocol.h'],
    ['unstable/relative-pointer/relative-pointer-unstable-v1.xml', 'relative-pointer-unstable-v1-protocol.h'],
    ['unstable/pointer-constraints/pointer-constraints-unstable-v1.xml', 'pointer-constraints-unstable-v1-protocol.h'],
    ['staging/ext-session-lock/ext-session-lock-v1.xml', 'ext-session-lock-v1-protocol.h'],
    ['staging/fractional-scale/fractional-scale-v1.xml', 'fractional-scale-v1-protocol.h'],
    ['unstable/text-input/text-input-unstable-v3.xml', 'text-input-unstable-v3-protocol.h'],
    ['unstable/keyboard-shortcuts-inhibit/keyboard-shortcuts-inhibit-unstable-v1.xml', 'keyboard-shortcuts-inhibit-unstable-v1-protocol.h'],
    ['staging/tearing-control/tearing-control-v1.xml', 'tearing-control-v1-protocol.h'],
    ['staging/security-context/security-context-v1.xml', 'security-context-v1-protocol.h'],
    ['staging/content-type/content-type-v1.xml', 'content-type-v1-protocol.h'],
    ['staging/alpha-modifier/alpha-modifier-v1.xml', 'alpha-modifier-v1-protocol.h'],
    ['staging/xdg-dialog/xdg-dialog-v1.xml', 'xdg-dialog-v1-protocol.h'],
    ['staging/xdg-system-bell/xdg-system-bell-v1.xml', 'xdg-system-bell-v1-protocol.h'],
    ['staging/xdg-toplevel-icon/xdg-toplevel-icon-v1.xml', 'xdg-toplevel-icon-v1-protocol.h'],
    ['staging/xdg-toplevel-tag/xdg-toplevel-tag-v1.xml', 'xdg-toplevel-tag-v1-protocol.h'],
    ['staging/ext-image-capture-source/ext-image-capture-source-v1.xml', 'ext-image-capture-source-v1-protocol.h'],
    ['staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml', 'ext-image-copy-capture-v1-protocol.h'],
    ['staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml', 'ext-foreign-toplevel-list-v1-protocol.h'],
    ['staging/ext-data-control/ext-data-control-v1.xml', 'ext-data-control-v1-protocol.h'],
    ['staging/linux-drm-syncobj/linux-drm-syncobj-v1.xml', 'linux-drm-syncobj-v1-protocol.h'],
  ]
  protocol_headers += custom_target(p[1],
    input: protodir / p[0], output: p[1],
    command: [scanner, 'server-header', '@INPUT@', '@OUTPUT@'])
endforeach

# carbonian-screend (screen/): phones and tablets on a USB cable as more screens. Built wherever wayland-client is; its encoders are NVENC (ffnvcodec's
# headers, opened at run time) and V4L2 (the Pi's VideoCore).
ffnvcodec = dependency('ffnvcodec', required: false)
wayland_client = dependency('wayland-client', required: false)
if wayland_client.found()
  screen_src = ['screen/carbonian-screend.c', 'screen/enc.c', 'screen/enc_v4l2.c']
  foreach p : [
      [protodir / 'staging/ext-image-capture-source/ext-image-capture-source-v1.xml', 'ext-image-capture-source-v1'],
      [protodir / 'staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml', 'ext-image-copy-capture-v1'],
      [protodir / 'staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml', 'ext-foreign-toplevel-list-v1'],
      [meson.current_source_dir() / 'protocols/wlr-virtual-pointer-unstable-v1.xml', 'wlr-virtual-pointer-unstable-v1'],
    ]
    screen_src += custom_target(p[1] + '-client-protocol.h', input: p[0], output: p[1] + '-client-protocol.h',
      command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
    screen_src += custom_target(p[1] + '-protocol.c', input: p[0], output: p[1] + '-protocol.c',
      command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
  endforeach
  screen_deps = [wayland_client, dependency('threads')]
  screen_args = []
  if ffnvcodec.found()   # NVIDIA's encoder (amd64); a machine without it uses the V4L2 one (the Pi's) or none
    screen_src += 'screen/nvenc.c'
    screen_deps += ffnvcodec
    screen_args += '-DHAVE_NVENC'
  endif
  libusb = dependency('libusb-1.0', required: false)   # the USB accessory transport; without it only the network one is built
  if libusb.found()
    screen_deps += libusb
    screen_args += '-DHAVE_LIBUSB'
  endif
  executable('carbonian-screend', screen_src, dependencies: screen_deps, c_args: screen_args, install: true)
  install_man('man/carbonian-screend.1')
endif

executable('carbonian-shell',
  ['src/xr.c', 'src/vkbd.c', 'src/carbonian-shell.c', 'src/text.c', 'src/canvas.c', 'src/greeter.c', 'src/frame.c', 'src/shutdown.c', 'src/handoff.c', 'src/dock.c', 'src/panes.c', 'src/controls.c', 'src/overview.c', 'src/wallpaper.c', 'src/palette.c', 'src/ime.c', 'src/toasts.c', 'src/style.c', 'src/rules.c', 'src/keyhints.c', 'src/pens.c', 'src/bell.c', 'src/capture.c', 'src/gestures.c', 'src/sheets.c', 'src/ctl.c', 'src/lock.c', 'src/animations.c', 'src/hotcorner.c', 'src/overview_glue.c', 'src/thumbs.c', 'src/slide.c', 'src/screens.c', protocol_headers],
  dependencies: [wlroots, wayland_server, xkbcommon, fcft, pixman, libdrm, libm, libsystemd, libinput],
  install: true)

install_data('carbonian-session', 'carbonian-greeter', 'carbonian-drawer', 'carbonian-widgets', 'carbonian-quick', 'carbonian-launch', 'carbonian-hotspot', 'carbonian-monitor', 'carbonian-respawn', 'carbonian-dgpu', 'carbonian-gpu-driver', 'carbonian-lock', 'carbonian-suspend', 'carbonian-idle', 'carbonian-shot', 'carbonian-fresh', 'carbonian-foot', 'carbonian-rename', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')

# the way out of a hung graphical session (a root service, apart from the compositor)
executable('carbonian-rescue', 'src/carbonian-rescue.c', install: true, install_dir: get_option('sbindir'))
executable('carbonian-ctl', 'src/carbonian-ctl.c', install: true)

# the tools carbonian-mcp makes of these programs (its manifests: devtools/mcp/src/manifest.rs in carbonian)
install_data('mcp/carbonian-shell.json', install_dir: get_option('datadir') / 'carbonian' / 'mcp')
install_data('carbonian-gpu-env', install_dir: get_option('prefix') / 'lib' / 'carbonian')
install_data('70-carbonian-gpu.rules', install_dir: get_option('prefix') / 'lib' / 'udev' / 'rules.d')

# manual pages
install_man(
  'man/carbonian-ctl.1', 'man/carbonian-dgpu.1', 'man/carbonian-drawer.1', 'man/carbonian-foot.1',
  'man/carbonian-fresh.1', 'man/carbonian-gpu-driver.1', 'man/carbonian-greeter.1', 'man/carbonian-hotspot.1',
  'man/carbonian-idle.1', 'man/carbonian-launch.1', 'man/carbonian-lock.1', 'man/carbonian-monitor.1',
  'man/carbonian-quick.1', 'man/carbonian-rename.1', 'man/carbonian-respawn.1', 'man/carbonian-session.1', 'man/carbonian-shell.1',
  'man/carbonian-shot.1', 'man/carbonian-suspend.1', 'man/carbonian-widgets.1',
  'man/carbonian-state.5', 'man/display.conf.5', 'man/idle.conf.5', 'man/input.conf.5', 'man/screens.conf.5',
  'man/carbonian-rescue.8')

if get_option('tests')
  subdir('tests')
endif
