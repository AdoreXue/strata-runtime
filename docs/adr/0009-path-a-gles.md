# ADR-0009 图形路径 A：符号兼容 libGL 直转 GLES

- 状态：已接受
- 日期：2026-12-05

## 背景

MC 通过 LWJGL 调 libGL.so.1 的符号。传统做法（gl4es 系）是「每个 GL 调用都进一次翻译函数」，热路径上多一层判断与状态机。手机 CPU 单核性能有限，这一层很贵。

## 决策

提供**符号兼容**的 libGL.so.1，签名与 GL 3.3 core 一致，内部映射到 GLES 3.2 + 少量扩展。分两类实现：

1. **直转（fast path）**：语义与签名完全一致的函数，导出表里直接就是 GLES 函数的地址（或一层无分支的 thin wrapper）。例如 glBindTexture、glDrawArrays、glUniform*、glBufferData、glTexParameteri。
2. **垫片（slow path）**：语义有差异、必须做状态机或参数改写的函数，例如 glGetString（版本串改写）、glTexImage2D（internalformat 映射）、glBindFramebuffer（默认 FBO 0 重定向）、VAO 强制绑定、glGetIntegerv（能力改写）、glMapBuffer（映射方式差异）。

**指标**：slow path 调用占比。目标 <5%。每次进 slow path 计数，可 dump。

生成方式：从 Khronos gl.xml 生成导出表与桩，手写只覆盖有差异的部分。禁止手写 4000 个函数。

## 后果

- 正面：绝大多数调用是一次间接跳转，接近原生。
- 正面：slow path 数量可量化、可优化，不是玄学。
- 负面：GLES 3.2 与桌面 GL 3.3 的差异（glGetString、纹理格式、精度、兼容性上下文）必须逐条处理，否则是「能跑但画错」。
- 负面：fixed-function（MC ≤1.12）不在本路径范围内，遇到即报错（见下）。

## 替代方案与被否原因

- **复用 gl4es**：现成但每调用都翻译，且维护停滞。否决（可作为兜底插件）。
- **Zink 直接跑**：路径 B，性能与兼容性取决于 Vulkan 驱动，不能作为默认。否决为默认。

## 验证方式

- GL 冒烟测试：shader + VBO + FBO + 贴图 + 状态查询全通过。
- slow path 计数器：跑 MC 主菜单与世界，统计占比并公示。
