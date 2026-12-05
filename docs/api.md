# API reference

All names are in namespace `pshon::updater`. Include `<pshon/updater/updater.hpp>` for everything except the ImGui panel (`<pshon/updater/imgui_panel.hpp>`). Strings are UTF-8. Paths are `std::filesystem::path`.

Thread safety: free functions are reentrant. `update_manager_t` methods are safe to call from any thread. The `set_on_event` callback and `m_log` run on the worker thread.

## version.hpp

| Declaration | Notes |
| --- | --- |
| `struct semver_t { int m_major, m_minor, m_patch; std::string m_prerelease; }` | `str()` gives `1.2.3-rc.1`, `tag()` gives `v1.2.3-rc.1`, `is_prerelease()` |
| `operator<=>`, `operator==` | SemVer 2.0 precedence. A prerelease is lower than the release |
| `std::optional<semver_t> parse_semver(std::string_view)` | Accepts an optional `v`/`V` prefix. Rejects leading zeros, build metadata and extra text |

## release.hpp

| Declaration | Notes |
| --- | --- |
| `enum class channel_t { stable, prerelease }` | `stable` reads `/releases/latest`. `prerelease` reads `/releases?per_page=30` and takes the highest version that is not a draft |
| `struct update_source_t` | `m_repo` (`owner/name`), `m_channel`, `m_api_base`, `m_download_base`, `m_label` (shown in messages). `web_url()` is the releases page |
| `struct release_asset_t` | `m_name`, `m_url`, `m_size`, `m_sha256` (from the GitHub `digest`, lowercase hex, may be empty) |
| `struct release_t` | `m_version`, `m_tag`, `m_name`, `m_body` (release notes), `m_html_url`, `m_published_at`, `m_prerelease`, `m_draft`, `m_assets` |
| `host_platform_t host_platform()` | `{os, arch}` of the build target. `updater_config_t::m_platform` and `package_rules_t::m_platform` default to it and can be overridden |
| `expand_asset_pattern(pattern, version, platform)` | Replaces `{version}`, `{tag}`, `{os}`, `{arch}` |
| `find_asset(release, name)` | Exact name match. Returns `nullptr` if not found |
| `find_checksum(sums, name)` | Reads `sha256sum` format (`<hex>  <name>` or `<hex> *<name>`) |
| `parse_release_json`, `parse_release_list_json` | Parse GitHub API JSON. Return `std::nullopt` and set `*error` on invalid input |
| `check_for_update(client, source, current, cache, stop)` | One request with `If-None-Match`. Returns `check_result_t` with `m_status` (`up_to_date`, `available`, `no_releases`, `error`), `m_release`, `m_error`, and the new `m_etag`/`m_body` for the cache |
| `http_error_text(reply, label)` | Human-readable text for a failed reply, including rate limit reset time |

## http.hpp

