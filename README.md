# Strata

Android 上的 Minecraft Java 版**运行时内核**：嵌入 JRE、持有 Surface、驱动帧循环、以版本化 ABI 承载插件。

不是启动器 UI。宿主只提供 Surface、生命周期与输入，其余全在内核。

> 状态：**M2**。核心库、插件 ABI、帧循环与内嵌 JRE 引导已可运行，设计文档不入库（见下）。

## 目标

- 渲染热路径零 Java 回调，零 JNI 出栈。
- 高频数据不进 Java 堆；跨边界只有句柄。
- 图形默认走「符号兼容 libGL → GLES 3.2 直转」，桌面 GL 4.6 需求由可选 Kopper/zink 插件承担。
- 能力声明 + 统一降级，任何设备差异变成日志而不是闪退。

## 仓库结构

```
core/              C++ 核心（EGL 所有权、帧循环、句柄表、caps、JVM 引导）
rust/              Rust：JNI 入口、插件加载与协商、cxx 边界
plugin/            样例插件与插件实现（sample_triangle / gl-gles32 / glfw-android / openal-oboe）
include/strata/    插件 ABI 与核心公共头文件
app/               Android 瘦宿主（Surface、生命周期、探针按钮）
test/host/         宿主侧无 Android 依赖的单元测试
tools/             资产打包与 CI 校验脚本
```

## 文档

设计文档（15 篇 ADR、架构、技术栈、路线图、JRE 引导、真机验收、版本规则）**不随仓库分发**，只在本机保存：

```
/sdcard/Download/DSH-Go/strata-docs/
```

仓库只保留代码、构建脚本与许可证文件。

## 关键约束（摘要）

| 项 | 定案 |
|---|---|
| 包名 / 前缀 / 产物 | top.next.strata / strata_ / libstrata.so |
| ABI | arm64-v8a 单架构 |
| minSdk | 29 |
| MC 目标 | 1.20.1 先验，架构兼容 1.21.x |
| JRE | 随 APK 分发（JDK 17 / 21 并存） |
| 许可证 | GPL-3.0-only + 插件例外 |

## 许可

核心代码：GPL-3.0-only，见 [LICENSE](LICENSE)。
插件例外说明见 [PLUGIN-EXCEPTION.md](PLUGIN-EXCEPTION.md)。
随包分发的 OpenJDK 为独立程序（GPLv2 + Classpath Exception），其源码获取途径见该文件。
