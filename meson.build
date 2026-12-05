project('pshon-updater', 'cpp',
  version : '1.0.0',
  meson_version : '>=1.3.0',
  default_options : [
    'cpp_std=c++20',
    'warning_level=3',
    'buildtype=debugoptimized',
    'miniz:default_library=static',
    'miniz:examples=false',
  ])

cpp = meson.get_compiler('cpp')
host_system = host_machine.system()

lib_args = []
if host_system == 'windows'
  lib_args += ['-DUNICODE', '-D_UNICODE', '-DWIN32_LEAN_AND_MEAN', '-DNOMINMAX', '-D_WIN32_WINNT=0x0A00']
  if cpp.get_argument_syntax() == 'msvc'
    lib_args += ['/utf-8', '/permissive-', '/Zc:__cplusplus']
  endif
endif

stop_token_probe = '''#include <stop_token>
#include <thread>
int main() { std::jthread t([](std::stop_token s) { (void)s.stop_requested(); }); return 0; }
'''
std_args = []
if cpp.get_argument_syntax() != 'msvc' and not cpp.links(stop_token_probe, args : ['-std=c++20'], name : 'std::jthread')
  if cpp.links(stop_token_probe, args : ['-std=c++20', '-fexperimental-library'], name : 'std::jthread with -fexperimental-library')
    std_args += '-fexperimental-library'
  else
    error('The C++ standard library does not provide std::jthread and std::stop_token')
  endif
endif
lib_args += std_args

json_dep = dependency('nlohmann_json', version : '>=3.11', fallback : ['nlohmann_json', 'nlohmann_json_dep'])
miniz_dep = dependency('miniz', fallback : ['miniz', 'miniz_dep'],
                       default_options : ['default_library=static', 'examples=false'])
threads_dep = dependency('threads')

platform_deps = []
if host_system == 'windows'
  foreach l : ['winhttp', 'version', 'shell32', 'advapi32']
    platform_deps += cpp.find_library(l)
  endforeach
elif host_system == 'darwin'
  platform_deps += dependency('appleframeworks', modules : ['Security', 'CoreFoundation'])
endif

inc = include_directories('include')

core_sources = files(
  'src/archive.cpp',
  'src/codesign.cpp',
  'src/download.cpp',
  'src/fs.cpp',
  'src/helper.cpp',
  'src/installer.cpp',
  'src/manager.cpp',
  'src/package.cpp',
  'src/process.cpp',
  'src/release.cpp',
  'src/sha256.cpp',
  'src/version.cpp',
  'src/windows_pe.cpp',
  'src/winhttp_client.cpp',
)

pshon_updater_lib = static_library('pshon_updater', core_sources,
  include_directories : inc,
  cpp_args : lib_args,
  dependencies : [json_dep, miniz_dep, threads_dep] + platform_deps)

pshon_updater_dep = declare_dependency(link_with : pshon_updater_lib, include_directories : inc,
  compile_args : std_args, link_args : std_args,
  dependencies : [threads_dep] + platform_deps)
meson.override_dependency('pshon-updater', pshon_updater_dep)

imgui_dep = dependency('imgui', required : get_option('imgui'), fallback : ['imgui', 'imgui_dep'])
if imgui_dep.found()
  pshon_updater_imgui_lib = static_library('pshon_updater_imgui', 'src/imgui_panel.cpp',
    include_directories : inc,
    cpp_args : lib_args,
    dependencies : [imgui_dep])
  pshon_updater_imgui_dep = declare_dependency(link_with : pshon_updater_imgui_lib,
    dependencies : [pshon_updater_dep, imgui_dep])
  meson.override_dependency('pshon-updater-imgui', pshon_updater_imgui_dep)
endif

build_tests = get_option('tests').disable_auto_if(meson.is_subproject()).allowed()
if build_tests
  subdir('tests')
endif
