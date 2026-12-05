# Release process

1. Update `version` in `meson.build` and add a section to `CHANGELOG.md`.
2. Merge to `main`. CI must pass on all jobs (Linux GCC, macOS Apple Clang, Windows MSVC, Windows MinGW).
3. Create an annotated tag `vX.Y.Z` on that commit and push it. Never move or delete a published tag.
4. Create a GitHub release from the tag with the changelog section.
5. Update the pin in PshonKit (`modules/pshon-updater`) and in each consumer wrap to the commit of the tag.

Version rules:

- PATCH: bug fixes. No API change.
- MINOR: new API or new options. Existing code still builds and behaves the same.
- MAJOR: any change that breaks source compatibility or changes the on-disk formats (journal, `update.json`, cache, helper command line).

The on-disk formats and the helper command line are part of the public contract, because an old installed helper must be able to install a new package.
