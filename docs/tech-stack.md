# Strata 技术栈（v2 修正版）

> 版本 v2 / 2026-12-05。修正 v1 的 5 处事实错误与 2 处工程量低估，并补充 5 项额外发现。
> 阅读顺序：§0 总述 → §1–§7 分层（每层含「选型 / 约束与边界 / 已知工程量风险」）→ 附录 A 修正摘要 → 附录 B 额外发现。

## 0 总述

Strata 是 Android 上的 Minecraft Java 版**运行时内核**。宿主管四件事：Surface、生命周期、输入、权限弹窗；其余全在内核里。

一句话定位：Pojav / Boat 的"运行时那一半"，但把图形从"每次调用翻译一层"换成"符号兼容直转"，把图形后端的 Java 侧配置换成 native 声明式清单，把崩溃换成能力声明 + 降级。

三条不可让的线：渲染热路径零 Java 回调；核心独占最终呈现；插件之间只能经版本化 ABI 说话。

## 1 平台与构建层

**选型**
- NDK r27 + clang，C++17
- Rust stable（cdylib）+ cxx（仅内部边界），`rust-toolchain.toml` 锁版本
- cargo-ndk 交叉编译；Gradle / AGP 只打包，不参与 native 编译
- minSdk 29 / targetSdk 跟随最新 / 只出 arm64-v8a
- GitHub Actions（ubuntu-latest）产出 APK

**约束与边界**
- 唯一可信 .so 目录是 APK 的 `nativeLibraryDir`（`lib/arm64-v8a`），核心不按路径搜索、不读环境变量拼路径
- 单一产物 `libstrata.so`：Rust 外皮静态链 C++ 核心
- 本机（arm64 proot）打不出 APK：官方 aapt2 / zipalign 只有 x86_64 版。本机只做 cargo-ndk 编译验证，APK 一律由 CI 产出

**已知工程量风险**
- AGP 默认 `extractNativeLibs=false`，libs 直接从 APK mmap：手工打包路径必须 `zipalign -p 4` 且不压缩，否则 dlopen 直接失败
- 核心 + 三个兼容层是多个 cdylib，需要统一的 build 脚本拷进 jniLibs，否则产物与仓库漂移

## 2 JVM 层（全项目最大工程量）

**选型**
- OpenJDK 17（对应 1.20.1）/ JDK 21（对应 1.21.x），aarch64 **bionic 构建**，随 APK 分发
- 进程内启动：从**自带的 libjvm.so dlsym 出 `JNI_CreateJavaVM`** 再调用。禁止使用系统的 `libnativehelper` / `libandroid_runtime`：那是给系统进程准备 ART 用的，APP 层调用必失败
- 构建路线：fork Pojav 系的 `openjdk-build-multiarch` 并维护自己的补丁集
- LWJGL 3.3.1 / 3.3.3 只替换 native 部分，Java 侧一行不改

**约束与边界**
- `libjvm` 及其 DT_NEEDED（`libjava`、`libjli`、`libverify`…）必须落在同一个 linker namespace，也就是全部进 jniLibs
- `java.home` 必须显式注入：JVM 无法从 libjvm 自身路径推导（它被 map 在 APK 里）
- 不 exec 任何外部二进制，一切走进程内

**已知工程量风险（必须前置验证，不要拖到集成期）**
- bionic 补丁集：`pthread_setname_np` 签名差异、`getcontext`/`ucontext`、`sched_getcpu`、若干 `sysconf` 项、`os_linux` 分支、`libjli` 的 launcher 依赖
- **信号处理器冲突**：HotSpot 依赖 SIGSEGV 做隐式空指针检查与安全点轮询，而 ART 在同一进程已经装了自己的 SIGSEGV / SIGBUS 处理器。不处理就是随机崩溃（尤其在 JIT 生效之后）。见附录 B-2
- CDS / AOT 不可用，首次类加载与首帧会明显慢
- **M0 的判据不是"能跑游戏"，是"最小 HotSpot 起来并打印 `java.version`"**。这一步过不去，后面全是空谈

## 3 图形层

**选型**
- 底座：EGL 1.4 + GLES 3.2
- **路径 A（默认插件）**：符号兼容 libGL，把 GL 3.3 core 语义直转 GLES 3.2。直转（绝大多数）+ 垫片（少量语义差异）两类，导出表从 `gl.xml` 生成，不手写
- **路径 B（可选插件）**：Mesa fork（Kopper）+ zink + Turnip，仅面向高通 Adreno；面向 Voxy 这类要桌面 GL 4.6 的模组
- **Vulkan 能力声明保守写 1.1 / 1.2**，1.3 只在运行时探测、不在清单里承诺
- 明确不用 ANGLE、GL4ES、VirGL，也不依赖容器或宿主 GPU 虚拟化

**约束与边界**
- 唯一呈现点：插件只能调 `stratum_gfx_present_request`，不得自行 swap；导入 `eglSwapBuffers` 的插件在加载期被拒
- 呈现抽象必须同时容纳 EGLSurface 与 VkSwapchain 两种后端，见附录 B-3
- 能力查询不返回错误码，返回安全值 + 记日志；清单里 required 不满足才拒绝加载

