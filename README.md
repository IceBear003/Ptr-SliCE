# Ptr-SliCE

压缩 MLC 共享 LLC 的 gem5 研究实现。当前仓库保存整理后的最终源码、必要测试输入和介绍报告；实验输出由运行时生成。

先打开 [整体架构与已有效果（HTML）](docs/architecture/index.html)。报告包含缓存背景、H/S 组织、E/R/RAW 回退交互示意、当前效果及源码位置。GitHub 文件页显示 HTML 源码，下载后可直接在浏览器离线打开。

当前 native 源码指纹为 `7ef9daa72f2c27bf606be2be699ecdf61f6c7f0f9fcf091e2d8563a27c93bcf3`。held-victim 队列头进展修复和 Linux 开关入口已合入，**无需另行应用补丁**。开关仍由具体配置选择；完整应用进展、RTL/PPA 和外部 SOTA 胜出尚未得到统一验证。

## 构建与运行

环境依赖与公开 PARSEC 准备见 [运行指南](docs/运行指南.md)。先做不依赖 gem5 的检查：

```bash
python3 scripts/verify_package.py
python3 scripts/test_core.py --cxx g++-13
```

[全系统小样例、GAPBS、CoreMark 和 SPEC CPU2017 接入（HTML）](docs/full-system-benchmarks.html) 给出统一冷检查点、输出校验、读写耗时及 SRV2 运行方法。

构建固定 gem5 上游，并跑基础小矩阵：

```bash
python3 scripts/build.py --target PACT_RUBY_X86 -j 2 \
  --cxx /usr/bin/g++-13 --cc /usr/bin/gcc-13
python3 scripts/run_small.py
```

默认的容量/重复访问 benchmark 只跑非零、10% RAW 的 S-only/H/S-E 两组，不使用 Linux 镜像：

```bash
python3 benchmarks/reuse/run.py --project .
```

该入口自动核对 CPU 字节、最终 RAM、真实内存/LLC 活动和四 bank 的端口/流水线/TBE，并分别报告初始化、读取、最终 flush 与全程成本。更多输入见 [benchmark 用法](benchmarks/reuse/README.md)；专门的最新伙伴恢复/RAW 回退用例见 [R/E 小例](benchmarks/restore/README.md)。

## 代码结构

| 目录 | 内容 |
|---|---|
| `core/` | 编码、owner/tile 管理、动作计划、替换、保护 TBE 和恢复选择 |
| `overlay/` | gem5 SimObject、计时端点、gate、数据接口和普通请求测试器 |
| `protocol-extra/` | SLICC 一致性协议和实际 DATA/ACK 责任 |
| `configs/` | 全系统、基础小例和最终 benchmark 配置 |
| `scripts/` | 固定上游构建、源码身份检查、核心/应用运行入口 |
| `benchmarks/` | 测试程序定义、固定 authored 输入和离线资源检查器 |
| `tests/` | 独立字节、ECC、事务、检查点等 C++ 检查 |
| `rtl/reference/` | 历史参考 RTL；尚非最新完整 native 控制器的 RTL 实现 |
| `rtl/experimental/` | format5 的组件级 RTL 扩展 |
| `docs/architecture/` | 自包含介绍报告，数值范围与集成边界写在报告中 |

固定上游为 gem5 `v25.1.0.1`、commit `c8222cc67a399bfc01e8658dd14b30d5bfd634f9`。构建脚本下载上游并安装本仓库扩展；不需要复制原工作区。

`benchmarks/` 下 CSV/JSON 是运行所需的固定输入或输入清单，不是探索输出。仓库不分发探索目录、历史运行结果/日志、完整 gem5、编译缓存、镜像、检查点、二进制、打包压缩文件或论文。报告中的原始实验依据保留在本地，未随此次源码发布；报告内容可独立阅读。

`SOURCE_MANIFEST.json` 是本次源码快照清单。修改后应重新构建生成匹配的 build manifest；发布完整性检查会报告相对该快照的变化。

第三方代码保留原版权声明，gem5 许可证见 `THIRD_PARTY_GEM5_LICENSE`。本次没有为新增研究代码另行指定开源许可证。
