#!/usr/bin/env python3
"""Verify local documents and executable specifications; no gem5 claims."""
from pathlib import Path
from urllib.parse import unquote, urlsplit
from html.parser import HTMLParser
import json
import subprocess
import sys
from datetime import datetime, timezone
from playwright.sync_api import sync_playwright
from metadata_budget import budget

ROOT = Path(__file__).resolve().parent
QA = ROOT / "qa"


class Links(HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids = set()
        self.links = []
        self.duplicate_ids = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if "id" in attrs:
            if attrs["id"] in self.ids:
                self.duplicate_ids.append(attrs["id"])
            self.ids.add(attrs["id"])
        if tag == "a" and "href" in attrs:
            self.links.append(attrs["href"])


def check_links():
    cache = {}

    def parse(path):
        if path not in cache:
            data = Links()
            data.feed(path.read_text(encoding="utf-8"))
            cache[path] = data
        return cache[path]

    checked = 0
    for name in ("报告.html", "汇报.html"):
        path = ROOT / name
        data = parse(path)
        assert not data.duplicate_ids, (name, data.duplicate_ids)
        for link in data.links:
            ref = urlsplit(link)
            if ref.scheme or ref.netloc:
                continue
            target = (path.parent / unquote(ref.path)).resolve() if ref.path else path
            assert target.is_file(), (name, link, "missing local target")
            if ref.fragment and target.suffix == ".html":
                assert unquote(ref.fragment) in parse(target).ids, (name, link, "missing fragment")
            checked += 1
    return checked


def browser_check():
    errors = []
    browser_data = {"desktop_slide_overflow": [], "report_mobile_horizontal_overflow": None}
    with sync_playwright() as p:
        browser = p.chromium.launch(headless=True)
        page = browser.new_page(viewport={"width": 1440, "height": 900}, device_scale_factor=1)
        page.on("pageerror", lambda err: errors.append(str(err)))
        page.goto((ROOT / "报告.html").as_uri(), wait_until="load")
        page.evaluate("document.fonts.ready")
        page.screenshot(path=str(QA / "report-top.png"))
        for term, filename in [("7. 建议架构", "report-architecture.png"),
                               ("10. 元数据", "report-budget.png")]:
            heading = page.locator("main > h2").filter(has_text=term)
            heading.scroll_into_view_if_needed()
            page.evaluate("window.scrollBy(0,-20)")
            page.screenshot(path=str(QA / filename))
        assert page.locator("#refs").count() == 1
        assert page.locator("li.ref-entry").count() == 31
        page.set_viewport_size({"width": 390, "height": 844})
        page.evaluate("window.scrollTo(0,0)")
        page.screenshot(path=str(QA / "report-mobile.png"))
        dims = page.evaluate("({width:innerWidth,scroll:document.documentElement.scrollWidth})")
        browser_data["report_mobile_horizontal_overflow"] = dims["scroll"] - dims["width"]
        assert dims["scroll"] <= dims["width"], dims
        page.set_viewport_size({"width": 1280, "height": 800})
        page.goto((ROOT / "汇报.html").as_uri(), wait_until="load")
        page.evaluate("document.fonts.ready")
        count = page.locator(".slide").count()
        assert count == 19, count
        browser_data["slide_count"] = count
        for number in range(1, count + 1):
            page.evaluate("n => go(n - 1)", number)
            state = page.locator(".slide.active").evaluate("e=>({id:e.id,w:e.clientWidth,sw:e.scrollWidth,h:e.clientHeight,sh:e.scrollHeight})")
            assert state["id"] == f"slide-{number}"
            if state["sw"] > state["w"] or state["sh"] > state["h"] + 1:
                browser_data["desktop_slide_overflow"].append(state)
            page.screenshot(path=str(QA / f"slide-{number:02d}.png"))
        browser_data["additional_viewports"] = {}
        for width, height in [(1280, 720), (1440, 900), (1920, 1080)]:
            page.set_viewport_size({"width": width, "height": height})
            overflow = []
            for number in range(1, count + 1):
                page.evaluate("n => go(n - 1)", number)
                state = page.locator(".slide.active").evaluate("e=>({id:e.id,w:e.clientWidth,sw:e.scrollWidth,h:e.clientHeight,sh:e.scrollHeight})")
                if state["sw"] > state["w"] or state["sh"] > state["h"] + 1:
                    overflow.append(state)
            browser_data["additional_viewports"][f"{width}x{height}"] = overflow
        page.set_viewport_size({"width": 1280, "height": 800})
        page.keyboard.press("Home")
        assert page.locator(".slide.active").get_attribute("id") == "slide-1"
        page.keyboard.press("ArrowRight")
        assert page.locator(".slide.active").get_attribute("id") == "slide-2"
        page.keyboard.press("Space")
        assert page.locator(".slide.active").get_attribute("id") == "slide-3"
        page.keyboard.press("n")
        assert page.locator("#notes").is_visible()
        assert "SAC" in page.locator("#note-body").inner_text()
        page.screenshot(path=str(QA / "slide-notes.png"))
        page.keyboard.press("n")
        page.keyboard.press("o")
        assert page.locator("body").evaluate("e=>e.classList.contains('overview')")
        assert page.locator(".slide:visible").count() == count
        page.screenshot(path=str(QA / "slide-overview.png"))
        page.locator("#slide-7").click()
        assert page.locator(".slide.active").get_attribute("id") == "slide-7"
        assert not page.locator("body").evaluate("e=>e.classList.contains('overview')")
        page.keyboard.press("End")
        assert page.locator(".slide.active").get_attribute("id") == "slide-19"
        page.emulate_media(media="print")
        assert page.locator(".slide:visible").count() == count
        page.emulate_media(media="screen")
        page.set_viewport_size({"width": 390, "height": 844})
        page.keyboard.press("Home")
        page.screenshot(path=str(QA / "slides-mobile.png"))
        assert page.evaluate("document.documentElement.scrollWidth<=innerWidth")
        assert not errors, errors
        browser_data["javascript_errors"] = errors
        browser_data["navigation_notes_overview_print_mobile"] = "passed"
        browser.close()
    return browser_data


def main():
    QA.mkdir(exist_ok=True)
    result = subprocess.run([sys.executable, str(ROOT / "check_invariants.py")],
                            text=True, capture_output=True, check=False)
    (QA / "sequential-tests.txt").write_text(result.stdout + result.stderr, encoding="utf-8")
    assert result.returncode == 0, result.stderr
    assert budget()["total_bytes"] == 66816
    assert budget(extra_tags=2, stored_bitmaps=False)["incremental_bits_over_data_percent"] == 4.58984375
    scans = [budget(mib, extra_tags=k) for mib in (1, 16, 32) for k in (2, 4, 8)]
    (QA / "metadata-scan.json").write_text(json.dumps(scans, indent=2, ensure_ascii=False), encoding="utf-8")
    summary = {"timestamp_utc": datetime.now(timezone.utc).isoformat(),
               "sequential_tests": "7 passed; randomized portion 32 seeds x 500 operations",
               "budget_default_bytes": 66816, "local_links_checked": check_links(),
               "browser": browser_check(),
               "scope": "Document QA + toy sequential model + bit arithmetic; not gem5/RTL/application results"}
    (QA / "verification.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(summary, ensure_ascii=False, indent=2))
    assert not summary["browser"]["desktop_slide_overflow"], "Slides need layout adjustment; see verification.json"
    assert not any(summary["browser"]["additional_viewports"].values()), "Additional viewport overflow"


if __name__ == "__main__":
    main()
