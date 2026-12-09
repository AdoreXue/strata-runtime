# Strata

Android 上的 Minecraft Java 版**运行时内核**：嵌入 JRE、持有 Surface、驱动帧循环、以版本化 ABI 承载插件。

不是启动器 UI。宿主只提供 Surface、生命周期与输入，其余全在内核。

> 状态：**M3**。核心库、插件 ABI、帧循环、内嵌 JRE 引导与路径 A（符号兼容 libGL → GLES 3.2）已可运行；
> 真正的 Minecraft 启动由独立仓库的启动器闭环，内核对外只给 C ABI 与资源包。设计文档不入库（见下）。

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

## 面向启动器的发布物

内核不发「SDK」，发两份可下载的压缩包，各自只回答一个问题。启动器（另一个仓库、另一个包名）用 GitHub Release 资产即可，无需 token，也无需跨仓库读 Actions artifact。

| release tag | 资产 | 内容 |
|---|---|---|
| `native-0.3.0` | `strata-native-arm64-v8a.zip` | libstrata.so / libGL.so / libglfw.so / libc++_shared.so + include/strata/{strata.h,plugin.h} |
| `lwjgl-3.3.1` | `strata-lwjgl-3.3.1-arm64-v8a.zip` | MC 1.20.1 需要的 7 个 org.lwjgl jar + 5 个 bionic 原生库（**不含 libglfw.so**） |

装法（两份包的 README.txt 与本机 ADR-0020 有完整说明）：

- 所有 `.so` 放 nativeLibraryDir（APK 里即 `jniLibs/arm64-v8a/`），`java.library.path` 与 `org.lwjgl.librarypath` 只写这一个目录。
- 必须 `android:extractNativeLibs="true"`（Gradle `useLegacyPackaging = true`）：LWJGL 自己拼绝对路径 dlopen，不落地就没有文件可加载。
- `org.lwjgl.opengl.libname=libGL.so`（Android 打包规则不允许 `.1` 后缀）。
- GLFW 只能来自内核那份，替换成原版 GLFW 会绕开内核的 present sink 与帧循环。
- 重复启动必须 `stratum_jvm_shutdown` 再 `stratum_jvm_boot`（一个进程一个 JVM）。

两份包都带 MANIFEST.json（每个文件的 size 与 sha256），并由 `tools/verify_pack.py` 在 CI 里解包复核：清单列出的文件必须对得上，未登记的载荷文件报错，README/MANIFEST 视为文档豁免。

## 文档

设计文档（15 篇 ADR、架构、技术栈、路线图、JRE 引导、真机验收、版本规则）**不随仓库分发**，只在本机保存：

```
/sdcard/Download/DSH-Go/strata-docs/
```

仓库只保留代码、构建脚本与许可证文件。

## 关键约束（摘要）

| 项 | 定案 |
|---|---|
| 包名 / 前缀 / 产物 | com.strata.core / strata_ / libstrata.so |
| ABI | arm64-v8a 单架构 |
| minSdk | 29 |
| MC 目标 | 1.20.1 先验，架构兼容 1.21.x |
| JRE | 随 APK 分发（JDK 17 / 21 并存） |
| 许可证 | GPL-3.0-only + 插件例外 |

### 应用标识

| 实体 | 标识 |
|---|---|
| 内核调试 App（本仓库 app 模块） | `com.strata.core` |
| 内核 C ABI 前缀 | `stratum_`（与包名无关，见 ADR-0019） |
| 内核 JNI 入口（只服务调试 App） | `Java_com_strata_core_NativeBridge_*` |
| 样例插件 | `com.strata.core.sample.triangle` |
| 启动器（独立仓库） | `com.strata.launcher` |

改包名时要同时改四处：`app/build.gradle.kts` 的 `namespace` 与 `applicationId`、`app/src/main/java` 下的目录与 `package` 语句、`rust/strata/src/lib.rs` 与 `compat/*/src/*_jni.*` 里的 `Java_*` 符号名、`.github/workflows/build.yml` 里的符号断言。改 `applicationId` 等于换了一个 App：旧的 `top.next.strata` 不会被覆盖，需先卸载。

## 许可

核心代码：GPL-3.0-only，见 [LICENSE](LICENSE)。
插件例外说明见 [PLUGIN-EXCEPTION.md](PLUGIN-EXCEPTION.md)。
随包分发的 OpenJDK 为独立程序（GPLv2 + Classpath Exception），其源码获取途径见该文件。
