# HyprFM knowledge layer

The knowledge layer adds tags, a rating, typed properties, a Markdown page per
file, and saved views (list, board, calendar, gallery) on top of the file
manager. **Nothing is written next to your files or into extended attributes.**
Everything lives in one local SQLite database.

## Where the data lives

| What | Path |
|---|---|
| Knowledge database | `~/.local/share/hyprfm/HyprFM/knowledge.sqlite` (Qt `AppDataLocation` + `/knowledge.sqlite`) |
| SQLite side files while HyprFM runs | `knowledge.sqlite-wal`, `knowledge.sqlite-shm` (WAL journal) |
| Shortcuts and motion settings | `~/.config/hyprfm/config.toml` (`[shortcuts]`, `[appearance] reduce_motion`) |

If `XDG_DATA_HOME` is set, the database is under `$XDG_DATA_HOME/hyprfm/HyprFM/`.

## Data model

All access goes through one serialized worker thread (`KnowledgeService` →
`KnowledgeStore`). The UI never blocks on the database. The schema version is
`PRAGMA user_version`, and migrations run forward on open.

| Table | Holds |
|---|---|
| `files` | One row per file that has knowledge. Keyed by a normalized `path_key`. Also stores size, mtime, mime type, an optional content hash, `rating` (0–5), and `missing_since_ms` when the file disappeared. |
| `tags`, `file_tags` | Tag names (unique, case-insensitive) with one of 8 colour slots, and which files carry them. |
| `property_definitions`, `file_values` | Typed properties (text, number, boolean, date, enum) and one typed value per file and property. |
| `pages` | Markdown page per file (`body_markdown`). `updated_ms` is strictly increasing and is the version used for conflict detection. |
| `saved_views` | Named views: a versioned filter AST (`query_json`) and how the view is presented. |

Rows are created only when you edit something. Opening, previewing or reading a
page never adds a `files` row.

### Pages and conflicts

The page editor autosaves 500 ms after you stop typing, using a **conditional
save**: the write lands only if the stored page is still at the version the
editor loaded. If another editor or another HyprFM window saved in between,
nothing is overwritten. A banner offers *Keep mine*, *Load theirs* or *Show
diff*. Nothing is merged silently, and no sidecar files are made.

There is **no page export in v1**. To get a page out, copy it from the editor
or read `pages.body_markdown` with `sqlite3` (see below).

## Read-only contexts

Knowledge is stored only for local, absolute paths. In these places the
inspector, the Quick Preview tags/rating/page and the page editor show values
read-only (when known) and write nothing:

- remote locations (`sftp://`, `smb://`, rclone and other GVfs/KIO URLs)
- the trash (`trash:///`, or any item with an original location)
- the file picker (portal) window
- whenever the database is unavailable (below)

## When SQLite is missing or the database is unusable

HyprFM fails soft. If Qt's `QSQLITE` driver is not installed, or the database
can't be opened (permissions, a full disk, corruption), the file manager works
normally. Knowledge surfaces show *"[!] Knowledge store unavailable"* and their
editors are disabled with the reason in a tooltip.

- Arch: `qt6-base` ships the SQLite plugin. On distros that split it out,
  install the Qt 6 SQL SQLite plugin package (for example `libqt6sql6-sqlite`
  on Debian/Ubuntu).
- Check: `ls $(qtpaths6 --plugin-dir)/sqldrivers/ | grep -i sqlite`.

## Backup, copy and restore

The database uses WAL. While HyprFM runs, recent writes can still be in
`knowledge.sqlite-wal`. Copying only `knowledge.sqlite` then gives an old or
torn snapshot.

- **Simplest:** quit every HyprFM window, then copy `knowledge.sqlite`. When the
  last connection closes, the WAL is folded back in.
- **While running:** `sqlite3 ~/.local/share/hyprfm/HyprFM/knowledge.sqlite ".backup '/path/to/knowledge-backup.sqlite'"`
  gives a consistent copy.
- **Restore:** quit HyprFM, delete `knowledge.sqlite-wal` and `-shm` if present,
  put the backup in place as `knowledge.sqlite`, and start HyprFM.
- **Start over:** quit HyprFM and move the three files away. An empty database
  is created on the next start.

Read a page or tags by hand (read-only; the WAL is honoured):

```sh
sqlite3 -readonly ~/.local/share/hyprfm/HyprFM/knowledge.sqlite \
  "SELECT f.path, p.body_markdown FROM pages p JOIN files f USING(file_id);"
```

## Moving and renaming files

A rename completed in HyprFM (the rename dialog / F2) carries the knowledge
along: after the filesystem rename succeeds the window calls
`relinkFile(oldPath, newPath)`, so tags, rating, typed properties and the
Markdown page stay attached to the same file row.

Moves and copies done in HyprFM are **not** relinked in v1. `FileOperations`
does not report a reliable old-to-new mapping, and guessing one from unordered
path lists could attach notes to the wrong file.

A file moved, renamed or deleted by another program loses the link. Its
knowledge row keeps the old path and is **not** marked missing automatically:
the store has `markMissing(fileId, ...)` and the query/model understand the
flag, but no scan or delete hook sets it in this version. The row is therefore
neither deleted nor silently attached to another path; its notes remain under
the old path for a future relink.

## Keyboard

