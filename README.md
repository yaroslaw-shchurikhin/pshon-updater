# pshon-updater

Self-update library for C++20 desktop applications that publish releases on GitHub. Part of [PshonKit](https://github.com/yaroslaw-shchurikhin/PshonKit).

- Check, download, verify (SHA-256), stage and install updates with rollback.
- No blocking of the UI thread. Policy stays in the application.
- Windows, macOS and Linux. Optional Dear ImGui panel.

## Documentation

- [Integration guide](docs/integration.md): start here.
- [API reference](docs/api.md)
- [Security model](docs/security.md)
- [Release process](docs/release-process.md)
- [Changelog](CHANGELOG.md)

## Build and test

```sh
meson setup build -Dimgui=enabled
meson compile -C build
meson test -C build
```

## Users

- [X36 Control](https://github.com/yaroslaw-shchurikhin/x36_control-releases) (Windows)
- [PshonHub](https://github.com/yaroslaw-shchurikhin/PshonHub-releases) (Windows, macOS, Linux)
