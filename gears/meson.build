project('carbonian-gears', 'c',
  version: '0.1.4',
  license: 'MIT',
  meson_version: '>=0.61',
  default_options: ['c_std=c11', 'warning_level=2', 'buildtype=release'])

add_project_arguments('-Wno-unused-parameter', language: 'c')

wayland_client = dependency('wayland-client')
wayland_egl = dependency('wayland-egl')
egl = dependency('egl')
glesv2 = dependency('glesv2')
libm = meson.get_compiler('c').find_library('m')
wl_protocols = dependency('wayland-protocols')
scanner = find_program(
  dependency('wayland-scanner', native: true).get_variable('wayland_scanner'), native: true)

xdg_shell = wl_protocols.get_variable('pkgdatadir') / 'stable/xdg-shell/xdg-shell.xml'
protocol = [
  custom_target('xdg-shell-client-protocol.h', input: xdg_shell,
    output: 'xdg-shell-client-protocol.h', command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@']),
  custom_target('xdg-shell-protocol.c', input: xdg_shell,
    output: 'xdg-shell-protocol.c', command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@']),
]

executable('carbonian-gears', ['src/carbonian-gears.c', protocol],
  dependencies: [wayland_client, wayland_egl, egl, glesv2, libm],
  install: true)
executable('carbonian-glinfo', 'src/carbonian-glinfo.c',
  dependencies: [wayland_client, egl, glesv2],
  install: true)

# the name people reach for
install_symlink('glgears', pointing_to: 'carbonian-gears', install_dir: get_option('bindir'))

# manual pages
install_man('man/carbonian-gears.1', 'man/carbonian-glinfo.1')
install_data('mcp/carbonian-gears.json', install_dir: get_option('datadir') / 'carbonian' / 'mcp')   # carbonian-mcp's tool (gpu_info)
