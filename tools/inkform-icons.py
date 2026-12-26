#!/usr/bin/env python3
"""Ink-Form icon pack for HyprFM (Chameleon language).

HyprFM resolves file/folder icons as
  <XDG icons>/<theme>/scalable/{places,mimetypes}/<name>.svg
and tints folder icons with the wallpaper colour (Theme.folderTint), so every
icon here is one-colour line art on transparency. Missing MIME icons fall
through the theme's Inherits= chain (Adwaita).

Run: python3 tools/inkform-icons.py [--install]
Installs to ~/.local/share/icons/InkForm
"""
import os
import sys

OUT = os.path.expanduser("~/.local/share/icons/InkForm")

HEAD = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" fill="none" '
        'stroke="#ffffff" stroke-width="3" stroke-linecap="square" '
        'stroke-linejoin="miter">')
TITLE = "<title>{}</title>"

# chamfered bottom-right corner is the pack's signature: every silhouette cuts 5 px
FOLDER = ('<path d="M7 19h16l4 6h30v25l-5 5H7z"/>'
          '<path d="M7 27h50" opacity=".5" stroke-width="1.8"/>')
DOC = ('<path d="M16 6h22l11 11v37l-4 4H16z"/>'
       '<path d="M38 6v11h11" opacity=".8" stroke-width="1.8"/>')
TERM = ('<rect x="9" y="14" width="46" height="36"/>'
        '<path d="M18 26l6 6-6 6M31 38h14" opacity=".85"/>')
BOX = ('<path d="M10 22h44v25l-4 5H14l-4-5z"/>'
       '<path d="M10 22l7-8h30l7 8" opacity=".8"/><path d="M10 30h44" opacity=".45" stroke-width="1.8"/>')

DOC_LINES = ('<path d="M24 30h20M24 38h20M24 46h12" opacity=".55" stroke-width="1.8"/>')


def svg(name, body):
    return f"{HEAD}{TITLE.format(name)}{body}</svg>"


def inside(glyph):
    """Small glyph seated in the folder's lower-right panel."""
    return FOLDER + f'<g opacity=".95">{glyph}</g>'


