#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: check-doc-links.py [--root DIR]

Lists the relative links and image references of the tracked *.md files (inline `[text](target)` and `![alt](target)`) whose target does not exist.
Checks for raw HTML tags and comments in docs/usermanual Markdown.
Absolute URLs and `mailto:` are skipped; a `#fragment` that points into a Markdown file (the same file for a pure `#anchor`) must be an `<a id>` of it or the anchor of one of its
headings (a `#L12` line anchor is not checked; the GitHub rule: lower case, punctuation dropped, spaces to hyphens, a repeated heading numbered); a `?query` is ignored; links inside code fences and
inline code are skipped. DIR is the repository root (default: the parent of scripts/); only files `git ls-files` tracks are read.
Prints the file and line for each issue and exits 1 if it finds any.
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path
from urllib.parse import unquote

LINK = re.compile(r"!?\[[^\]]*\]\(\s*<?([^)\s>]+)>?(?:\s+\"[^\"]*\")?\s*\)")
INLINE_CODE = re.compile(r"(?<!`)(`+)(?!`).*?(?<!`)\1(?!`)")
CODE_FENCE = re.compile(r"^\s*(`{3,}|~{3,})(.*)$")
RAW_HTML = re.compile(r"(?<!\\)<(?:!--|!DOCTYPE\b|!\[CDATA\[|\?|/?[a-z][a-z0-9:-]*(?=[ \t]+[a-z_:]|[ \t]*/?>))", re.I)
USER_MANUAL = Path("docs/usermanual")
SKIP_PREFIXES = ("http://", "https://", "mailto:", "ftp://", "tel:", "data:")


HEADING = re.compile(r"^ {0,3}#{1,6}\s+(.*?)\s*#*\s*$")
ANCHORS = {}


def anchors(md: Path):
    """The heading anchors of a Markdown file, as GitHub renders them."""
    if md not in ANCHORS:
        found, seen, fence = set(), {}, False
        for line in md.read_text(encoding="utf-8", errors="replace").splitlines():
            if CODE_FENCE.match(line):
                fence = not fence
            elif not fence and (heading := HEADING.match(line)):
                text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", heading.group(1))
                slug = re.sub(r"[^\w\- ]", "", text.replace("`", "").lower()).replace(" ", "-")
                count = seen.get(slug, 0)
                seen[slug] = count + 1
                found.add(slug if count == 0 else f"{slug}-{count}")
        found.update(a.lower() for a in re.findall(r"<a id=\"([^\"]+)\">", md.read_text(encoding="utf-8", errors="replace")))
        ANCHORS[md] = found
    return ANCHORS[md]


def tracked_markdown(root: Path):
    out = subprocess.run(["git", "-C", str(root), "ls-files", "*.md"], capture_output=True, text=True, check=True).stdout
    return [root / line for line in out.splitlines() if line]


def markdown_issues(root: Path):
    broken = []
    raw_html = []
    for md in tracked_markdown(root):
        if not md.is_file():
            continue
        relpath = md.relative_to(root)
        in_manual = relpath.is_relative_to(USER_MANUAL)
        fence = ""
        for number, line in enumerate(md.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            if match := CODE_FENCE.match(line):
                delimiter, info = match.groups()
                if not fence:
                    fence = delimiter
                    continue
                if delimiter[0] == fence[0] and len(delimiter) >= len(fence) and not info.strip():
                    fence = ""
            if fence or match:
                continue
            prose = INLINE_CODE.sub("", line)
            if in_manual and RAW_HTML.search(prose):
                raw_html.append(f"{relpath}:{number}: raw HTML in the user manual")
            for link in LINK.finditer(prose):
                target = link.group(1)
                if target.startswith(SKIP_PREFIXES):
                    continue
                path = unquote(re.split(r"[#?]", target, maxsplit=1)[0])
                fragment = unquote(target.split("#", 1)[1]) if "#" in target else ""
                resolved = md if not path else (root / path.lstrip("/")) if path.startswith("/") else (md.parent / path)
                if not resolved.exists():
                    broken.append(f"{relpath}:{number}: {target}")
                elif fragment and not re.fullmatch(r"L\d+(-L\d+)?", fragment) and resolved.suffix == ".md" and resolved.is_file() and fragment.lower() not in anchors(resolved):
                    broken.append(f"{relpath}:{number}: {target} (no such heading)")
    return broken, raw_html


def main() -> int:
    parser = argparse.ArgumentParser(description="Check relative Markdown links and raw HTML in the user manual.")
    parser.add_argument("--root", default=str(Path(__file__).resolve().parent.parent), help="repository root (default: the parent of scripts/)")
    args = parser.parse_args()
    broken, raw_html = markdown_issues(Path(args.root).resolve())
    for entry in broken + raw_html:
        print(entry)
    print(f"check-doc-links: {len(broken)} broken link(s), {len(raw_html)} raw HTML line(s) in the user manual")
    return 1 if broken or raw_html else 0


if __name__ == "__main__":
    sys.exit(main())
