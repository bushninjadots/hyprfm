#!/bin/bash
# Fail the package build unless the AppDir ships exactly the QSQLITE driver and
# it resolves inside the AppDir. Run after prune-appdir.sh, before appimagetool.
#
# This is a build-time gate only. At runtime the app stays fail-soft: without
# the driver KnowledgeStore::ready() reports "the SQLite driver (QSQLITE) is
# not available", knowledge features stay off and the file manager runs.
set -euo pipefail
appdir="${1:?usage: check-sqldrivers.sh <AppDir>}"
dir="$appdir/usr/plugins/sqldrivers"

if [[ ! -f "$dir/libqsqlite.so" ]]; then
    printf 'AppDir has no %s/libqsqlite.so: the knowledge store would be disabled\n' "$dir" >&2
    exit 1
fi
extra=$(find "$dir" -mindepth 1 ! -name libqsqlite.so -printf '%f\n')
if [[ -n "$extra" ]]; then
    printf 'Unexpected SQL drivers bundled (only QSQLITE is used):\n%s\n' "$extra" >&2
    exit 1
fi
# Host-provided libraries (glib, dbus, ...) were pruned on purpose; anything
# else the driver needs must resolve from the AppDir.
missing=$(env -u LD_LIBRARY_PATH ldd "$dir/libqsqlite.so" | sed -n 's/^[[:space:]]*\([^ ]*\) => not found.*/\1/p')
if [[ -n "$missing" ]]; then
    printf 'libqsqlite.so has unresolved dependencies:\n%s\n' "$missing" >&2
    exit 1
fi
# Qt and SQLite (when the driver links it instead of embedding it) must come
# from the AppDir, not from whatever the build host happens to have.
outside=$(env -u LD_LIBRARY_PATH ldd "$dir/libqsqlite.so" \
    | awk -v appdir="$(cd "$appdir" && pwd)" '$1 ~ /^lib(Qt6|sqlite3)/ && index($3, appdir "/") != 1 { print $1 " => " $3 }')
if [[ -n "$outside" ]]; then
    printf 'libqsqlite.so resolves these outside the AppDir:\n%s\n' "$outside" >&2
    exit 1
fi
printf 'QSQLITE driver bundled: %s\n' "$dir/libqsqlite.so"