**已知工程量风险**
- 直转的慢路径比例决定成败：`glMapBuffer` 家族、客户端数组、精度差异、缺失扩展的模拟
- `libGL` 的命名与 Android 打包规则冲突，见附录 B-1（这条会改 ADR-0009 / 0012 / 0013）
- 路径 B 的 Vulkan loader 与 KGSL 权限，见附录 B-4

## 4 窗口与输入层

**选型**：自写 libglfw（GLFW 3.3 ABI 子集），窗口系统跑在核心的 EGL 表面上；触屏 → 虚拟摇杆/按键 → GLFW 事件，全 native 合成。

**约束与边界（这是一个中型独立项目，不是几个函数）**
- 首版最小子集：窗口创建/销毁、上下文管理（window hint 子集、make current、swap interval）、基础输入（键位、鼠标位置与按键、光标模式、字符回调）、时间查询、`glfwGetProcAddress`
- 其余全部安全桩 + 能力声明：返回 `GLFW_FALSE` / 空句柄 / 无操作，并打一条日志，等原版跑通后再逐个补齐
- 不做多窗口、不做真实 monitor 枚举（只报一个虚拟 monitor）、不做平台专属扩展
- 这是为"Java 侧 LWJGL 一行不改"付的代价，必须写在 README 里，不能假装它便宜

**已知工程量风险**：GLFW 3.3 与 3.4 的行为差异（部分模组按 3.4 写）；IME 组合输入；游戏手柄到 GLFW joystick 的映射

## 5 音频层

**选型**：Oboe（AAudio 优先，回落 OpenSL），LowLatency + Exclusive。libopenal 做的是**基于 Oboe 的薄封装**，对外只暴露 OpenAL 子集 ABI：device / context / source / buffer / listener 核心 + 3D 定位。

**约束与边界**
- 目标不是重写 OpenAL Soft，而是"可控调度 + 可诊断"：我们要能看见 underrun、能控制延迟档位
- EFX / EAX / HRTF 首版 stub，能力声明里明确写不支持，模组查询时返安全值
- 混音跑在自己的 native 线程，不占 Java 线程、不进渲染线程

**已知工程量风险**：各机型 `framesPerBurst` 差异导致缓冲策略要自适应；Exclusive 失败必须静默回落 Shared；被系统录音/通话抢占后的重新打开

## 6 调度与诊断层

**选型**：ADPF。**NDK 侧 `APerformanceHintManager` / `APerformanceHintSession` 是 API 33 引入**，因此：API 33+ 用 ADPF，**API 29–32 全部走固定节奏**。自写轻量 logger（统一 tag）+ 帧时间计数器；Perfetto / atrace 作为可选 trace 通道。

**约束与边界**
- 渲染提交线程与输入线程放进同一个 hint session
- target 帧时间跟随当前刷新率，不是写死 16.6ms，见附录 B-5
- 不手动绑核、不改 governor、不调 `sched_setscheduler`

**已知工程量风险**：OEM 对 ADPF 的实现质量参差，返回值不能当真理；`reportActualWorkDuration` 的时间戳必须真实，否则调度器被误导

## 7 宿主层

Kotlin + Jetpack Compose，只碰 Surface / 生命周期 / 输入转发。第一版可以是空壳 Activity + 一个按钮，不是本项目的重点。

## 8 与 Pojav 的路线差异

Pojav 是"GL4ES 或 VirGL 或 ANGLE 三选一"，每一层都是逐调用翻译；Strata 是"符号兼容直转 + 可选 zink"。这是性能路线上最根本的差别，也是本项目存在的理由。

---

## 附录 A 修正摘要

| # | 原文问题 | 修正后 | 影响 |
|---|---|---|---|
| 1 | ADPF（API 31+），29/30 降级 | NDK 侧 API 33+ 才可用；API 29–32 全部固定节奏 | 降级分支从两段变三段；M1 验收基线要改；minSdk 29 意味着大量设备走固定节奏，不能当边缘情况 |
| 2 | "JNI Invocation API 进程内启动" | 必须自带 bionic 补丁的 aarch64 OpenJDK，从自己的 libjvm.so dlsym `JNI_CreateJavaVM` | 冒出一个重型子项目；它是 M2 的前置条件，必须排在图形之前验证 |
| 3 | 路径 B 声明 Vulkan 1.3 | 清单声明 1.1 / 1.2，1.3 只做运行时探测 | 插件门禁放宽，减少"装了跑不起来"的误判；能力表要多一列"实测值" |
| 4 | 自写 libglfw"几个函数" | 中型独立项目，最小子集 + 安全桩，明确列出首版范围 | 排期 +2~3 周；M2 只做子集，验收标准改为"原版能开窗并进主菜单" |
| 5 | 自写 libopenal 兼容层 | 基于 Oboe 的薄封装 + OpenAL 子集 ABI，EFX stub | 范围收敛到"核心播放 + 3D 定位"；验收改为"能听出左右声道与衰减" |

## 附录 B 额外发现

