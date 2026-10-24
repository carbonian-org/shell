project('carbonian-notify', 'c',
  version: '0.2.0',
  license: 'MIT',
  meson_version: '>=0.61',
  default_options: ['c_std=gnu11', 'warning_level=2', 'buildtype=release'])

add_project_arguments('-Wno-unused-parameter', '-DVERSION="@0@"'.format(meson.project_version()), language: 'c')

executable('carbonian-notify', 'src/carbonian-notify.c',
  dependencies: dependency('libsystemd'),
  install: true)

# D-Bus starts the daemon with the first notification
configure_file(input: 'data/org.freedesktop.Notifications.service.in',
  output: 'org.carbonian.Notify.service',
  configuration: {'bindir': get_option('prefix') / get_option('bindir')},
  install_dir: get_option('datadir') / 'dbus-1' / 'services')

# manual page
install_man('man/carbonian-notify.1')
