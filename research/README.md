# MLC STT-MRAM：文献、故事与架构

阅读入口：[详细报告](报告.html) · [19 页展示版](汇报.html)。直接用浏览器打开，无需服务器或联网；外部文献链接需要网络。

展示版：方向键 / 空格翻页，Home / End 跳转，O 总览，N 讲者备注，F 全屏；支持打印。默认不展示备注，适合投屏。

## 内容与边界

依据 `meetings/` 中 2026-09-14 会议、未完成论文和本地 gem5 项目，扩展检索了管理、恢复、预测、器件和航天应用相关资料。31 项参考包含论文、工具及硬件规格，并非 31 篇都已阅读全文。阅读等级和一手来源详见报告。

本次是研究设计与实现计划。配套 Python 只做位预算和简化顺序功能测试；没有完成新架构 gem5 集成、RTL 综合或新 SPEC 实验。不将旧论文的百分比或模型测试当作性能结果。

## 可编辑文件

* `调研与架构报告.md`：完整报告。
* `汇报稿.md`：展示内容；`:::notes` 块保存讲者备注。
* `build_html.py`：将 Markdown 生成独立 HTML，内嵌 CSS、JS、SVG。
* `metadata_budget.py`：增量位预算，非硅面积估算。
* `check_invariants.py`：单 tile 顺序参考模型，非一致性模拟器。
* `qa/`：论文图核对、浏览器检查、运行记录。
* `papers/`：从公开作者/机构来源取得的 5 份 PDF 和提取文本，仅供本地研究阅读。

## 构建和验证

在项目根目录运行；`metadata_budget.py` 和 `check_invariants.py` 仅依赖 Python 标准库。

```bash
.repro-venv/bin/python research/check_invariants.py
.repro-venv/bin/python research/metadata_budget.py --mib 1 --extra-tags 4
.repro-venv/bin/python research/metadata_budget.py --mib 1 --extra-tags 2 --derived-masks
.repro-venv/bin/python research/build_html.py
.repro-venv/bin/python research/verify_artifacts.py
```

HTML 构建依赖 `Markdown==3.11`；浏览器检查依赖 `playwright==1.63.0` 和其 Chromium headless shell。当前 `.repro-venv` 已安装；这不是 gem5 的旧版本构建环境。

在新环境安装这些文档工具：

```bash
python3 -m venv .doc-venv
.doc-venv/bin/pip install Markdown==3.11 playwright==1.63.0
.doc-venv/bin/playwright install chromium --only-shell
.doc-venv/bin/python research/build_html.py
.doc-venv/bin/python research/verify_artifacts.py
```

本轮未改动 legacy gem5 算法。原项目复现记录另见 [reproduce/README.md](../reproduce/README.md)。
