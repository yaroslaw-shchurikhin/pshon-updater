# Changelog

The project uses [Semantic Versioning](https://semver.org/). Tags are `vMAJOR.MINOR.PATCH`.

## v1.0.0

First release. Extracted from X36 Control 2.1.0 and generalized.

- GitHub release check with ETag cache, stable and prerelease channels.
- Asset selection by pattern with `{version}`, `{tag}`, `{os}`, `{arch}`.
- Streaming download with progress, cancellation, size and free space limits, SHA-256 from the asset digest or a checksums file.
- ZIP and `.tar.gz` staging with path, size, symlink and allowlist rules, Unix modes, per-file hashes.
- Journaled install with backup, rollback and recovery. Helper process with wait for exit, instance lock, UAC elevation on Windows and restart.
- WinHTTP client on Windows. `http_client_i` for other platforms.
- macOS same-signer check. PE machine and version readers.
- Optional Dear ImGui updates panel with translatable labels.
- Platform words for `{os}` and `{arch}` can be overridden per application.
