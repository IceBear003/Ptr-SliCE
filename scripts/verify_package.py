#!/usr/bin/env python3
"""Verify the published source snapshot and local documentation links."""

import ast
import hashlib
import importlib.util
import json
import re
import sys
from html.parser import HTMLParser
from pathlib import Path
from urllib.parse import unquote, urlsplit

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
manifest = json.loads((ROOT / "SOURCE_MANIFEST.json").read_text())
FORBIDDEN = {".pdf", ".img", ".ext4", ".pmem", ".cow", ".log", ".o", ".so", ".zip", ".gz"}


class Document(HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids = set()
        self.links = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if "id" in attrs:
            assert attrs["id"] not in self.ids, attrs["id"]
            self.ids.add(attrs["id"])
        if tag == "a" and "href" in attrs:
            self.links.append(attrs["href"])
        if tag in {"script", "img", "link", "iframe"}:
            assert not attrs.get("src") and not attrs.get("href"), attrs


python_count = link_count = 0
for name, expected in manifest["files"].items():
    path = ROOT / name
    assert not path.is_symlink() and path.resolve().is_relative_to(ROOT), name
    assert path.suffix.lower() not in FORBIDDEN, name
    assert hashlib.sha256(path.read_bytes()).hexdigest() == expected, name
    if path.suffix == ".py":
        ast.parse(path.read_text(), filename=name)
        python_count += 1
    links = []
    if path.suffix == ".md":
        links = re.findall(r"\[[^\]]*\]\(([^)]+)\)", path.read_text())
    elif path.suffix == ".html":
        document = Document()
        document.feed(path.read_text())
        links = document.links
    for link in links:
        url = urlsplit(link)
        if url.scheme or url.netloc:
            continue
        target = path.parent / unquote(url.path) if url.path else path
        assert target.is_file(), (name, link)
        if url.fragment and target.suffix == ".html":
            target_doc = Document()
            target_doc.feed(target.read_text())
            assert unquote(url.fragment) in target_doc.ids, (name, link)
        link_count += 1

spec = importlib.util.spec_from_file_location("fp", ROOT / "scripts/fingerprints.py")
fp = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fp)
assert fp.native_fingerprint() == manifest["native_source_fingerprint"]
print(json.dumps({
    "status": "passed",
    "native_source_fingerprint": fp.native_fingerprint(),
    "manifest_files": len(manifest["files"]),
    "Python_files_parsed": python_count,
    "local_links_checked": link_count,
}))
