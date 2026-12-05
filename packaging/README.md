# Packaging: Qt6 Sql / QSQLITE for the knowledge store

The knowledge store (`src/services/knowledgestore.*`, since ef50366) links `Qt6::Sql` and opens its
database with the **QSQLITE** driver, a Qt plugin (`<QT_INSTALL_PLUGINS>/sqldrivers/libqsqlite.so`).
Every package must ship that plugin. At runtime the app stays fail-soft: without the driver
`KnowledgeStore::ready()` reports "the SQLite driver (QSQLITE) is not available", knowledge features
stay off, and the file manager runs as before. The checks below are **build-time** gates only.

| Package | How Qt plugins are chosen | What ships QSQLITE | Change |
|---|---|---|---|
| AppImage (local `scripts/build-appimage-local.sh`) | linuxdeploy-plugin-qt deploys a module's plugins once an ELF links it. For `sql` it deploys **every** driver in `sqldrivers/` and fails hard on the first one whose client library is missing (`ERROR: Could not find dependency: libfbclient.so.2` on Arch). `LINUXDEPLOY_EXCLUDED_LIBRARIES` does not help, because the trace fails first. | Bundled: `usr/plugins/sqldrivers/libqsqlite.so` plus `usr/lib/libsqlite3.so.0` when the host Qt links the system SQLite (aqt's Qt embeds it). | `packaging/qt-sqlite-only.sh` builds a Qt plugin overlay whose `sqldrivers/` holds only QSQLITE, plus a qmake wrapper that reports it. The script exports `QMAKE=<wrapper>` for linuxdeploy. `packaging/check-sqldrivers.sh` then fails the build unless exactly QSQLITE is bundled and it resolves Qt and SQLite inside the AppDir. |
| AppImage (release, `.github/workflows/build.yml`) | Same linuxdeploy flow, on aqt Qt 6.7.3. | Same. | **Not changed here (file not owned by this lane).** See the patch below. Without it the next tagged release build is expected to fail in linuxdeploy if aqt's non-SQLite drivers miss their client libraries on the runner. |
| Flatpak (`io.github.soyeb_jim285.HyprFM.yml`) | The app uses the runtime's Qt. Nothing is deployed. | `org.kde.Platform//6.9` qtbase (sqldrivers). | Post-install `test -f "$(qtpaths6 --query QT_INSTALL_PLUGINS)/sqldrivers/libqsqlite.so"` stops the build if a runtime bump drops it. No new module. |
| AUR (`PKGBUILD`, synced verbatim by `scripts/sync-aur.sh` and `.github/workflows/aur.yml`) | System Qt. | `qt6-base` ships `libqsqlite.so` and depends on `sqlite`. | A comment on the `qt6-base` dependency only; the depends list is unchanged. The sync script and workflow copy PKGBUILD as-is, so they need no change. |
| Nix (`flake.nix`) | `wrapQtAppsHook` puts the qtbase plugins on `QT_PLUGIN_PATH`. | `kdePackages.qtbase` (`lib/qt-6/plugins/sqldrivers/libqsqlite.so`, system sqlite). | `doInstallCheck` + `installCheckPhase` asserts the plugin exists in qtbase. No new input. |

No new runtime dependency was added to any package. SQLite comes with each package's Qt
(bundled in the AppImage, from the runtime or distro elsewhere).

## Patch for `.github/workflows/build.yml` (needs the workflow owner)

In the "Build AppImage" step, before the first `linuxdeploy` call:

```bash
export QMAKE="$(packaging/qt-sqlite-only.sh "$(command -v qmake6 || command -v qmake)" "$RUNNER_TEMP/qt-sqlite-only")"
```

and right after `scripts/prune-appdir.sh AppDir`:

```bash
packaging/check-sqldrivers.sh AppDir
```

## Verify locally

```bash
bash -n packaging/*.sh scripts/build-appimage-local.sh
SMOKE_TEST=1 scripts/build-appimage-local.sh        # prints "QSQLITE driver bundled: ..."
```