ICONS = {
    # ── places ──────────────────────────────────────────────────────────────
    "places/folder": FOLDER,
    "places/folder-documents": inside(
        '<path d="M36 31h8l4 4v15H36z" stroke-width="1.8"/>'
        '<path d="M44 31v4h4M39 40h7M39 45h7" stroke-width="1.6" opacity=".8"/>'),
    "places/folder-download": inside(
        '<path d="M47 30v13M41 37l6 6 6-6" stroke-width="1.8"/>'),
    "places/folder-pictures": inside(
        '<rect x="36" y="32" width="17" height="13" stroke-width="1.8"/>'
        '<path d="M37 43l5-5 4 3 3-2 3 4" stroke-width="1.6"/>'),
    "places/folder-music": inside(
        '<path d="M45 45V33l8-2v12" stroke-width="1.8"/>'
        '<circle cx="42.5" cy="46.5" r="2.6" stroke-width="1.8"/>'
        '<circle cx="50.5" cy="44.5" r="2.6" stroke-width="1.8"/>'),
    "places/folder-videos": inside(
        '<rect x="36" y="32" width="17" height="13" stroke-width="1.8"/>'
        '<path d="M42 35l5 3.5-5 3.5z" stroke-width="1.6"/>'),
    "places/folder-development": inside(
        '<path d="M41 34l-5 5 5 5M47 34l5 5-5 5" stroke-width="1.8"/>'),
    "places/folder-remote": inside(
        '<circle cx="45" cy="38" r="7.5" stroke-width="1.8"/>'
        '<path d="M37.5 38h15M45 30.5c3.2 3 3.2 12 0 15M45 30.5c-3.2 3-3.2 12 0 15" stroke-width="1.3" opacity=".8"/>'),

    # ── text ────────────────────────────────────────────────────────────────
    "mimetypes/text-x-generic": DOC + DOC_LINES,
    "mimetypes/text-plain": DOC + DOC_LINES,
    "mimetypes/text-x-script": DOC + '<path d="M23 34l6 5-6 5M33 44h8" opacity=".85"/>',
    "mimetypes/text-x-shellscript": DOC + '<path d="M23 34l6 5-6 5M33 44h8" opacity=".85"/>',
    "mimetypes/text-html": DOC + '<path d="M27 34l-7 7 7 7M37 34l7 7-7 7" stroke-width="2.1" opacity=".9"/>',
    "mimetypes/text-markdown": DOC + '<path d="M22 32h4v13h-4zM40 32h4v13h-4zM26 39h14" stroke-width="2" opacity=".9"/>',
    "mimetypes/application-json": DOC + (
        '<path d="M27 33c-3 0-3 2-3 4v3c0 2-1 3-3 3 2 0 3 1 3 3v3c0 2 0 4 3 4" stroke-width="1.8" opacity=".85"/>'
        '<path d="M41 33c3 0 3 2 3 4v3c0 2 1 3 3 3-2 0-3 1-3 3v3c0 2 0 4-3 4" stroke-width="1.8" opacity=".85"/>'),

    # ── media ───────────────────────────────────────────────────────────────
    "mimetypes/application-pdf": DOC + (
        '<rect x="20" y="29" width="28" height="18" stroke-width="1.8"/>'
        '<text x="34" y="43" text-anchor="middle" font-family="JetBrains Mono, monospace" '
        'font-size="11" font-weight="700" fill="#ffffff" stroke="none" letter-spacing="1">PDF</text>'),
    "mimetypes/image-x-generic": (
        '<rect x="9" y="13" width="46" height="38"/>'
        '<circle cx="22" cy="26" r="4.2" stroke-width="2"/>'
        '<path d="M9 43l12-11 9 8 8-6 17 15" opacity=".9"/>'
        '<path d="M51 56h5" opacity=".45" stroke-width="1.8"/>'),
    "mimetypes/video-x-generic": (
        '<rect x="8" y="14" width="48" height="36"/>'
        '<path d="M27 24l13 8-13 8z" opacity=".9"/>'
        '<path d="M8 22h48" opacity=".35" stroke-width="1.6"/>'),
    "mimetypes/audio-x-generic": (
        '<path d="M14 30v8M22 24v20M30 18v32M38 23v21M46 29v10" opacity=".95"/>'
        '<path d="M52 34v2" opacity=".45"/>'),

    # ── apps / archives ─────────────────────────────────────────────────────
    "mimetypes/application-x-executable": TERM,
    "mimetypes/application-x-shellscript": TERM,
    "mimetypes/application-x-sharedlib": (
        '<rect x="14" y="14" width="36" height="36" opacity=".9"/>'
        '<path d="M32 22v20M22 32h20M24.5 24.5l15 15M39.5 24.5l-15 15" opacity=".55" stroke-width="1.6"/>'),
    "mimetypes/application-zip": BOX + '<path d="M30 14v12h4V14z" stroke-width="1.8" opacity=".85"/>',
    "mimetypes/application-x-compressed-tar": BOX,
    "mimetypes/application-x-tar": BOX,
    "mimetypes/application-x-archive": BOX,

    # ── apps ────────────────────────────────────────────────────────────────
    "apps/hyprfm": (
        FOLDER.replace('M7 19h16l4 6h30v25l-5 5H7z', 'M7 17h16l4 6h30v27l-5 5H7z')
        + '<path d="M26 33h12M32 27v12" opacity=".6" stroke-width="1.8"/>'),
}

INDEX = """[Icon Theme]
Name=InkForm
Comment=Ink-Form line icons for HyprFM (Chameleon)
Inherits=Adwaita
Directories=scalable/places,scalable/mimetypes,scalable/apps

[scalable/places]
Size=64
Type=Scalable
Context=Places

[scalable/mimetypes]
Size=64
Type=Scalable
Context=MimeTypes

[scalable/apps]
Size=64
Type=Scalable
Context=Applications
"""

