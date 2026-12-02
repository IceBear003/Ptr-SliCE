# 两核 R/E 最新伙伴覆盖

这个已编译输入生成器执行33个普通CPU请求，覆盖私有最新脏伙伴、可压缩R、最新RAW回退、干净独占ACK和共享图像。两个配置只切换 `restore_sibling`：

```bash
gem5/build/PACT_RUBY_X86/gem5.opt -d results/restore-e \
  configs/restore_coverage.py --fixture benchmarks/restore/fixture.json --retention e
gem5/build/PACT_RUBY_X86/gem5.opt -d results/restore-r \
  configs/restore_coverage.py --fixture benchmarks/restore/fixture.json --retention r
```

使用尚不存在的输出目录。每组内部核对33个请求、12行最终RAM及实际paid flush；固定settle为2.5 µs，在结果中单独记录。该直接配置入口没有自动执行额外的完整端口/TBE离线审计，原始CSV供进一步分析。

给 `--retention r` 加 `--restore-dirty-only` 可以复测仅恢复 LLC 已标脏伙伴的策略。全系统测量见 [HTML 报告](../../docs/full-system-benchmarks.html)。

固定两核、一个共享native bank、四set/四way/四额外tag，payload为1 KiB。私有L1D128 B/1路、L2256 B/2路，3GHz配置实际333ps、内存30ns。fixture是固定CPU程序的独立预期字节规范，不是placement控制。

这是小几何路径覆盖，不能当应用性能或PPA结论。示意与已有效果见 [介绍报告](../../docs/architecture/index.html)。
