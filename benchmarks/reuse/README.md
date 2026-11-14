# 容量与重复访问小 benchmark

在仓库根目录完成 `PACT_RUBY_X86` 构建后运行：

```bash
python3 benchmarks/reuse/run.py --project .
```

默认顺序跑 S-only 与 H/S-E，使用非零、10% RAW 的固定输入，不执行 Linux。进展修复已合入，无需打补丁。依赖 Python 3.11+ 和匹配的现有 gem5 构建。

## 输入选择

非零混合输入先做一遍普通 CPU timing 写入，再读两遍预热、四遍测量：

```bash
python3 benchmarks/reuse/run.py --project . --suite mixed --raw-lines 8
```

每源40行；`--raw-lines` 可选0、4、8、40，对应0%、10%、20%、100%的不可压缩行，默认4。其余数据为format5可表示的八个不同uint32零扩展值。RAW位置固定，并在两个set中均分。

全零输入没有初始化写，只做两遍预热和四遍测量：

```bash
python3 benchmarks/reuse/run.py --project . --suite reuse --lines 36
```

`--lines` 可选32、36、40、48、64，对应工作集/payload为1.0、1.125、1.25、1.5、2.0，默认40。

所有输入固定四源、四bank、每bank两set/16物理way/16额外tag，共8 KiB payload与16 KiB预留tag。私有L1D/L2各256 B/2路，内存30 ns，实际时钟周期333 ps。这里只改变输入和放置模式，保持有限TBE/队列/ECC/codec资源。

## 输出与检查

每次创建新的 `results/reuse-bench-时间戳/`；可用 `--out` 指定一个尚不存在且位于本benchmark源码目录之外的目录。单实例默认超时90秒，可用 `--timeout` 调整。源码、二进制和编译配置必须与build manifest匹配；运行期间不要修改它们。

`summary.json` 为两组完整摘要，`summary.csv` 列出初始化/预热、四遍读、最终付费flush与全程成本。`HS_*_time_change_percent` 为H/S相对S-only的时间变化，负值表示缩短。原始字节/RAM、真实内存/LLC/阵列计数、全局owner边界和四bank资源检查在各组 `audit.json`。

保留 `launch.json`、`run.log`、配置、阶段stats、`result.json`、`verified-ram.json`、`audit.json`、资源视图和CSV。资源视图用相对链接引用同一结果目录，可将整个目录一起移动。VM失败和VM成功但离线检查失败会分别记录，后者另有 `audit-failure.txt`；不要覆盖失败目录。

可用 `--binary`、`--build-manifest`、`--build-config` 指定独立存放的匹配构建。本发布版不携带历史结果文件，不强制新策略达到旧固定数值；修改代码并重建后可直接比较新活动与成本。输入清单 `ORIGINS.json` 只用于绑定固定fixture和检查器身份。

这些是固定合成输入，不能外推普遍应用性能、优化后同硅面积、完整能量或外部SOTA结论。完整条件与已有数值见 [介绍报告](../../docs/architecture/index.html)。
