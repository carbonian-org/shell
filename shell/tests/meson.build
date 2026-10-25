# Only with -Dtests=true (the Debian build does not run them). `meson test -C BUILD --suite unit` and
# `--suite net` (the latter starts a headless test shell, about 2 minutes, see tests/README.md).
foreach t : ['test_anim']
  test(t, executable(t, 'unit' / t + '.c', dependencies: libm), suite: 'unit')
endforeach
test('quick', find_program('run.sh'), args: ['quick'], suite: 'net', timeout: 600, is_parallel: false,
  env: {'SRC_DIR': meson.project_source_root()})
