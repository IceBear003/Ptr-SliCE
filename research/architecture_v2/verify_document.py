#!/usr/bin/env python3
"""Read-only source-document QA plus generated screenshots and JSON diagnostics."""

from __future__ import annotations

from datetime import datetime, timezone
from html.parser import HTMLParser
import json
from pathlib import Path
from urllib.parse import unquote, urlsplit

from playwright.sync_api import sync_playwright

from budget_and_timing import run_tests, storage_budget, timing_scenarios


ROOT = Path(__file__).resolve().parent
DOCUMENT = ROOT / "混合双域架构设计.html"
QA = ROOT / "qa"


class DocumentParser(HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.ids = set()
        self.duplicate_ids = []
        self.links = []
        self.tables = []
        self.table = None
        self.row = None
        self.cell = None
        self.h2_count = 0

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if "id" in attrs:
            if attrs["id"] in self.ids:
                self.duplicate_ids.append(attrs["id"])
            self.ids.add(attrs["id"])
        if tag == "a" and "href" in attrs:
            self.links.append(attrs["href"])
        if tag == "h2":
            self.h2_count += 1
        if tag == "table":
            assert self.table is None, "nested table unsupported by verifier"
            self.table = []
        elif tag == "tr" and self.table is not None:
            self.row = []
        elif tag in ("td", "th") and self.row is not None:
            self.cell = []

    def handle_data(self, data):
        if self.cell is not None:
            self.cell.append(data)

    def handle_endtag(self, tag):
        if tag in ("td", "th") and self.cell is not None:
            self.row.append(" ".join("".join(self.cell).split()))
            self.cell = None
        elif tag == "tr" and self.row is not None:
            self.table.append(self.row)
            self.row = None
        elif tag == "table" and self.table is not None:
            self.tables.append(self.table)
            self.table = None


def parse(path: Path) -> DocumentParser:
    parsed = DocumentParser()
    parsed.feed(path.read_text(encoding="utf-8"))
    parsed.close()
    assert not parsed.duplicate_ids, (str(path), parsed.duplicate_ids)
    assert parsed.table is None and parsed.row is None and parsed.cell is None
    return parsed


def check_links(parsed: DocumentParser) -> dict:
    cache = {DOCUMENT: parsed}
    checked = 0
    external = 0
    for link in parsed.links:
        ref = urlsplit(link)
        if ref.scheme or ref.netloc:
            external += 1
            continue
        target = (DOCUMENT.parent / unquote(ref.path)).resolve() if ref.path else DOCUMENT
        assert target.is_file(), (link, "missing local target")
        if ref.fragment and target.suffix.lower() in (".html", ".htm"):
            target_data = cache.setdefault(target, parse(target))
            assert unquote(ref.fragment) in target_data.ids, (link, "missing anchor")
        checked += 1
    return {"local_links_and_anchors_checked": checked,
            "external_links_not_fetched": external,
            "duplicate_ids": parsed.duplicate_ids}


def check_budget_table(parsed: DocumentParser) -> dict:
    candidates = [table for table in parsed.tables
                  if table and table[0] == ["模块", "组织", "总 bytes", "KiB", "介质 / 端口"]]
    assert len(candidates) == 1, "expected exactly one full storage-budget table"
    labels = {
        "数据 payload": "data_payload", "数据 ECC": "data_ecc",
        "主标签/目录/模式": "primary_records", "sidecar": "sidecar_records",
        "set control / busy bitmap": "set_control", "H/S 物理热度": "physical_heat",
        "region predictor": "predictor", "训练采样项": "sample_records",
        "TBE / incoming / base / scratch": "transactions", "exit buffers": "exit_buffers",
        "保护缓冲": "protection_buffers", "run hints": "hint_queues",
        "completion FIFO": "completion_queues", "bank 小型控制结构": "bank_control",
        "可选 Base Cache": "base_cache", "数据通路流水寄存器": "pipeline_registers",
        "预测器端口流水与信用": "predictor_port_pipeline",
        "H/S 物理有效位": "physical_validity",
    }
    expected = {row["name"]: row for row in storage_budget()["rows"]}
    checked = []
    for row in candidates[0][1:]:
        assert len(row) == 5, row
        name = labels[row[0]]
        assert int(row[2].replace(",", "")) == expected[name]["total_bytes"], row
        assert float(row[3].replace(",", "")) == expected[name]["KiB"], row
        checked.append(name)
    assert len(checked) == len(set(checked)) == len(expected)
    document_text = DOCUMENT.read_text(encoding="utf-8")
    totals = storage_budget()["totals"]
    assert f'{totals["sram_bytes"]:,}' in document_text
    assert f'{totals["ff_bit_equivalent_bytes"]:,}' in document_text
    return {"module_rows_matched_to_arithmetic": len(checked),
            "nonpayload_bytes": totals["nonpayload_including_array_ecc_and_ff_bytes"],
            "sram_bytes": totals["sram_bytes"],
            "all_ff_bit_equivalent_bytes": totals["ff_bit_equivalent_bytes"]}


def check_capacity_table(parsed: DocumentParser) -> dict:
    headings = ["原始 payload", "sets / bank", "总非 payload / KiB",
                "相对 payload bits", "匹配增量 / KiB", "增量比例"]
    candidates = [table for table in parsed.tables if table and table[0] == headings]
    assert len(candidates) == 1, "expected exactly one capacity-scaling table"
    checked = []
    for row in candidates[0][1:]:
        assert len(row) == 6, row
        mib = int(row[0].removesuffix(" MiB"))
        budget = storage_budget(mib, 4)
        totals = budget["totals"]
        increment = budget["matched_rounded_baseline_increment"]
        assert int(row[1].replace(",", "")) == budget["configuration"]["sets_per_bank"], row
        assert float(row[2].replace(",", "")) == totals["nonpayload_including_array_ecc_and_ff_KiB"], row
        assert row[3] == f'{totals["nonpayload_percent_of_payload_bits"]:.4f}%', row
        assert float(row[4].replace(",", "")) == increment["total_KiB"], row
        assert row[5] == f'{increment["percent_of_payload_bits"]:.4f}%', row
        checked.append(mib)
    assert checked == [1, 4, 16, 32], checked
    return {"payload_MiB_checked": checked, "extra_tags_per_set": 4,
            "scope": "storage arithmetic, not large-capacity timing or area"}


def browser_check() -> dict:
    errors = []
    screenshots = []
    viewports = {}
    with sync_playwright() as p:
        browser = p.chromium.launch(headless=True)
        page = browser.new_page(device_scale_factor=1)
        page.on("pageerror", lambda error: errors.append(str(error)))
        for label, width, height in (("desktop", 1440, 900), ("mobile", 390, 844)):
            page.set_viewport_size({"width": width, "height": height})
            page.goto(DOCUMENT.as_uri(), wait_until="load")
            page.evaluate("document.fonts.ready")
            page.evaluate("window.scrollTo(0,0)")
            shot = QA / f"design-{label}.png"
            page.screenshot(path=str(shot), full_page=False)
            screenshots.append(str(shot.relative_to(ROOT)))
            dimensions = page.evaluate("""() => ({
              viewport: innerWidth, document: document.documentElement.scrollWidth,
              body: document.body.scrollWidth,
              overflow: [...document.querySelectorAll('main *, header *, aside *')]
                .filter(e => !e.closest('.table-wrap, pre'))
                .map(e => ({tag:e.tagName,id:e.id,class:e.className,
                    left:e.getBoundingClientRect().left,right:e.getBoundingClientRect().right}))
                .filter(e => e.left < -1 || e.right > innerWidth + 1)
            })""")
            assert dimensions["document"] <= width, (label, dimensions)
            assert dimensions["body"] <= width, (label, dimensions)
            assert not dimensions["overflow"], (label, dimensions)
            assert page.locator("h2").count() == 22
            viewports[label] = dimensions
            if label == "desktop":
                for section in ("meeting-evidence", "flow", "budget", "capacity-scaling"):
                    page.locator(f"#{section}").evaluate("e => e.scrollIntoView({block:'start'})")
                    page.evaluate("window.scrollBy(0,-18)")
                    section_shot = QA / f"design-{section}.png"
                    page.screenshot(path=str(section_shot), full_page=False)
                    screenshots.append(str(section_shot.relative_to(ROOT)))
        assert not errors, errors
        browser.close()
    return {"viewports": viewports, "javascript_errors": errors,
            "screenshots": screenshots,
            "overflow_rule": "No page-level horizontal overflow; locally scrollable .table-wrap and pre content is allowed"}


def main():
    QA.mkdir(exist_ok=True)
    doc = parse(DOCUMENT)
    assert doc.h2_count == 22, doc.h2_count
    result = {
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "document": DOCUMENT.name,
        "scope": "HTML links, budget values, browser layout and arithmetic intervals only; no dependency, queue, gem5, codec, ECC implementation or coherence verification",
        "arithmetic_tests_passed": run_tests(),
        "timing_scenarios": len(timing_scenarios()["scenarios"]),
        "links": check_links(doc),
        "storage_table": check_budget_table(doc),
        "capacity_scaling_table": check_capacity_table(doc),
        "browser": browser_check(),
    }
    (QA / "verification.json").write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