# HyprFM asks for the MIME type's own icon name first (image-jpeg, text-x-c++src…), so every type needs a name in
# this theme or it falls through to Adwaita and the grid stops looking like Ink-Form. Each type links to the shape of
# its class; types with a dedicated icon above keep it.
GENERIC_BY_CLASS = (
    ("image/", "image-x-generic"),
    ("video/", "video-x-generic"),
    ("audio/", "audio-x-generic"),
    ("text/", "text-x-generic"),
    ("inode/directory", "folder"),
    ("inode/", "text-x-generic"),
    ("application/x-executable", "application-x-executable"),
    ("application/x-sharedlib", "application-x-sharedlib"),
    ("application/x-pie-executable", "application-x-executable"),
    ("application/pdf", "application-pdf"),
    ("application/json", "application-json"),
    ("application/zip", "application-zip"),
    ("application/gzip", "application-zip"),
    ("application/x-bzip", "application-zip"),
    ("application/x-xz", "application-zip"),
    ("application/x-7z", "application-zip"),
    ("application/x-rar", "application-zip"),
    ("application/x-tar", "application-x-compressed-tar"),
    ("application/x-shellscript", "application-x-shellscript"),
    ("application/xhtml", "text-html"),
    ("application/xml", "text-x-generic"),
)

# shared-mime-info's own generic-icon names, which the icon naming spec and some apps ask for directly
GENERIC_ALIASES = {
    "text-x-generic-template": "text-x-generic",
    "x-office-document": "text-x-generic",
    "x-office-spreadsheet": "text-x-generic",
    "x-office-presentation": "text-x-generic",
    "x-office-address-book": "text-x-generic",
    "x-office-calendar": "text-x-generic",
    "package-x-generic": "application-zip",
    "font-x-generic": "text-x-generic",
    "text-x-script": "text-x-script",
}


def mime_types():
    """(icon name, mime type) pairs the system knows: the type's own name plus any <icon name=…> it declares."""
    import glob
    import re
    pairs = set()
    block = re.compile(r'<mime-type type="([^"]+)"[^>]*>(.*?)</mime-type>', re.S)
    icon = re.compile(r'<icon name="([^"]+)"')
    for xml in glob.glob("/usr/share/mime/packages/*.xml"):
        try:
            with open(xml, "r", errors="ignore") as fh:
                text = fh.read()
        except OSError:
            continue
        for mime, body in block.findall(text):
            pairs.add((mime.replace("/", "-"), mime))
            for name in icon.findall(body):
                pairs.add((name, mime))
    return pairs


def generic_for(mime):
    for prefix, icon in GENERIC_BY_CLASS:
        if mime == prefix or mime.startswith(prefix):
            return icon
    return "text-x-generic"


def main():
    install = "--install" in sys.argv
    written = 0
    for rel, body in sorted(ICONS.items()):
        name = os.path.basename(rel)
        target_dir = os.path.join(OUT, "scalable", os.path.dirname(rel))
        if install:
            os.makedirs(target_dir, exist_ok=True)
            with open(os.path.join(target_dir, name + ".svg"), "w") as fh:
                fh.write(svg(name, body))
        written += 1

    aliases = {}
    own = {os.path.basename(rel) for rel in ICONS}
    for icon, mime in mime_types():
        if icon in own or not icon:
            continue
        target = generic_for(mime)
        if icon != target:
            aliases[icon] = target
    for icon, target in GENERIC_ALIASES.items():
        if icon not in own and icon != target:
            aliases[icon] = target

    if install:
        with open(os.path.join(OUT, "index.theme"), "w") as fh:
            fh.write(INDEX)
        mime_dir = os.path.join(OUT, "scalable", "mimetypes")
        os.makedirs(mime_dir, exist_ok=True)
        for icon, target in aliases.items():
            link = os.path.join(mime_dir, icon + ".svg")
            # folder.svg lives in places/, every other shape in mimetypes/
            src = ("../places/" if target == "folder" else "") + target + ".svg"
            if os.path.islink(link):
                os.unlink(link)          # keep reruns authoritative (and repairs an old bad target)
            elif os.path.exists(link):
                continue
            os.symlink(src, link)
        print(f"installed {written} icons + {len(aliases)} MIME aliases + index.theme in {OUT}")
    else:
        print(f"{written} icons, {len(aliases)} aliases (run with --install)")


if __name__ == "__main__":
    main()
