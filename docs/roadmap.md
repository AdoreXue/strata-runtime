# 路线图

每个里程碑都必须能**被验证**，不能验证的不算完成。

## M0 骨架与加载（已完成）

- 仓库骨架、构建脚本、versions.env、CI 工作流
- libstrata.so 可编出（空实现 + JNI 入口 + 日志）
- 插件加载器：路径/哈希/ABI 校验、DAG 排序、符号审计
- 样例插件（仅打印一行）能从 nativeLibraryDir 加载

**验收**
1. 本机 cargo-ndk 编出 arm64 的 libstrata.so，CI 打出 debug APK。
2. 样例插件加载成功并打印协商后的 ABI 版本。
3. 五种坏插件（哈希不符 / ABI 不符 / 依赖成环 / 缺 required 能力 / 导入 eglSwapBuffers）全部被拒载，错误码正确，进程存活。
4. 日志格式统一（模块 + 级别 + 时间戳），可 grep。

## M1 呈现闭环（无 JVM，当前）

- 核心持有 EGL + ANativeWindow，帧循环跑起来
- present 请求 → 帧尾 present sink 呈现；ADPF 上报与目标帧时间（API 33+，29–32 走固定节奏）
- 样例插件通过函数表画一个三角形

**已落地（ABI 0.2.0）**
- `PresentSinkV1` 抽象（`core/src/present_sink.h`）+ EGL 实现（`core/src/sink_egl.cpp`，全进程唯一 `eglSwapBuffers`）+ 可替换的假 sink（宿主测试用）。
- 插件契约 `include/strata/plugin.h`：单导出 `stratum_plugin_query`，size + major/minor 协商，`stratum_host_api_v1`（present_request / get_caps / has_capability / log）与 `stratum_plugin_api_v1`（init / resize / draw_frame / shutdown）。
- 帧统计 `stratum_frame_stats`（frames / present_requests / presents / skipped / p50 / p95 / max / jni_calls_in_frame），`stratum_frame_loop_stats` 取快照。
- 符号审计：单张无条件禁止表共 18 项（ADR-0013 第三版）。
- 宿主测试 `test/host/run.sh`：82 项检查，覆盖 A2–A5 的宿主侧对账；CI 每次 push 都跑。

**验收**
1. 画面稳定 60/120fps，帧时间日志 p95 达标。
2. Surface 销毁/重建（前后台 20 次）无崩溃、无泄漏，句柄表回到基线。
3. 每帧 present 请求数 == sink 的 present 次数（EGL sink 下即 eglSwapBuffers 数）。
4. 帧内 JNI 调用计数为 0。

## M2 JRE 引导与 GLFW 兼容层

- libjvm 以裸名 dlopen 从 APK 内映射（见 ADR-0012），JVM 起来，classpath 正确
- 最小 Java 测试程序（建窗、清屏、poll、swap）跑通
- GLFW 3.3 ABI 兼容层（窗口、事件、鼠标、键盘、剪贴板）

**已落地（M2 进行中）**
- 引导核心 `core/src/jvm.cpp`：两级定位（裸名 `dlopen("libjvm.so")` 优先，`<jre>/lib/[<arch>/]{server,client}/libjvm.so` 兜底），`libjsig` 先载、`libjli` 次之、`libjvm` 最后，`JNI_CreateJavaVM` 严格来自我们自己的库。
- 参数注入：`java.home` / `java.class.path` / `java.io.tmpdir` / `user.home` / `os.name=Linux` / `headless` / `-XX:-UsePerfData` / `-Xmx`-`Xms`-`ActiveProcessorCount`，option 字符串有稳定存储活过 VM 生命周期。
- 资产包：`tools/make_pack.sh` 产出 `<out>/{jre,classes}/{pack.zip,pack.sha256,version.txt}`，JRE 的 `.so` 同时进 jniLibs（`STRATA_JRE_LIBS=both|jni|assets`）。
- 安装器 `JreInstaller`：`java.util.zip` 流式解压 + 目录穿越校验 + 版本戳最后写；`ensure()` 与 `ensureClasses()` 共用同一套逻辑。
- 自检程序 `tools/probe/Probe.java`：打印版本/路径/核数/堆上限，故意触发被捕获的 NPE 验证信号链，结果写 `files/probe.txt`。
- 应用侧按钮：boot embedded jvm / run probe main，probe 报告直接显示在界面上。
- JRE 构建：fork 的 `strata-jre-aarch64` 工作流按钉定的 jdk21u tag 构建，`readelf` 断言 `PT_LOAD` 对齐 `0x4000`，产物同时上传 artifact 与 rolling release 资产。

**验收**
1. 测试程序退出码 0，打印 GL 版本 3.3。
2. 连跑 20 次无内存增长（RSS 稳定）。
3. 事件从宿主推入到 Java 回调延迟 < 2 帧。

## M3 路径 A：libGL.so（符号兼容直转）

- 从 gl.xml 生成导出表，直转 + 垫片两类
- GL 冒烟测试（shader/VBO/FBO/贴图/状态查询）
- 真 MC 1.20.1 进主菜单并创建世界

**验收**
1. 冒烟测试全绿。
2. MC 主菜单与游戏内可玩，无 GL 错误日志。
3. slow path 占比 < 5%（计数器 dump）。

## M4 输入、音频、生命周期

- 触摸映射（虚拟摇杆/按钮）到 GLFW 事件
- Oboe 低延迟流 + OpenAL 兼容层（基本 3D 定位）
- 前后台、来电、锁屏、音频焦点

**验收**
1. 菜单可完整操作，进入世界后可行走。
2. 音效可听，端到端延迟可测（< 60ms 目标）。
3. 10 次前后台切换后无音频泄漏、无上下文丢失错误。

## M5 插件化完备与路径 B

- 多插件共存、manifest 优先级、A/B 图形路径切换
- Kopper/zink/Turnip 插件 + 门禁与自动回落

**验收**
1. 不重编核心，仅改 manifest 即可切换 A/B。
2. Turnip 缺失 / 非 Adreno / 黑名单命中三种情况均自动回落并记录原因。
3. ABI 一致性测试插件（旧 size / 旧 minor）通过。
