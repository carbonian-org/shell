project('carbonian-tray', 'c',
  version: '0.1.2',
  license: 'MIT',
  meson_version: '>=0.61',
  default_options: ['c_std=gnu11', 'warning_level=2', 'buildtype=release'])

add_project_arguments('-Wno-unused-parameter', language: 'c')

executable('carbonian-tray', 'src/carbonian-tray.c',
  dependencies: dependency('libsystemd'),
  install: true)

# D-Bus starts the tray when an app looks for it
configure_file(input: 'data/org.kde.StatusNotifierWatcher.service.in',
  output: 'org.carbonian.Tray.service',
  configuration: {'bindir': get_option('prefix') / get_option('bindir')},
  install_dir: get_option('datadir') / 'dbus-1' / 'services')

# manual page
install_man('man/carbonian-tray.1')
