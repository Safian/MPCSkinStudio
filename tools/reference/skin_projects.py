# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Skin projects: import a ZIP or a skin / plugin folder into an editable project, export it again.

A project is a folder `<store>/<id>/` holding `project.json` and the editable skin in `skin/`.
Import never creates a project unless a skin was found and opens; a bad source raises and leaves nothing behind.
"""
import hashlib
import json
import re
import shutil
import tempfile
import time
import unicodedata
import zipfile
from pathlib import Path, PurePosixPath

MAX_TOTAL = 256 * 1024 * 1024
MAX_FILES = 8192
MAX_DEPTH = 6
IGNORED = shutil.ignore_patterns(".DS_Store", "__MACOSX", ".git")


STUDIO_MANIFEST = "studio-manifest.json"
PACKAGE_RESOURCES = {".json", ".png", ".jpeg", ".jpg", ".gif", ".bmp", ".ttf", ".otf", ".svg", ".webp"}


def _studio_manifest(archive, infos):
    """Portable Studio ZIP, distinct from a plain ZIP."""
    names = {i.filename for i in infos}
    if STUDIO_MANIFEST not in names:
        return None
    if len(infos) > 2048 or sum(i.file_size for i in infos) > 64 * 1024 * 1024:
        raise ValueError("Studio package exceeds size limits")
    if len(names) != len(infos) or not {"Plugin Skins/TUI.json", "Plugin Skins/Q-Links.json"} <= names:
        raise ValueError("Missing or duplicate Studio package files")
    manifest = json.loads(archive.read(STUDIO_MANIFEST).decode("utf-8"))
    if (not isinstance(manifest, dict) or manifest.get("format") != "MPCSkinStudio"
            or type(manifest.get("formatVersion")) is not int or manifest["formatVersion"] != 1
            or manifest.get("installable") is not False or not isinstance(manifest.get("files"), dict)):
        raise ValueError("Invalid Studio package manifest")
    title, identifier = manifest.get("name"), manifest.get("id")
    if (not isinstance(title, str) or not title.strip() or len(title) > 100 or re.search(r"[\x00-\x1f\x7f]", title)
            or not isinstance(identifier, str) or not re.fullmatch(r"[a-z0-9][a-z0-9_-]{0,63}", identifier)):
        raise ValueError("Invalid Studio package name or ID")
    if set(manifest["files"]) != names - {STUDIO_MANIFEST}:
        raise ValueError("Studio package contents differ from the manifest")
    seen = set()
    for path in manifest["files"]:
        member = PurePosixPath(path)
        key = unicodedata.normalize("NFC", path).casefold()
        if (key in seen or member.as_posix() != path or not path.startswith("Plugin Skins/")
                or member.suffix.lower() not in PACKAGE_RESOURCES or len(path.encode()) > 4096
                or any(part.startswith(".") or part.endswith((".", " ")) or len(part.encode()) > 255
                       or re.search(r'[\x00-\x1f\x7f<>:"\\|?*]', part)
                       or re.fullmatch(r"(?i:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\..*)?", part)
                       for part in member.parts)):
            raise ValueError(f"Unsafe or conflicting package resource: {path}")
        seen.add(key)
    return manifest


def _extract_zip(path, target):
    """Safe extraction of a ZIP: no traversal, no links, bounded size."""
    with zipfile.ZipFile(path) as archive:
        infos = archive.infolist()
        if len(infos) > MAX_FILES or sum(i.file_size for i in infos) > MAX_TOTAL:
            raise ValueError("The archive is too large")
        manifest = _studio_manifest(archive, infos)
        for info in infos:
            name = PurePosixPath(info.filename)
            if name.is_absolute() or any(":" in part or part == ".." for part in name.parts) or "\\" in info.filename or (info.external_attr >> 16) & 0o170000 == 0o120000:
                raise ValueError("The archive contains an unsafe path")
            if name.parts and name.parts[0] == "__MACOSX" or name.name == ".DS_Store":
                continue
            destination = target / info.filename
            if info.is_dir():
                destination.mkdir(parents=True, exist_ok=True)
            else:
                destination.parent.mkdir(parents=True, exist_ok=True)
                data = archive.read(info)
                if manifest is not None and info.filename != STUDIO_MANIFEST:
                    if hashlib.sha256(data).hexdigest() != manifest["files"][info.filename]:
                        raise ValueError("Studio package contents differ from the manifest")
                destination.write_bytes(data)
        return manifest


def find_skins(root):
    """Directories under root that hold a TUI.json, shallowest first (`Plugin Skins` and `skin` win ties)."""
    root = Path(root)
    found = []
    for path in root.rglob("TUI.json"):
        if path.is_symlink() or not path.is_file():
            continue
        relative = path.parent.relative_to(root)
        if len(relative.parts) > MAX_DEPTH or any(part.startswith(".") or part == "__MACOSX" for part in relative.parts):
            continue
        found.append(path.parent)
    rank = lambda p: (len(p.relative_to(root).parts), p.name not in ("Plugin Skins", "skin"), str(p).casefold())
    return sorted(found, key=rank)


def _check_tree(root):
    names, total = set(), 0
    for path in Path(root).rglob("*"):
        if path.is_symlink():
            raise ValueError("The skin contains a symbolic link")
        key = unicodedata.normalize("NFC", path.relative_to(root).as_posix()).casefold()
        if key in names:
            raise ValueError("The skin has two paths that differ only in case")
        names.add(key)
        if path.is_file():
            total += path.stat().st_size
        if len(names) > MAX_FILES or total > MAX_TOTAL:
            raise ValueError("The skin is too large")


def _adapter(skin):
    """'native' (a SynthyBoy-layout skin), 'generic' (any other complete MPC skin) or a ValueError naming why not."""
    import skin_bridge
    import skin_generic
    try:
        skin_bridge.inspect(skin)
        return "native"
    except Exception as native_error:
        try:
            skin_generic.editable_report(skin)
            return "generic"
        except Exception as generic_error:
            raise ValueError(f"No editable skin: {generic_error}") from native_error


def _slug(name):
    slug = re.sub(r"[^a-z0-9]+", "-", name.casefold()).strip("-")[:40]
    return slug or "skin"


def layout_summary(skin):
    """Tabs and screens as the editor will list them (read-only)."""
    import skin_bridge
    try:
        rows = skin_bridge.inspect(skin)["screens"]
    except Exception:
        return {"tabs": 0, "screens": 0}
    return {"tabs": len({row["tab"] for row in rows}), "screens": len(rows)}


def import_skin(source, store, name=None):
    """Create a project from a ZIP archive, a skin folder or a whole plugin folder. Returns the project record."""
    source, store = Path(source), Path(store)
    if source.is_symlink() or not source.exists():
        raise ValueError("Choose an existing ZIP or folder")
    store.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        temp = Path(temp)
        manifest = None
        if source.is_file():
            if not zipfile.is_zipfile(source):
                raise ValueError("This file is not a ZIP archive")
            scan = temp / "archive"
            scan.mkdir()
            manifest = _extract_zip(source, scan)
            kind = "archive"
        else:
            scan, kind = source, ("skin" if (source / "TUI.json").is_file() else "plugin")
        skins = find_skins(scan)
        if not skins:
            raise ValueError("No skin found: there is no TUI.json in " + source.name)
        skin = skins[0]
        _check_tree(skin)
        staged = temp / "skin"
        shutil.copytree(skin, staged, ignore=IGNORED, symlinks=False)
        mode = _adapter(staged)
        layout = {"changed": False, "note": "generic skin: kept as imported"}
        if manifest is not None:
            layout = {"changed": False, "note": "Studio package: kept as exported"}
        elif mode == "native":
            import skin_screens
            layout = skin_screens.normalise_layout(staged)
        base = source if source.is_dir() else source.with_suffix("")
        if base.name.casefold() in ("skin", "plugin skins", "skins"):
            base = base.parent
        title = (name or (manifest and manifest["name"]) or base.name).strip() or "Skin"
        identifier = _slug(title)
        project = store / identifier
        n = 2
        while project.exists():
            project = store / f"{identifier}-{n}"
            n += 1
        record = {"version": 1, "id": project.name, "name": title, "format": mode, "kind": kind,
                  "source": str(source), "skinPath": "" if skin == scan else skin.relative_to(scan).as_posix(),
                  "created": int(time.time()), "otherSkins": [str(s.relative_to(scan)) for s in skins[1:]],
                  "layout": layout["note"], **layout_summary(staged)}
        project.mkdir()
        try:
            shutil.move(str(staged), project / "skin")
            (project / "project.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
        except Exception:
            shutil.rmtree(project, ignore_errors=True)
            raise
    return {**record, "path": str(project / "skin")}


def new_project(store, name, base_skin_factory):
    """A new project from the MPC base kit (`base_skin_factory(output)` writes the skin)."""
    store = Path(store)
    store.mkdir(parents=True, exist_ok=True)
    title = (name or "New skin").strip() or "New skin"
    project = store / _slug(title)
    n = 2
    while project.exists():
        project = store / f"{_slug(title)}-{n}"
        n += 1
    project.mkdir()
    try:
        base_skin_factory(project / "skin")
        record = {"version": 1, "id": project.name, "name": title, "format": "native", "kind": "new", "source": "",
                  "skinPath": "", "created": int(time.time()), "otherSkins": [], **layout_summary(project / "skin")}
        (project / "project.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    except Exception:
        shutil.rmtree(project, ignore_errors=True)
        raise
    return {**record, "path": str(project / "skin")}


def list_projects(store):
    store = Path(store)
    rows = []
    if store.is_dir():
        for folder in sorted(store.iterdir(), key=lambda p: p.name):
            try:
                record = json.loads((folder / "project.json").read_text(encoding="utf-8"))
                if (folder / "skin" / "TUI.json").is_file():
                    rows.append({**record, "path": str(folder / "skin")})
            except (OSError, ValueError):
                continue
    return rows


def delete_project(store, identifier):
    target = Path(store) / identifier
    if not re.fullmatch(r"[a-z0-9-]+", identifier) or not (target / "project.json").is_file():
        raise ValueError("Unknown project")
    shutil.rmtree(target)
    return {"deleted": identifier}


def export_folder(project_skin, output, source_plugin=None, skin_path=""):
    """Write the project skin as a folder. With the original plugin folder still present, a copy of the whole plugin with
    the edited skin in place; otherwise the skin folder alone."""
    skin, output = Path(project_skin), Path(output)
    if output.exists() or output.is_symlink():
        raise ValueError("Choose a new folder name; the target exists")
    destination = output.resolve()
    if skin.resolve() in destination.parents or destination in skin.resolve().parents:
        raise ValueError("Output must be outside the project")
    plugin = Path(source_plugin) if source_plugin else None
    include_plugin = bool(plugin and plugin.is_dir() and not (plugin / "TUI.json").is_file() and skin_path)
    if include_plugin:
        plugin = plugin.resolve()
        if plugin in destination.parents:
            raise ValueError("Output must be outside the original plugin")
        # Project metadata may be stale or edited. Only replace a known nested skin.
        relative = PurePosixPath(skin_path)
        if (not relative.parts or relative.is_absolute() or relative.as_posix() != skin_path
                or "\\" in skin_path or ":" in skin_path
                or any(part.startswith(".") or part.endswith((" ", ".")) for part in relative.parts)):
            raise ValueError("Invalid project skin path")
        original = plugin.joinpath(*relative.parts)
        if original.resolve() != original or not (original / "TUI.json").is_file():
            raise ValueError("Original plugin skin is missing or redirected")

        def skip_original(directory, names):
            ignored = IGNORED(directory, names)
            if Path(directory) == original.parent:
                ignored.add(original.name)
            return ignored

    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as temp:
        stage = Path(temp) / "export"
        target = stage
        if include_plugin:
            # Omit the old skin while copying. Never delete a metadata-derived path.
            shutil.copytree(plugin, stage, ignore=skip_original, symlinks=True)
            target = stage.joinpath(*relative.parts)
            if stage.resolve() not in target.resolve().parents:
                raise ValueError("Invalid export target")
        shutil.copytree(skin, target, ignore=IGNORED)
        if output.exists() or output.is_symlink():
            raise ValueError("Choose a new folder name; the target exists")
        stage.rename(output)
    return {"output": str(output), "kind": "plugin" if include_plugin else "skin"}


def export_zip(project_skin, output):
    """Zip of the project skin with the native files in Plugin Skins/."""
    skin, output = Path(project_skin), Path(output)
    if output.exists():
        raise ValueError("Choose a new file name; the target exists")
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(skin.rglob("*")):
            if path.is_file() and path.name != ".DS_Store":
                archive.write(path, "Plugin Skins/" + path.relative_to(skin).as_posix())
    return {"output": str(output)}


def save_project(skin_source, project_skin):
    """Replace the project's skin with the edited snapshot (copy first, then swap, so a failure keeps the old skin)."""
    source, target = Path(skin_source), Path(project_skin)
    if not (target.parent / "project.json").is_file() or not (source / "TUI.json").is_file():
        raise ValueError("Not a project skin")
    if source.resolve() == target.resolve():
        return {"saved": False}
    staging = target.parent / ".skin-saving"
    shutil.rmtree(staging, ignore_errors=True)
    shutil.copytree(source, staging, ignore=IGNORED)
    backup = target.parent / ".skin-previous"
    shutil.rmtree(backup, ignore_errors=True)
    target.rename(backup)
    staging.rename(target)
    shutil.rmtree(backup, ignore_errors=True)
    return {"saved": True}


