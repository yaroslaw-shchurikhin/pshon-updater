# Integrating pshon-updater

This guide is for an application developer or an agent that adds self-update to a C++20 desktop application. Read it from top to bottom. Each section names the API that it uses; [api.md](api.md) gives the full reference.

## 1. What the library does

- Reads the newest release of one GitHub repository through the GitHub REST API.
- Selects the release asset for the host platform with a file name pattern.
- Downloads the asset in a background thread, with progress, cancellation and size limits.
- Verifies the SHA-256 of the asset. The source is the GitHub asset digest or a checksums file in the same release.
- Unpacks the archive (ZIP or `.tar.gz`) into a staging directory and validates every entry against your package rules.
- Installs the staged files with a separate helper process after your application exits. The helper keeps a journal and a backup, rolls back on error, recovers an interrupted install on the next start, and restarts the application.
- Optional: draws an "Updates" panel with Dear ImGui.

The library does not decide when to update. Your application owns the policy (manual, notify, download), the settings storage and the UI. The library executes.

## 2. Requirements

| Item | Requirement |
| --- | --- |
| Language | C++20 with `std::jthread` and `std::stop_token` (MSVC 19.30+, GCC 11+, Clang 17+ with libc++, Apple Clang 16+; Meson adds `-fexperimental-library` when libc++ needs it) |
| Build system | Meson 1.3 or newer |
| Dependencies | nlohmann_json 3.11+, miniz 3.x, threads. Dear ImGui only with `-Dimgui=enabled` |
| Windows | Windows 10 or newer. Links `winhttp`, `version`, `shell32`, `advapi32` |
| macOS | 11 or newer. Links `Security` and `CoreFoundation` |
| Linux | glibc with `posix_spawn` and `flock` |
| HTTP | Built-in WinHTTP client on Windows. On macOS and Linux you supply an `http_client_i` (see section 5) |

## 3. Add the dependency

### Option A: Meson wrap (recommended)

Create `subprojects/pshon-updater.wrap`. Pin `revision` to the commit of a release tag. Do not use a branch name.

```ini
[wrap-git]
url = https://github.com/yaroslaw-shchurikhin/pshon-updater.git
revision = <commit of tag v1.0.0>
depth = 1

[provide]
pshon-updater = pshon_updater_dep
pshon-updater-imgui = pshon_updater_imgui_dep
```

In `meson.build`:

```meson
updater_dep = dependency('pshon-updater',
  fallback : ['pshon-updater', 'pshon_updater_dep'],
  default_options : ['tests=disabled'])
```

With the ImGui panel:

```meson
updater_dep = dependency('pshon-updater',
  fallback : ['pshon-updater', 'pshon_updater_dep'],
  default_options : ['imgui=enabled', 'tests=disabled'])
updater_imgui_dep = dependency('pshon-updater-imgui',
  fallback : ['pshon-updater', 'pshon_updater_imgui_dep'])
```

The library resolves `imgui`, `nlohmann_json` and `miniz` with `dependency()` and a fallback. If your project already has a subproject or a wrap with the same name, Meson uses it, so there is one copy of each.

### Option B: PshonKit