### B-1 `libGL.so.1` / `libglfw.so.3` / `libopenal.so.1` 的命名与 Android 打包规则冲突

**依据**：APK 的 native 库只打包 `lib*.so`；linker 的 namespace 也只搜索 `nativeLibraryDir` 里以 `.so` 结尾的文件。而 `libGL.so.1` 的结尾是 `.so.1`。换句话说，v1 文档里"自写符号兼容 libGL.so.1"这个文件名，**在 Android 上根本无法以 jniLibs 的形式交付**。

**影响**：路径 A 的核心产物按原名进不了 APK。若退到"从数据目录加载"，既违反 ADR-0013（唯一可信目录），也让符号审计失去意义。

**建议**：产物命名 `libGL.so` / `libglfw.so` / `libopenal.so`，启动时向 JVM 注入库名覆盖：`-Dorg.lwjgl.opengl.libname=libGL.so`、`-Dorg.lwjgl.glfw.libname=libglfw.so`（LWJGL 3 支持这几个属性）。对硬编码 `.so.1` 的少数库，再开一个**受控例外**：assets 里存原名文件，首启解压到私有目录，用 `android_dlopen_ext` + 私有 namespace 加载并校验摘要——这个例外必须写进 ADR，而不是偷偷做。

### B-2 HotSpot 与 ART 的信号处理器冲突

**依据**：HotSpot 的隐式空指针检查依赖自己安装的 SIGSEGV 处理器（`JVM_handle_linux_signal`），安全点轮询也依赖信号。ART 在同一进程早已安装 SIGSEGV / SIGBUS / SIGILL 处理器用于 GC 与校验。两个运行时抢同一组信号。

**影响**：不处理就是"跑几分钟后随机 SIGSEGV/SIGBUS"，且堆栈看起来像游戏自己的 bug，极难定位。

**建议**：链接 HotSpot 标准的 `libjsig` 做信号链（先问 ART 要不要处理，再转给 HotSpot）；`-XX:-ImplicitNullChecks` 只作为兜底（有性能代价，不要默认开）。M0 探针阶段就要跑一个"分配 2GB 堆 + 循环 100 万次空指针捕获"的压力用例。

### B-3 呈现契约必须按后端抽象，否则路径 B 会打破 ADR-0003

**依据**：路径 A 的呈现是 `EGLSurface` + `eglSwapBuffers`；路径 B（Kopper）的呈现是 `VkSwapchainKHR` + `vkQueuePresentKHR`。两者的句柄类型和调用都不同。

**影响**：如果 ADR-0003 把"唯一 swap 点"写死成 EGL，路径 B 只能绕过核心自己建 swapchain，契约当场破产。

**建议**：核心定义 present sink 抽象（create / resize / acquire / present / destroy 五个动作），提供 EGL 与 Vulkan 两个实现；插件侧接口不变，永远只有 `stratum_gfx_present_request(handle, fence)`。ADR-0003 需要按此改写。

### B-4 Android 系统 Vulkan loader 不保证加载外部 ICD

**依据**：系统 `libvulkan.so` 的 ICD 搜索路径由 `/vendor/etc/vulkan/icd.d` 与 SELinux 决定，app 不可写；`VK_ICD_FILENAMES` 在多数 ROM 上对普通 app 不生效。

**影响**：Turnip 装进 APK 了，`vkEnumeratePhysicalDevices` 也可能返回 0 个设备，表现为"插件加载成功但不能用"。

**建议**：插件自带 loader（Mesa 的 loader 可编进来），或直接 `dlopen` ICD 并走 `vk_icdGetInstanceProcAddr`（Turnip 导出该符号），完全绕开系统 loader。同时要确认 `/dev/kgsl-3d0` 对 untrusted_app 可访问——部分 OEM ROM 收紧了这条。

### B-5 ADPF 的 target 帧时间必须跟随可变刷新率

**依据**：LTPO 屏在 1–120Hz 之间动态切换；固定上报 16.6ms 的 target，在 120Hz 下等于告诉调度器"你可以慢一半"，在 30Hz 省电模式下又会过度要求。

**影响**：上报错误的 target 比不上报更糟——调度器被误导后会出现周期性掉帧。

**建议**：NDK **没有** `ANativeWindow_getFrameRate`（已核对 r27c 的 native_window.h，只有 set 系列），所以刷新率只能从 `AChoreographer_registerRefreshRateCallback`（API 30+，回调给 vsyncPeriodNanos）或宿主侧告知拿到；刷新率变化时更新 hint session 的 target 并回写 `ANativeWindow_setFrameRate`；把"当前刷新率"打进诊断日志。

### B-6（次要）`extractNativeLibs=false` 下 JVM 对自身路径的假设

**依据**：libs 直接从 APK 内 mmap，`/proc/self/maps` 里看到的是 APK 路径而非可写目录。JVM 的一些代码路径会尝试从自身位置推导 `java.home` 或临时目录。

**建议**：`java.home`、`java.io.tmpdir`、`user.home` 全部显式注入到应用私有目录；启动日志里打印这三个值，便于排障。
