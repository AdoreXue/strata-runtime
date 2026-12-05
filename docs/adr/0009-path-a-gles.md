# ADR-0009 图形路径 A：符号兼容 libGL 直转 GLES

- 状态：已接受
- 日期：2026-12-05
- 修订：2026-12-05 第二版，改正产物命名与 LWJGL 注入方式（对应技术栈评审 B-1）

## 背景

MC 通过 LWJGL 调 libGL 的符号。传统做法（gl4es 系）是「每个 GL 调用都进一次翻译函数」，热路径上多一层判断与状态机。手机 CPU 单核性能有限，这一层很贵。

## 决策

### 1. 产物命名：叫 libGL.so，不叫 libGL.so.1

桌面 Linux 的 SONAME 是 `libGL.so.1`，但 Android 打包与加载规则不允许这个名字进 APK：

- APK 只把 `lib*.so` 形态的文件当作 native 库打包（`jniLibs` 里 `libGL.so.1` 会被丢弃）；
- `System.loadLibrary("GL")` 拼出的是 `libGL.so`，linker 的 app 命名空间也只认这个名字。

因此路径 A 的产物是 **`libGL.so`**（同理 `libglfw.so`、`libopenal.so`，均不带版本号后缀）。

### 2. LWJGL 侧注入

LWJGL 3 默认的 libname 是桌面名（`libGL.so.1` 等），启动 JVM 时必须显式改写：

```
-Dorg.lwjgl.opengl.libname=libGL.so
-Dorg.lwjgl.glfw.libname=libglfw.so
-Dorg.lwjgl.openal.libname=libopenal.so
```

**不要设 `org.lwjgl.librarypath` 指向 nativeLibraryDir。** 本项目用 `extractNativeLibs=false`（见 ADR-0012），该目录是空的；一旦设了 librarypath，LWJGL 会走 `System.load(绝对路径)` 而失败。只设 libname，让 LWJGL 落到 `System.loadLibrary` 路径，由 linker 命名空间从 APK 直接映射。

这四项 `libname` 属于「驱动契约」，必须在 caps 输出与会话启动日志里打出来，方便排查「为什么加载了错的库」。

### 3. 直转与垫片

符号兼容导出表，签名与 GL 3.3 core 一致，内部映射到 GLES 3.2 + 少量扩展。分两类：

1. **直转（fast path）**：语义与签名完全一致的函数，导出表里直接是 GLES 函数地址，或一层无分支 thin wrapper。例如 glBindTexture、glDrawArrays、glUniform*、glBufferData、glTexParameteri。
2. **垫片（slow path）**：语义有差异、必须做状态机或参数改写的函数。例如 glGetString（版本串改写）、glTexImage2D（internalformat 映射）、glBindFramebuffer（默认 FBO 0 重定向）、VAO 强制绑定、glGetIntegerv（能力改写）、glMapBuffer（映射方式差异）。

**指标**：slow path 调用占比，目标 <5%，每帧计数可 dump。

导出表与桩从 Khronos `gl.xml` 生成，手写只覆盖有差异的部分。禁止手写 4000 个函数。

### 4. 硬编码 `.so.1` 的第三方库：受控例外

有些 prebuilt native 库（部分渲染 mod、老版本 JNI 库）在代码里写死 `dlopen("libGL.so.1")` 或 `DT_NEEDED: libGL.so.1`。APK 里放不了这个文件名，所以：

- **能改的**：构建期用 `patchelf --replace-needed libGL.so.1 libGL.so` 改写其 DT_NEEDED。这是**唯一**允许的例外路径，且必须登记在 `docs/known-libs.md`（库名、来源、改动、校验和）。
- **改不了的**（运行时字符串拼接 dlopen）：不支持。核心在 caps 里报告 `gl_legacy_soname_unsupported=true` 并给出具体库名，不静默崩溃。
- 绝不允许的做法：往数据目录塞一个 `libGL.so.1` 再指望 `LD_LIBRARY_PATH` 生效——Android 的 linker 命名空间不认数据目录（也违反纪律：禁止从数据目录 dlopen）。

### 5. 与核心的分工

libGL.so 是**插件**（ADR-0004 形态），但呈现权在核心（ADR-0003）：它导出的 `glfwSwapBuffers` 等价物必须翻译成 `stratum_gfx_present_request`，且它**不得导入** `eglSwapBuffers` / `eglCreateWindowSurface` / `ANativeWindow_fromSurface`（符号审计见 ADR-0013）。它只允许 `eglGetCurrentContext` / `eglGetCurrentSurface` 这类只读查询。

## 后果

- 正面：绝大多数调用是一次间接跳转，接近原生。
- 正面：slow path 数量可量化、可优化，不是玄学。
- 负面：GLES 3.2 与桌面 GL 3.3 的差异（glGetString、纹理格式、精度、兼容性上下文）必须逐条处理，否则是「能跑但画错」。
- 负面：命名改变意味着不能直接复用官方 LWJGL 的 so 命名约定，所有 prebuilt 库都要按第 4 节检查一遍。
- 负面：fixed-function（MC ≤1.12）不在本路径范围内，遇到即报错。

## 替代方案与被否原因

- **保留 `libGL.so.1` 名字并改写打包规则**：AGP 的 native 打包不接受非 `lib*.so` 文件，且要用的话得关掉 jniLibs 改用 assets + 运行期落盘，直接撞上 W^X。否决。
- **复用 gl4es**：现成但每调用都翻译，维护停滞。否决（可作为兜底插件）。
- **Zink 直接跑**：路径 B，性能与兼容性取决于 Vulkan 驱动，不能作为默认。否决为默认。

## 验证方式

- **命名与打包测试**：往 `jniLibs/arm64-v8a/` 放一个 `libfoo.so.1`，构建后断言它**不在** APK 里（证明规则本身），且 `libGL.so` 在 `lib/arm64-v8a/` 下。
- **加载测试**：启动日志里打印 LWJGL 实际加载的库路径，断言结尾是 `libGL.so` 且来自 APK（`/data/app/…/base.apk!/lib/arm64-v8a/`）。
- **符号审计测试**：确认 libGL.so 未导入 eglSwapBuffers 等保留符号（拒绝加载坏插件的用例见 ADR-0013）。
- **GL 冒烟测试**：shader + VBO + FBO + 贴图 + 状态查询全通过。
- **slow path 计数器**：跑 MC 主菜单与世界，统计占比并公示。
