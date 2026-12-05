#!/bin/bash
# Make linuxdeploy-plugin-qt bundle QSQLITE and no other Qt SQL driver.
#
# HyprFM links Qt6::Sql for the knowledge store (src/services/knowledgestore.*),
# and that is all it needs: the QSQLITE driver. linuxdeploy-plugin-qt deploys
# *every* plugin in <QT_INSTALL_PLUGINS>/sqldrivers as soon as an ELF file
# links libQt6Sql, and fails hard on the first one whose client library is
# not installed ("ERROR: Could not find dependency: libfbclient.so.2" for
# Arch's libqsqlibase; aqt's Qt has odbc/psql/mimer drivers the same way).
# LINUXDEPLOY_EXCLUDED_LIBRARIES does not help: the dependency trace of the
# plugin fails before the exclude list is consulted.
#
# So build an overlay of the Qt plugin tree that is identical except that
# sqldrivers/ holds only libqsqlite.so, plus a qmake wrapper that reports the
# overlay as QT_INSTALL_PLUGINS. Point linuxdeploy-plugin-qt at the wrapper
# with QMAKE=... and nothing else changes.
#
# Usage: qt-sqlite-only.sh <real-qmake> <overlay-dir>
# Prints the wrapper path on stdout. Exits 3 when Qt has no QSQLITE driver.
set -euo pipefail

real_qmake="${1:?usage: qt-sqlite-only.sh <real-qmake> <overlay-dir>}"
overlay="${2:?usage: qt-sqlite-only.sh <real-qmake> <overlay-dir>}"
real_qmake="$(command -v "$real_qmake")"

# It gets rm -rf below: only an absolute path that is not / itself.
if [[ "$overlay" != /* || "$overlay" =~ ^/+$ ]]; then
    printf 'Refusing overlay dir %s: give an absolute path other than /\n' "$overlay" >&2
    exit 2
fi
overlay="${overlay%/}"

plugins="$("$real_qmake" -query QT_INSTALL_PLUGINS)"
if [[ ! -f "$plugins/sqldrivers/libqsqlite.so" ]]; then
    printf 'Qt at %s has no sqldrivers/libqsqlite.so: install the Qt SQL SQLite driver\n' "$plugins" >&2
    exit 3
fi

rm -rf "$overlay"
mkdir -p "$overlay/plugins/sqldrivers"
for entry in "$plugins"/*; do
    name="${entry##*/}"
    [[ "$name" == sqldrivers ]] && continue
    ln -s "$entry" "$overlay/plugins/$name"
done
ln -s "$plugins/sqldrivers/libqsqlite.so" "$overlay/plugins/sqldrivers/libqsqlite.so"

# -query prints every key (QT_INSTALL_PLUGINS, QT_INSTALL_PLUGINS/get, ...);
# -query QT_INSTALL_PLUGINS prints a bare value. Rewrite both forms.
cat > "$overlay/qmake" <<EOF
#!/bin/bash
out="\$("$real_qmake" "\$@")" || exit \$?
if [[ "\$*" == "-query QT_INSTALL_PLUGINS"* ]]; then
    printf '%s\n' "$overlay/plugins"
else
    printf '%s\n' "\$out" | sed -E 's#^(QT_INSTALL_PLUGINS(/[a-z]+)?):.*#\1:$overlay/plugins#'
fi
EOF
chmod +x "$overlay/qmake"
printf '%s\n' "$overlay/qmake"