Add [PshonKit](https://github.com/yaroslaw-shchurikhin/PshonKit) as a git submodule and point a wrap or a symlink at `modules/pshon-updater`. PshonKit pins every module to a released commit.

### Meson options

| Option | Type | Default | Effect |
| --- | --- | --- | --- |
| `imgui` | feature | disabled | Builds `pshon_updater_imgui_dep` with `updates_panel_t` |
| `tests` | feature | auto (disabled as a subproject) | Builds the unit tests and the test helper programs |

On Windows with MSVC, set `b_vscrt` in the parent project. Subprojects inherit it, so the CRT matches.

## 4. Decide the release layout

Your release workflow must publish assets with names that a pattern can describe. The pattern can use:

| Placeholder | Value |
| --- | --- |
| `{version}` | `1.4.0` |
| `{tag}` | `v1.4.0` |
| `{os}` | `windows`, `macos`, `linux` |
| `{arch}` | `x86_64`, `arm64` |

If your archive names use other OS or architecture words (for example `aarch64` from `uname -m`), set `updater_config_t::m_platform` and `package_rules_t::m_platform` to the words that your packaging uses.

Examples: `myapp-{tag}-windows-x64.zip`, `MyApp-{version}-{os}-{arch}.zip`, `MyApp-{version}-linux-{arch}.tar.gz`.

Tags must be SemVer with an optional `v` prefix: `v1.4.0`, `1.4.0`, `v2.0.0-rc.1`. Build metadata (`+abc`) is rejected.

Checksums: GitHub adds a `digest` (`sha256:...`) to each asset that was uploaded after June 2025. The library uses it. Also publish a checksums file (for example `SHA256SUMS.txt`, in `sha256sum` format) and set `m_checksums_asset`. With `m_require_checksum = true` (the default) the library refuses an asset that has neither.

## 5. Configure the manager

```cpp
#include <pshon/updater/updater.hpp>

namespace pu = pshon::updater;

pu::package_rules_t my_rules() {
  pu::package_rules_t r;
  r.m_flat = true;
  r.m_required = {"myapp.exe", "myapp-updater.exe"};
  r.m_allowed = {"myapp.exe", "myapp-updater.exe", "README.txt"};
  return r;
}

pu::updater_config_t my_config(const std::filesystem::path& data_dir, const std::filesystem::path& install_dir) {
  pu::updater_config_t c;
  c.m_app_name = "MyApp";
  c.m_current = *pu::parse_semver(MYAPP_VERSION);
  c.m_source.m_repo = "owner/myapp";
  c.m_asset_pattern = "myapp-{tag}-windows-x64.zip";
  c.m_checksums_asset = "SHA256SUMS.txt";
  c.m_updates_dir = data_dir / "updates";
  c.m_install_dir = install_dir;
  c.m_executable_dir = install_dir;
  c.m_helper = "myapp-updater.exe";
  c.m_package = my_rules();
  c.m_check_interval = std::chrono::hours(24);
  c.m_client_factory = [] { return pu::make_winhttp_client("MyApp-Updater", {}); };
  c.m_log = [](pu::log_level_t level, const std::string& text) { /* forward to your log */ };
  return c;
}
```

Field rules:

- `m_updates_dir` must be in a per-user writable data directory, not in the install directory. The manager keeps `check_cache.json`, `last_result.json`, `<version>/staging/` and `runner/` there.
- `m_install_dir` is the directory that the helper replaces. On macOS it is the directory that contains `MyApp.app`, and the package root is `MyApp.app`. On Linux it is the extracted package root.
- `m_helper` is relative to `m_install_dir`. Ship the helper in every package.
- `m_development_markers`: if one of these files exists in the executable directory or in up to three parent directories, the install mode is `development` and the manager does not install. Defaults: `build.ninja`, `meson-info`.
- `m_client_factory` is called once per operation on the worker thread. Return `nullptr` if no client is available; the operation then fails with an error and does not crash.

### HTTP client on macOS and Linux

Implement `http_client_i`:

```cpp
class my_client_t final : public pu::http_client_i {
 public:
  pu::http_reply_t get(const pu::http_request_t& req, const pu::http_sink_t* sink, std::stop_token stop) override;
};
```

Contract:

- Use HTTPS with certificate and host name verification. Never disable verification.
- Follow redirects only to `https://` URLs.
- Send `req.m_headers`.
- If `sink` is null, collect the body into `reply.m_body`. Stop and set `m_too_large = true` when the body exceeds `req.m_max_body`.
- If `sink` is not null, stream each chunk to `sink->m_write(data, size)`. If it returns false, stop and set `m_error` to a non-zero value. Call `sink->m_progress(received, total)` (total is 0 when unknown) and keep `reply.m_received` current.
- Check `stop.stop_requested()` between chunks. On a stop, set `m_cancelled = true` and return quickly.
- Set `m_status` to the HTTP status, `m_headers` with lowercase names (the library reads `etag`, `x-ratelimit-remaining`, `x-ratelimit-reset`), `m_timeout` on a timeout and `m_error`/`m_error_text` on a transport failure.
- Use the system or the configured proxy.

PshonHub has an adapter over Boost.Beast and OpenSSL (`src/update/http_client.cpp` in the PshonHub repository) that you can use as a model.

## 6. Lifecycle

```
start ─► recover? ─► load_state ─► run_automatic(policy) ─► [checking] ─► available ─► download ─► [downloading/verifying] ─► ready
                                                                                                                         │
                                         exit or "Restart now" ◄──────────────── launch_installer(pid, restart) ◄────────┘
                                                                                     │
                                                         helper: wait for pid ─► lock ─► journal + backup ─► replace ─► verify ─► result ─► restart
```

1. At start, before you open files in the install directory, let the helper recover an interrupted install. The helper does this when you run it with `--recover --target <install_dir>`. You can also call `recover_interrupted_install(install_dir, work_dir_name, &log)` directly.
2. Create the manager once, set `set_on_event(cb)` and call `load_state()`. The callback runs on the worker thread: only post a redraw request or a message to your UI thread.
3. Policy:
   - `manual`: do nothing at start. The user clicks "Check".
   - `notify`: `run_automatic(update_policy_t::notify)` checks if `check_due()`, and stops at `available`.
   - `download`: `run_automatic(update_policy_t::download)` also downloads and stages the update. The state becomes `ready`.
4. Read `status()` from the UI thread on each frame or event. It returns a copy under a mutex and does not block on the network.
5. `cancel()` stops a check or a download. `wait_idle()` blocks until the worker stops; call it only at shutdown.
6. To install:
   - Check `install_mode()`. Only `portable` and `needs_elevation` can install. Show `install_mode_text(mode)` otherwise.
   - Call `launch_installer(current_process_id(), restart, restart_args)` and exit the application soon after. An empty return string means success. A non-empty string is the error to show.
   - The manager copies the helper to `updates/runner/` and starts it from there, so the helper can replace its own file in the install directory.
7. On the next start, `load_state()` reads `last_result.json` and sets `m_last_install` and `m_last_install_ok`.

Only one check or download runs at a time. `check()` and `download()` return false when the manager is busy.

## 7. The helper program

Ship a small executable that calls `run_helper`:

```cpp
#include <pshon/updater/helper.hpp>

int main(int argc, char** argv) {
  pshon::updater::helper_config_t c;
  c.m_app_name = "MyApp";
  c.m_instance_lock = "MyAppUpdater";
  c.m_restart_executable = "myapp.exe";
  c.m_work_dir_name = ".myapp_update";
  c.m_install_last = {"myapp.exe"};
  c.m_rules = my_rules();
  return pshon::updater::run_helper(c, std::vector<std::string>(argv + 1, argv + argc));
}
```

On Windows, use `wmain` and convert the arguments to UTF-8. Link the helper statically if your platform allows it, because it runs while the application files are being replaced.

The helper and the application must use the same `package_rules_t`. Put the rules in one function that both programs call.

Command line (built by `helper_arguments()`):

| Arguments | Action |
| --- | --- |
| `--install --staging S --target T --version V [--pid P] [--result R] [--cleanup C] [--restart] [--restart-args A]` | Wait for process P, then install S into T |
| `--recover --target T` | Roll back an interrupted install |
| `--verify-package FILE --version V` | Stage FILE into a temporary directory with the same rules and report the result. Use this in CI |

Exit codes: 0 success, 1 install failed (rolled back), 2 usage error, 3 another helper is running, 4 the user declined elevation.

On Windows, if the target directory is not writable, the helper restarts itself with UAC elevation for the install only. The application itself never runs elevated.

## 8. Package rules

| Field | Meaning |
| --- | --- |
| `m_root` | Pattern of the one top-level directory in the archive (for example `MyApp-{version}-linux-{arch}`). Empty: no root directory |
| `m_flat` | Only files at the top level. No directories |
| `m_allowed` | Top-level names that may appear. Empty: everything that passes the other checks |
| `m_required` | Top-level names that must appear |
| `m_not_installed` | Names that are verified but not copied into the install directory (for example a manifest) |
| `m_manifest` | Optional JSON file with `version` and `files` (name to SHA-256). Checked when present |
| `m_allow_symlinks` | Symlinks are allowed only if they stay inside the package |
| `m_skip_appledouble` | Skip `._*` and `__MACOSX/` entries |
| `m_max_entry_size`, `m_max_total_size`, `m_max_entries` | Limits against archive bombs |
| `m_verify` | Your callback. It gets the staging root and the expected version. Return an empty string to accept |

Always rejected: absolute paths, `..`, drive letters, device names, duplicate names (case-insensitive), entries that escape the root, and files that are larger than they declared.

Use `m_verify` for checks that know your product: executable architecture (`pe_machine()`), embedded version (`read_product_version()` on Windows), or the code signature (`verify_same_signer()` on macOS).

## 9. ImGui panel

```cpp
pshon::updater::updates_panel_t panel;
pshon::updater::panel_style_t style;
style.m_dpi = dpi_scale;
pshon::updater::panel_host_t host;
host.m_auto_update = &settings.m_auto_update;
host.m_auto_update_label = "Update automatically";
host.m_auto_update_changed = [&] { save_settings(); };
host.m_open_url = [](const std::string& url) { open_in_browser(url); };
host.m_install_now = [&] { return manager.launch_installer(pshon::updater::current_process_id(), true, {}); };
panel.draw(manager, style, host);
```

Translate the panel with `host.m_texts` (`panel_texts_t`, English by default) and `host.m_install_mode_text` (a function that returns your text for each `install_mode_t`). Status and error messages from the manager (`status().m_message`, `m_stage`) are English.

Call `draw` inside your window on the UI thread. It never blocks. Set the colors in `panel_style_t` to match your theme. The panel shows: current and latest version, state, progress with cancel, release notes, last install result, install mode, and the buttons that the state allows.

## 10. Test your integration

- Unit-test your `package_rules_t` with a ZIP of your real build output.
- In CI, after you package a release, run `helper --verify-package <archive> --version <v>`. Fail the job if the exit code is not 0.
- Test one real upgrade from the previous published release to the new one before you announce it.

## 11. Limitations

- Only GitHub Releases (or a server with the same REST API) are supported as a source.
- The built-in HTTP client exists only on Windows.
- The library replaces files. It does not run installers (MSI, PKG, DEB).
- macOS: the install directory must be writable by the user. The library does not ask for an administrator password on macOS or Linux.
- Linux packages in system directories (`/usr`) are not supported.
- Signature checks: Windows Authenticode is not checked by the library. Use `m_verify` if you sign your binaries. macOS uses `verify_same_signer()` when your rules call it.
- There is no delta update. Each update downloads the full package.
- Status and error messages from the manager are English. The panel labels can be translated.
- `updates/check_cache.json` is not keyed by repository. If one data directory is used with two different `m_source.m_repo` values, the cached release of the other repository is shown until the next check.
