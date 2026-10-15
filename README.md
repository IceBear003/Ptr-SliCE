# Ptr-SliCE

MLC STT-MRAM 混合分配架构的研究代码与文档。当前实现位于 `pact-mlc/`，使用独立的 PACT-MLC 原型，不依赖师兄旧版 gem5 的修改。

## 阅读入口

- [详细架构设计 HTML](research/architecture_v2/混合双域架构设计.html)：Pair、H-only、S-only 与独立 H/S 占用，写预测器、可选固定基底差分、周期预算及模块存储预算。
- [独立实现与验证 HTML](pact-mlc/实现与验证.html)：环境、代码路径、时序约束、测试结果及复跑方法。
- [356 阶段固定验收记录](pact-mlc/results/shared-cpu-unified-356.json)。
- [对应 gem5 构建身份](pact-mlc/results/shared-feedback-build-manifest.json)。

下载后可用浏览器打开 HTML。GitHub 文件页通常展示 HTML 源码，而不是直接渲染页面。

## 代码组织

| 目录 | 内容 |
| --- | --- |
| `pact-mlc/core/` | 编码、物理域、分配状态、预测器与事务合同 |
| `pact-mlc/overlay/` | 官方 gem5 上的独立扩展与构建预设 |
| `pact-mlc/protocol-extra/` | Ruby 与 SLICC 协议 |
| `pact-mlc/rtl/` | Verilog/SystemVerilog 管理、数据、事务及退出模块 |
| `pact-mlc/configs/` | gem5 配置与定向负载 |
| `pact-mlc/benchmarks/` | 自写单 CPU 与双 CPU 功能程序，不是 SPEC |
| `pact-mlc/tests/` | C++、RTL、独立字节模型与轨迹检查 |
| `pact-mlc/scripts/` | 构建、协议转换、回归与文档检查 |
| `pact-mlc/results/` | 本次选取的固定 JSON 与阶段日志 |
| `research/` | 架构、预算脚本及前期调研文档 |

## 构建与复跑

准备 Python 3、Git、SCons、GCC/G++ 13、Icarus Verilog、Verilator 及 gem5 的系统依赖。RTL 回归使用的 Verilator 版本为 5.047 devel，其他版本的兼容性需要另外验证。具体环境与工具版本见实现 HTML。

```bash
git clone https://github.com/IceBear003/Ptr-SliCE.git
cd Ptr-SliCE/pact-mlc

python3 scripts/build.py --target PACT_RUBY_X86 -j 2 --cxx /usr/bin/g++-13 --cc /usr/bin/gcc-13
python3 scripts/test.py --loads 10000 --unified-ruby
```

构建脚本从官方仓库获取 gem5 v25.1.0.1，并校验提交 `c8222cc67a399bfc01e8658dd14b30d5bfd634f9`。不上传完整 gem5 checkout 或编译产物。

测试会重新生成 `pact-mlc/results/test-summary.json`、guest 输出、统计与详细 CSV。首次编译所需时间不包含在已有回归耗时中，二进制校验值也可能随构建环境变化。

## 当前结果与边界

固定记录完成于 UTC 2026-10-14 20:47:55，356 个阶段通过，阶段耗时合计约 16 分钟。记录对应的源码指纹为：

```text
28abfa451de27751a58dcc750773734eace1c2438a4c09bbc3853d8bea2cef2c
```

双 CPU 默认与两槽缓冲配置分别验证了 36 次实际 H/S 提交，以及 3 次独立 S 安全退出后重新编程同一 H owner 的路径。完整字节期望、原子增量、实际协议应答与有限资源时序均由检查器核对。

这是有限测试范围内的功能原型验收，不是形式化正确性证明、SOTA 性能结论或 SPEC 实验。完整 RTL NoC、器件与能耗标定、综合时序、PPA、真实应用集和同面积对比仍需继续完成；不能把触发次数或少写 H 的次数直接解释为净节能。

## 分发范围

本仓库保留了验收 JSON、355 份关联阶段日志与完整回归汇总；不分发大型逐周期 CSV、二进制、虚拟环境、构建缓存、原始会议记录、论文 PDF、师兄旧版工程或需要授权的 SPEC。

已有 HTML 中的部分原始资料、历史日志和完整轨迹链接对应本地研究目录，未随本次上传分发；这不表示这些文件已公开或包含在仓库中。当前验收以固定记录及其源码身份为准，重新回归可生成当前版本的详细数据。

保留第三方文件中的原版权与许可声明；上传不代表为第三方内容授予新许可。本次没有另行为新写代码选择开源许可证。
