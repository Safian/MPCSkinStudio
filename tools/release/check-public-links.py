#!/usr/bin/env python3
# Copyright (C) 2026 Safian Szabolcs
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Usage: check-public-links.py [--root DIR] [--self OWNER/REPO] [--private OWNER/REPO]... [--exclude REGEX]... [--extra FILE]... [--offline]

Checks every link a logged-out visitor can follow from the tracked text files of DIR (and from each --extra FILE, e.g. release notes):
  * relative Markdown links, images and heading anchors (check-doc-links.py) and relative href / src of HTML and SVG;
  * a URL that names a --private repository fails;
  * a blob / tree / raw URL into --self at main or HEAD is resolved in DIR (so files of the release being prepared count);
  * every other URL is fetched without credentials: 404, 410, an unknown host or a missing heading anchor fails,
    a timeout or any other refusal (403, 429, ...) is printed as unverified. --offline skips the fetching.
URLs with placeholders, API, local or example hosts are skipped. Exit 1 on a failure.
"""
from __future__ import annotations

import argparse
import importlib.util
import re
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from urllib.parse import quote, unquote, urldefrag

_spec = importlib.util.spec_from_file_location("check_doc_links", Path(__file__).with_name("check-doc-links.py"))
doc_links = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(doc_links)

URL = re.compile(r"https?://[^\s\"'<>`|\\\]\[]+")
ATTRIBUTE = re.compile(r"\b(?:href|src)=\"([^\"]+)\"")
PLACEHOLDER = re.compile(r"[{}$*]|\.\.\.|\u2026")
SKIP_HOSTS = re.compile(r"^https?://(?:(?:api|generativelanguage)\.|localhost|127\.|0\.0\.0\.0|10\.|192\.168\.|[^/]*example\.(?:com|org|net)|[^/]*\.(?:local|invalid|test)(?:[:/]|$)|[^/.:]+(?:[:/]|$))")
# XML namespaces and DTD identifiers are names, not links.
NAMESPACE = re.compile(r"^https?://(?:www\.w3\.org/(?:2000|1999|XML)|schemas\.|ns\.adobe\.com|purl\.org|www\.apple\.com/DTDs)")


def urls_of(line: str):
    for url in URL.findall(line):
        url = url.rstrip(".,;:!?")
        while url.endswith(")") and url.count(")") > url.count("("):
            url = url[:-1].rstrip(".,;:")
        yield url


def collect(root: Path, files: list[Path]):
    """{url: [file:line, ...]} and the broken relative href / src targets."""
    urls, broken = {}, []
    for path in files:
        if path.is_symlink() or not path.is_file():
            continue
        data = path.read_bytes()
        if b"\0" in data:
            continue  # binary
        name = str(path.relative_to(root)) if path.is_relative_to(root) else str(path)
        for number, line in enumerate(data.decode("utf-8", errors="replace").splitlines(), 1):
            for url in urls_of(line):
                urls.setdefault(url, []).append(f"{name}:{number}")
            if path.suffix in (".md", ".html", ".svg"):
                prose = doc_links.INLINE_CODE.sub("", line) if path.suffix == ".md" else line
                for target in ATTRIBUTE.findall(prose):
                    local = unquote(re.split(r"[#?]", target)[0])
                    if local and not re.match(r"[a-z]+:", target) and not PLACEHOLDER.search(local) and not (path.parent / local).exists():
                        broken.append(f"{name}:{number}: {target} (missing file)")
    return urls, broken


def check_self(root: Path, path: str, fragment: str):
    target = root / unquote(path)
    if not target.exists():
        return "missing in this tree"
    if target.is_dir() and fragment:
        target = target / "README.md"
    if fragment and target.suffix == ".md" and not re.fullmatch(r"L\d+(-L\d+)?", fragment) and unquote(fragment).lower() not in doc_links.anchors(target):
        return "no such heading"
    return None


def fetch(url: str, timeout: float):
    """(status, body) of an anonymous GET; status 0 when the host name does not resolve, -1 when it does not answer in time."""
    request = urllib.request.Request(quote(url, safe=":/?&=%#+,;@!~()'-._"), headers={"User-Agent": "link-check", "Accept": "text/html,*/*"})
    status, body = 0, ""
    for attempt in range(3):
        try:
            with urllib.request.urlopen(request, timeout=timeout) as response:
                kind = response.headers.get("Content-Type", "")
                return response.status, response.read(4_000_000).decode("utf-8", errors="replace") if "html" in kind else ""
        except urllib.error.HTTPError as error:
            status = error.code
            if status != 429 and status < 500:
                break
        except (OSError, ValueError) as error:
            status = 0 if isinstance(getattr(error, "reason", None), socket.gaierror) else -1
        time.sleep(3 * (attempt + 1))
    return status, body


def check_online(url: str, timeout: float):
    """('fail' | 'unverified' | None, reason)."""
    page, fragment = urldefrag(url)
    status, body = fetch(page, timeout)
    if status in (0, 404, 410):
        return "fail", "unknown host" if status == 0 else f"HTTP {status}"
    if status < 0 or status >= 400:
        return "unverified", "no answer" if status < 0 else f"HTTP {status}"
    if fragment and body and not re.fullmatch(r"L\d+(-L\d+)?", fragment) and not fragment.startswith((":~:", "/", "!")):
        name = re.escape(unquote(fragment).removeprefix("user-content-"))
        if not re.search(rf"(?:id|name)=\\?\"(?:user-content-)?{name}\\?\"|href=\\?\"#{name}\\?\"|\"anchor\":\"{name}\"", body, re.IGNORECASE):
            return "fail", "no such anchor"
    return None, ""


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--root", default=str(Path(__file__).resolve().parent.parent))
    ap.add_argument("--self", dest="own", help="OWNER/REPO that DIR is published as")
    ap.add_argument("--pending-tag", help="release tag of --self being prepared; its download and tag links do not exist yet")
    ap.add_argument("--private", action="append", default=[], help="OWNER/REPO that must not be linked")
    ap.add_argument("--exclude", action="append", default=[], help="tracked paths to leave out")
    ap.add_argument("--extra", action="append", default=[], type=Path, help="further file to check")
    ap.add_argument("--offline", action="store_true")
    ap.add_argument("--timeout", type=float, default=30)
    args = ap.parse_args(argv)
    root = Path(args.root).resolve()
    tracked = subprocess.run(["git", "-C", str(root), "ls-files", "-z"], capture_output=True, check=True).stdout.decode("utf-8").split("\0")
    files = [root / rel for rel in tracked if rel and not any(re.search(p, rel) for p in args.exclude)]
    urls, broken = collect(root, files + [p.resolve() for p in args.extra])
    failures = broken + [f"{entry} (relative link)" for entry in doc_links.markdown_issues(root)[0]
                         if not any(re.search(p, entry.split(":")[0]) for p in args.exclude)]
    unverified, remote = [], []
    own = re.compile(rf"^https?://(?:github\.com/{re.escape(args.own)}/(?:blob|tree|raw)|raw\.githubusercontent\.com/{re.escape(args.own)})/(?:main|HEAD)/([^#?]*)(?:\?[^#]*)?(?:#(.*))?$") if args.own else None
    for url, places in urls.items():
        where = f"{places[0]}" + (f" (+{len(places) - 1} more)" if len(places) > 1 else "")
        private = next((r for r in args.private if re.search(rf"github(?:usercontent)?\.com[/:]{re.escape(r)}(?![\w-])", url)), None)
        if private:
            failures.extend(f"{place}: {url} (private repository)" for place in places)
        elif args.pending_tag and re.match(rf"https://github\.com/{re.escape(args.own or str())}/releases/(?:download/{re.escape(args.pending_tag)}/|tag/{re.escape(args.pending_tag)}$)", url):
            continue
        elif own and (match := own.match(url)):
            if reason := check_self(root, match.group(1), match.group(2) or ""):
                failures.append(f"{where}: {url} ({reason})")
        elif not (PLACEHOLDER.search(url) or SKIP_HOSTS.match(url) or NAMESPACE.match(url)):
            remote.append((url, where))
    if not args.offline:
        with ThreadPoolExecutor(max_workers=6) as pool:
            for (url, where), (kind, reason) in zip(remote, pool.map(lambda item: check_online(item[0], args.timeout), remote)):
                if kind:
                    (failures if kind == "fail" else unverified).append(f"{where}: {url} ({reason})")
    for entry in failures:
        print(entry)
    for entry in unverified:
        print(f"unverified: {entry}")
    print(f"check-public-links: {len(failures)} failure(s), {len(unverified)} unverified, {len(remote)} external URL(s){' not fetched' if args.offline else ''}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