THEME_FILE = "theme.json"


def _theme_path(project_skin):
    folder = Path(project_skin).parent
    if not (folder / "project.json").is_file():
        raise ValueError("Not a project skin")
    return folder / THEME_FILE


def theme_get(project_skin):
    """The project's own theme: free-form named colours and sizes; empty for a new project."""
    path = _theme_path(project_skin)
    if not path.is_file():
        return {"version": 1, "colors": {}, "sizes": {}}
    return json.loads(path.read_text(encoding="utf-8"))


def theme_set(project_skin, theme):
    colors, sizes = theme.get("colors"), theme.get("sizes")
    if not isinstance(colors, dict) or not isinstance(sizes, dict) or len(colors) > 500 or len(sizes) > 500:
        raise ValueError("Invalid theme")
    name = re.compile(r"[A-Za-z0-9._-]{1,48}")
    for key, value in colors.items():
        if not name.fullmatch(key) or not isinstance(value, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", value):
            raise ValueError(f"Invalid colour {key}: use #RRGGBB")
    for key, value in sizes.items():
        numbers = value if isinstance(value, list) else [value]
        if not name.fullmatch(key) or not 1 <= len(numbers) <= 4 or any(type(n) not in (int, float) or n < 0 or n > 100000 for n in numbers):
            raise ValueError(f"Invalid size {key}: 1 to 4 non-negative numbers")
    clean = {"version": 1, "colors": {k: v.lower() for k, v in colors.items()}, "sizes": sizes}
    _theme_path(project_skin).write_text(json.dumps(clean, indent=2) + "\n", encoding="utf-8")
    return clean