| Declaration | Notes |
| --- | --- |
| `struct http_request_t` | `m_url`, `m_headers`, `m_max_body` (default 4 MiB, for non-streamed bodies) |
| `struct http_reply_t` | `m_status`, `m_error`, `m_error_text`, `m_timeout`, `m_cancelled`, `m_too_large`, `m_body`, `m_headers` (lowercase names), `m_received` |
| `struct http_sink_t` | `m_write(const char*, size_t) -> bool`, `m_progress(received, total)` |
| `class http_client_i` | `virtual http_reply_t get(const http_request_t&, const http_sink_t*, std::stop_token)`. See the contract in [integration.md](integration.md#http-client-on-macos-and-linux) |
| `using http_client_factory_t = std::function<std::unique_ptr<http_client_i>()>` | |
| `struct proxy_config_t` | `m_mode` (`automatic`, `named`, `direct`), `m_server` |
| `make_winhttp_client(user_agent, proxy)` | WinHTTP client with TLS 1.2+, HTTPS-only redirects. Returns `nullptr` on other platforms. `winhttp_available()` tells which |

## download.hpp

| Declaration | Notes |
| --- | --- |
| `struct download_options_t` | `m_max_size` (200 MiB), `m_free_space_factor` (3), `m_required_free_space`, `m_require_checksum` (true), `m_expected_sha256` |
| `download_asset(client, asset, file, options, progress, stop)` | Streams to `file + ".part"`, checks size, free space and SHA-256, then renames. Deletes the partial file on any failure. Returns `download_result_t` with `m_ok`, `m_error`, `m_cancelled`, `m_sha256` |
| `fetch_checksums(client, release, asset_name, stop)` | Downloads a small checksums asset into memory |

## package.hpp

| Declaration | Notes |
| --- | --- |
| `struct package_rules_t` | See [integration.md](integration.md#8-package-rules) |
| `stage_package(archive, staging, expected_version, rules)` | Detects ZIP or gzip tar by content. Clears `staging`, extracts, hashes every file, runs `m_verify`, then writes `update.json` into `staging`. Returns `stage_result_t` |
| `load_staged_update(staging, rules, error)` | Reads `update.json` and re-hashes every file. Returns `std::nullopt` if anything changed |
| `is_safe_relative_path(name)` | Rejects empty, absolute, `..`, `.`, drive, backslash, control characters, trailing dot or space, and Windows device names |

## installer.hpp

| Declaration | Notes |
| --- | --- |
| `struct install_options_t` | `m_staging`, `m_target`, `m_expected`, `m_rules`, `m_work_dir_name`, `m_install_last`, `m_verify_installed` |
| `install_update(options)` | Re-verifies staging, recovers any old journal, copies to `<target>/<work>/new`, writes the journal, moves originals to `backup`, moves new files in (`m_install_last` last), runs `m_verify_installed`, deletes the work dir. On error it rolls back. Returns `install_result_t` with `m_ok`, `m_error`, `m_rolled_back`, `m_access_denied`, `m_log` |
| `recover_interrupted_install(target, work_dir_name, log)` | Rolls back from the journal. Returns false and keeps the backup if it cannot restore every file |
| `can_write_directory(dir)` | Creates and deletes a probe file |

Journal format (`<target>/<work>/journal.json`): `{"state":"replacing","version":"1.2.3","files":[{"name":"app.exe","had_original":true}]}`.

## manager.hpp

| Declaration | Notes |
| --- | --- |
| `struct updater_config_t` | See [integration.md](integration.md#5-configure-the-manager) |
| `update_manager_t(config)` | No I/O in the constructor |
| `load_state()` | Reads the check cache and the last install result. No network |
| `check(download_if_available, automatic = false)` | Starts a check on the worker thread. Returns false if busy |
| `download()` | Downloads and stages the release that `check` found |
| `cancel()`, `dismiss()`, `wait_idle()` | |
| `run_automatic(policy)` | `manual` does nothing. `notify` checks. `download` checks and downloads. Only when `check_due()` |
| `status()` | Copy of `update_status_t`: `m_state`, `m_current`, `m_release`, `m_message`, `m_progress`, `m_stage`, `m_last_checked`, `m_digest_checked`, `m_auto`, `m_last_install`, `m_last_install_ok` |
| `ready_version()` | Version that is staged and verified, if any |
| `install_mode()`, `install_mode_text(mode)` | `portable`, `needs_elevation`, `development`, `unsupported`, `read_only` |
| `launch_installer(pid, restart, restart_args)` | Starts the helper from `updates/runner/`. Returns an error text or an empty string |

States: `idle`, `checking`, `up_to_date`, `no_releases`, `available`, `downloading`, `verifying`, `ready`, `error`.

## helper.hpp

| Declaration | Notes |
| --- | --- |
| `struct helper_config_t` | `m_app_name`, `m_instance_lock`, `m_restart_executable` (relative to the target), `m_work_dir_name`, `m_install_last`, `m_rules`, `m_verify_installed`, `m_log`, `m_exit_timeout_ms` (120 s), `m_failure_hint` |
| `run_helper(config, args)` | The `main` of your helper. Exit codes `helper_exit_ok` (0), `helper_exit_failed` (1), `helper_exit_usage` (2), `helper_exit_busy` (3), `helper_exit_cancelled` (4) |
| `helper_arguments(request)` | Builds the command line for `run_helper` |

The helper writes `{"ok":bool,"version":"x.y.z","message":"..."}` to the `--result` file.

## process.hpp

`current_process_id()`, `current_executable()`, `wait_for_process_exit(pid, timeout_ms)`, `launch_detached(exe, args, cwd)`, `split_command_line(text)`, `elevation_supported()`, `run_elevated(exe, args, declined)`, `instance_lock_t::acquire(name)` (named mutex on Windows, `flock` on a file in the temp directory elsewhere).

## Platform helpers

| Header | Declaration |
| --- | --- |
| `windows_pe.hpp` | `pe_machine(path)` (any OS), `pe_machine_amd64`, `pe_machine_arm64`, `read_product_version(path)` (Windows; `std::nullopt` elsewhere) |
| `codesign.hpp` | `codesign_supported()`, `verify_same_signer(candidate, reference)` (macOS: the candidate must satisfy the designated requirement of the reference; returns an error text or empty) |
| `sha256.hpp` | `sha256_t` (incremental), `sha256_hex(data)`, `sha256_file(path)`, `is_sha256_hex(text)` |
| `log.hpp` | `enum class log_level_t { info, warning, error }`, `using log_sink_t = std::function<void(log_level_t, const std::string&)>` |

## imgui_panel.hpp

`updates_panel_t::draw(manager, panel_style_t, panel_host_t)`. `panel_host_t::m_texts` (`panel_texts_t`) holds every label; `m_install_mode_text` replaces the install mode text. See [integration.md](integration.md#9-imgui-panel).
