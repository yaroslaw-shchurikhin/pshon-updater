# Security model

## Threats and controls

| Threat | Control |
| --- | --- |
| Network attacker changes the download | HTTPS with certificate verification (contract for every `http_client_i`). SHA-256 from the GitHub asset digest or from the release checksums file. With `m_require_checksum` (default) an asset without a checksum is refused |
| Redirect to plain HTTP | Clients follow only `https://` redirects |
| Corrupted or truncated download | Size check against the asset size, SHA-256, gzip CRC, ZIP CRC |
| Malicious archive paths (Zip Slip) | `is_safe_relative_path`, root containment, symlink containment, no device names, duplicate detection (case-insensitive) |
| Archive bomb | Limits on entry count, entry size and total size. Free space check before download |
| Wrong product or platform in the package | `m_required`, `m_allowed` and your `m_verify` callback (PE machine, embedded version, code signature) |
| Change of staged files after verification | `load_staged_update` re-hashes every file before install and in the helper |
| Crash or power loss during install | Journal and backup. Rollback on the next helper start or with `--recover` |
| Two installers at once | Named instance lock. The second helper exits with code 3 |
| Privilege | The application never runs elevated. On Windows only the helper asks for UAC, and only if the target is not writable |

## Not covered

- The library trusts the GitHub repository and the account that publishes releases. A compromised release account can publish a matching checksum.
- Windows Authenticode is not checked. Add it in `m_verify` if you sign.
- macOS signature check is available (`verify_same_signer`), but you must call it in `m_verify`.
- No TUF-style key rotation, rollback protection beyond "newer version only", or freeze attack protection.
