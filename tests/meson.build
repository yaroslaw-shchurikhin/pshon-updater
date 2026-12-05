doctest_dep = dependency('doctest', fallback : ['doctest', 'doctest_dep'])

test_app = executable('pshon_test_app', 'test_app_main.cpp')
test_helper = executable('pshon_test_helper', 'test_helper_main.cpp',
  cpp_args : lib_args,
  dependencies : [pshon_updater_dep])

test_args = lib_args + cpp.get_supported_arguments(['-Wno-missing-field-initializers'])

unit_tests = executable('pshon_updater_tests',
  'test_main.cpp',
  'support.cpp',
  'test_download.cpp',
  'test_helper.cpp',
  'test_install.cpp',
  'test_manager.cpp',
  'test_package.cpp',
  'test_release.cpp',
  cpp_args : test_args,
  dependencies : [pshon_updater_dep, doctest_dep, miniz_dep, json_dep])

test('unit', unit_tests,
  env : {'PSHON_TEST_APP' : test_app.full_path(), 'PSHON_TEST_HELPER' : test_helper.full_path()},
  depends : [test_app, test_helper],
  timeout : 120)