Every rebindable key below is in `[shortcuts]` in `config.toml` and in the
Keyboard Shortcuts dialog (Ctrl+?) under **Knowledge**. The dialog marks a key
bound twice with `[!]`, because Qt then fires neither.

| Action | Default | id |
|---|---|---|
| Toggle inspector | Ctrl+I | `toggle_inspector` |
| Inspector dock / overlay | Ctrl+Shift+I | `inspector_dock` |
| Open page | Ctrl+Shift+P | `page_editor` |
| Save view | Ctrl+Shift+S | `save_view` |
| Board / calendar / gallery view | Ctrl+4 / Ctrl+5 / Ctrl+6 | `knowledge_board` / `knowledge_calendar` / `knowledge_gallery` |

While a knowledge view covers the files, **Ctrl+I** and **Ctrl+Shift+P** act on
the focused item in that view: the list row, board card or gallery card. The
calendar has no single focused card, so it uses the file list's current row
when the day list is open and otherwise the first file on the focused day (an
empty day falls back to "nothing selected").

Fixed keys (listed in the dialog, not rebindable):

- **Page editor:** Ctrl+Shift+M cycles Edit / Preview / Split.
- **Quick Preview:** 0–5 sets the rating, T edits tags in a small popover (Esc
  returns to the preview), P shows the Page tab, I opens the inspector.
- **Add property** has no key in v1; use the + button in the inspector.
- **Alt+1 … Alt+9** stay tab switching (Alt+9 = last tab). The UX draft
  proposed Alt+N for saved views, but those keys were already taken, so
  saved-view number keys are **unbound in v1**.

## Motion

```toml
[appearance]
animations_enabled = true   # false: every animation is instant
reduce_motion = false       # true: keep short fades, drop sliding and scaling
```

With `reduce_motion = true`, the inspector and page fade in and out (≤150 ms)
instead of sliding, tag chips fade instead of scaling, and Quick Preview opens
without zoom. Colour changes, focus rings and progress bars stay as they are.
Setting `animations_enabled = false` turns reduced motion on as well.

## Performance (10k / 100k)

Measured with the developer benchmark on this project's Debug build (Qt 6.12,
SQLite via `QSQLITE`, 12-core machine, WAL, page size 50). Each query is the
store's full path — `COUNT(*)` plus one page of 50 rows with tags, values and
page counts — repeated 20 times after two warm-ups; the table shows the median.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTS=ON \
      -DHYPRFM_TERMINAL=OFF -DHYPRFM_BUILD_BENCHMARKS=ON
cmake --build build --target knowledge-benchmark --parallel
./build/knowledge-benchmark 10000    # or 100000
```

| Query (page 50) | 10k total | 10k median | 100k total | 100k median |
|---|---|---|---|---|
| Full list, page 1 | 10 000 | 3.8 ms | 100 000 | 6.1 ms |
| Full list, page 10 | 10 000 | 4.0 ms | 100 000 | 6.2 ms |
| Tag `has` (`bench-tag-3`) | 2 500 | 7.6 ms | 25 000 | 44.5 ms |
| Property `eq` (`category = beta`) | 3 333 | 8.4 ms | 33 333 | 51.4 ms |
| Property date range (two `EXISTS`) | 2 968 | 10.8 ms | 29 044 | 76.1 ms |

Peak RSS (`VmHWM`): **18.2 MiB** at 10k, **18.3 MiB** at 100k. Seeding the
throwaway database took 0.28 s / 3.4 s (100k rows, ~10 MiB / ~100 MiB, four
typed values and two tags per file).

`EXPLAIN QUERY PLAN` shows:

- The full list walks `files` in `path_key` order through the unique index; no
  sort step and no table scan.
- Tag and property filters are compiled as a correlated `EXISTS` per file, so
  the plan scans all `files` and probes `file_tags` / `file_values` by primary
  key. The dedicated `file_tags_tag_file`, `file_values_text`,
  `file_values_number` and `file_values_date` indexes exist but are **not used
  by these shapes**; cost is linear in the number of files, not in the number
  of matches. That is why the selective queries get slower at 100k while page
  1 stays flat.
- Turning those filters into a join/`IN` against the indexed value tables (or
  adding `(property_id, value_type, file_id)` covering indexes) would let a
  selective tag/property query start from the match set. That is a query
  compiler/schema change, deliberately not made in this gate; the numbers above
  are the baseline to compare against.

Do not turn these into assertions: CI machines vary too much. The benchmark is
never registered with CTest and is off by default
(`-DHYPRFM_BUILD_BENCHMARKS=ON` opts in).

## Troubleshooting

| Symptom | Likely cause / fix |
|---|---|
| "[!] Knowledge store unavailable" | No `QSQLITE` plugin, or the data directory isn't writable. See above. Run `hyprfm` from a terminal to see the error. |
| Tags or ratings are greyed out | The location is remote, the trash, or the file picker. These are read-only by design. |
| A shortcut does nothing | It is bound twice. Open Ctrl+? and look for `[!]` on its row, or check `[shortcuts]` for duplicates. |
| A page shows "changed elsewhere" | Another window saved first. Choose *Keep mine*, *Load theirs* or *Show diff*. |
| Knowledge disappeared after moving files in another app | The link is lost. The rows are marked missing, not deleted. Move the file back, or relink it in HyprFM. |
