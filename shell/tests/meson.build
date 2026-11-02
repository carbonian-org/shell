# Only with -Dtests=true (the Debian build does not run them). `meson test -C BUILD --suite unit` and
# `--suite net` (the latter starts a headless test shell, about 2 minutes, see tests/README.md).
foreach t : ['test_anim']
  test(t, executable(t, 'unit' / t + '.c', dependencies: libm), suite: 'unit')
endforeach
test('ctl-verbs', find_program('ctl-verbs.sh'), suite: 'unit', env: {'SRC_DIR': meson.project_source_root()})
test('quick', find_program('run.sh'), args: ['quick'], suite: 'net', timeout: 600, is_parallel: false,
  env: {'SRC_DIR': meson.project_source_root()})

# winclient: the bare Wayland test client of the window tests (tests/windows.sh); built with the tests, never installed
wc_headers = []
foreach p : [['stable/xdg-shell/xdg-shell.xml', 'xdg-shell'], ['staging/xdg-dialog/xdg-dialog-v1.xml', 'xdg-dialog-v1'],
    ['staging/xdg-activation/xdg-activation-v1.xml', 'xdg-activation-v1']]
  wc_headers += custom_target(p[1] + '-client-protocol.h', input: protodir / p[0],
    output: p[1] + '-client-protocol.h', command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
  wc_headers += custom_target(p[1] + '-protocol.c', input: protodir / p[0],
    output: p[1] + '-protocol.c', command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
endforeach
executable('winclient', 'winclient/winclient.c', wc_headers, dependencies: dependency('wayland-client'), install: false)
