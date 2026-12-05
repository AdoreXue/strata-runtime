# ADR-0010 图形路径 B：Kopper + zink + Turnip

- 状态：已接受（门禁式）
- 日期：2026-12-05

## 背景

部分模组（如 Voxy）需要桌面 GL 4.6 与 compute。GLES 3.2 无论怎么翻译都到不了 4.6 的完整语义。

## 决策

作为**可选插件**提供：Mesa fork（启用 Kopper：EGL 直接跑在 Vulkan 上）+ zink（GL→Vulkan）+ Turnip（Adreno 的 Vulkan ICD）。

- 只在**运行时可验证**的条件下启用：Vulkan loader 可用、ICD 列表含 turnip、GPU vendor 为 Qualcomm（0x5143）、驱动版本不在黑名单、manifest 的 required 能力满足。
- 不满足时**自动回落**到路径 A，并记录一条带原因码的日志，不弹错误、不崩。
- 两条路径在 manifest 层互斥，由核心按优先级选择，不需要重编核心。

## 后果

- 正面：高阶能力与默认路径解耦，普通用户不受影响。
- 负面：体积大（Mesa + Turnip 约 30~60MB），编译链复杂（meson + Android 交叉编译）。
- 负面：不同 Adreno 世代 bug 多（尤其 a6xx 早期），必须有黑名单机制与快速回落。
- 负面：许可为 MIT + 部分 LGPL，动态链接分发需保留替换权（提供 .so 与源码链接）。

## 替代方案与被否原因

- **把 zink 做成默认路径**：兼容性与性能都不稳定，普通用户会踩坑。否决。
- **自己写 GL 4.6 翻译层**：工作量与正确性都不可行。否决。

## 验证方式

- 门禁测试：伪造 ICD 缺失/Vendor 不符/黑名单命中三种情况，断言自动回落且日志含原因码。
- 真机：Adreno 机型上跑 Voxy 场景，对比路径 A 的渲染正确性与帧时间。
