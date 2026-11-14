# RTL 状态

`reference/` 保留历史物理数据通路与缓存组件，含编码、ECC、TBE 和 victim drain。它不是当前全部 Ruby 协议／最新功能的完整硬件实现。

`experimental/pact_implicit32_data_pkg.sv` 是可选32位值格式的组合逻辑版本，已做行为等价检查；未完成时序闭合。当前 gem5 的2周期编码／1周期解码仍是模型假设。不要直接把历史RTL的组件PPA记到本次完整缓存配置上。
