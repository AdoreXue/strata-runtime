# ADR-0007 线程模型与 ADPF 调度

- 状态：已接受
- 日期：2026-12-05
- 修订：2026-12-05 第二版，修正 ADPF 的 NDK API 边界（31 → 33）、补可变刷新率跟随（对应技术栈评审 B-5）

## 背景

帧时间由最慢的线程决定。渲染提交、输入采样、逻辑线程如果各自被系统随便调度，抖动会直接变成卡顿。Android 提供 ADPF（Performance Hint API）让应用把「目标帧时间」和「实际耗时」告诉系统，由系统决定升频，而不是我们手动绑核。

## 决策

### 1. 线程清单

| 线程 | 归属 | 职责 |
|---|---|---|
| core-ctl | 核心 | 生命周期、插件加载、caps 探测、JVM 引导 |
| guest-main | 核心创建、guest 使用 | MC 主逻辑（`net.minecraft.client.main.Main`） |
| guest-render | 核心创建、guest 使用 | 渲染线程，持有 EGL context 的 current 绑定；**帧的 epilogue（present + ADPF 上报）也在这里执行** |
| input | 核心 | 从事件环取出、合成、派发给 guest |
| hint-looper | 核心 | 带 Looper 的线程，只用于 AChoreographer 刷新率回调（见下） |
| audio | Oboe 回调线程 | 混音，禁止阻塞、禁止分配、禁止加锁 |
| io | guest 自建 | 网络与磁盘 |

guest 线程**必须**由核心创建：只有核心知道何时 attach 到 JVM、何时设置 EGL current、何时把线程加入 hint session。

### 2. ADPF 的 API 门禁：33，不是 31

已核对 NDK r27c 的 `android/performance_hint.h`：

```c
APerformanceHintManager* APerformanceHint_getManager() __INTRODUCED_IN(__ANDROID_API_T__);
APerformanceHintSession* APerformanceHint_createSession(
        APerformanceHintManager* manager, const int32_t* threadIds, size_t size,
        int64_t initialTargetWorkDurationNanos) __INTRODUCED_IN(__ANDROID_API_T__);
int64_t APerformanceHint_getPreferredUpdateRateNanos(APerformanceHintManager* m) __INTRODUCED_IN(__ANDROID_API_T__);
int APerformanceHint_updateTargetWorkDuration(APerformanceHintSession*, int64_t) __INTRODUCED_IN(__ANDROID_API_T__);
int APerformanceHint_reportActualWorkDuration(APerformanceHintSession*, int64_t) __INTRODUCED_IN(__ANDROID_API_T__);
```

`__ANDROID_API_T__` = 33（Android 13）。**API 31 只是 Java 侧 `PerformanceHintManager` 的引入版本，本项目不碰 Java 侧（纪律①），所以门禁就是 33。**

按 API 级别分层，能力逐级增强：

| API | 可用能力 |
|---|---|
| 33 | getManager / createSession（创建时一次性给 threadIds）/ getPreferredUpdateRateNanos / updateTargetWorkDuration / reportActualWorkDuration（单一总时长）/ closeSession |
| 34 | `APerformanceHint_setThreads`——允许动态加减线程 |
| 35 | `APerformanceHint_reportActualWorkDuration2` + `AWorkDuration`（CPU / GPU 分开上报）、`setPreferPowerEfficiency` |

**降级边界**：API 33+ 用 ADPF；**API 29–32 全部走固定节奏**（按 target fps 定时，不绑核，不报 hint），并在 caps 里把 `has_adpf=false` 如实返回，日志一行「ADPF 不可用（api_level=N）」。

**探测方式**：`dlopen("libandroid.so")` + `dlsym` 逐符号探测，而不是只看 api_level —— OEM 可能裁掉。M0 的 `core/src/runtime.cpp:probe_adpf` 已是这个形态。

### 3. 目标帧时间跟随可变刷新率

NDK 里**没有** `ANativeWindow_getFrameRate`（已核对 `native_window.h`，只有 set 系列）。所以要拿到刷新率必须走下面三件事的组合：

1. **系统建议值优先**：`APerformanceHint_getPreferredUpdateRateNanos(manager)`（API 33+）返回系统期望的更新间隔，直接作为 target 基线。
2. **刷新率变化可观测**：`AChoreographer_registerRefreshRateCallback(choreographer, cb, data)`（**API 30**），回调签名 `void (*)(int64_t vsyncPeriodNanos, void* data)`。注意 `AChoreographer_getInstance()`（API 24）要求当前线程有 Looper，因此注册与回调都放在 `hint-looper` 线程上，回调里只做一件事：算出新 target 并 `updateTargetWorkDuration`。
3. **反向告知系统目标帧率**：`ANativeWindow_setFrameRate(window, fps, compatibility)`（API 30）/ `ANativeWindow_setFrameRateWithChangeStrategy`（API 31）。这样 120Hz 屏在跑 60fps 的 MC 时不会空转刷新，省电也稳帧。

组合策略（按优先级取第一个可用）：

```
target = ADPF.getPreferredUpdateRateNanos()      若 API>=33 且非 0
       = 1e9 / refreshCallbackHz                 若收到过刷新率回调（API>=30）
       = 1e9 / hostReportedHz                    宿主在 attach 时告知（一次性，非每帧）
       = 16.67ms                                 兜底（API 29 且宿主未给）
```

刷新率变化时（例如 60↔120 切换）：

- 重算 target，`updateTargetWorkDuration`；
- 同时调 `setFrameRate` 把「我们想要的帧率」回写给系统；
- 掉帧判定阈值按 target 的倍数算，不写死 16.67。

**坑**：target 不跟随刷新率会导致两类错误——120Hz 屏上按 16.67ms 上报，系统以为你只要 60fps，不给你升频；或按 8.33ms 上报但实际渲染 16.67ms，每帧都被判超时，调度器疯狂升频反而更热。

### 4. 上报点与 ADR-0003 的 epilogue 绑定

ADPF 的 `reportActualWorkDuration` 必须与 present 严格同帧配对，因此它写在 present sink 的 `present` 之后（ADR-0003 第 2 节第 2 步），不另起线程、不延后到下一帧。

时间基准统一用 `clock_gettime(CLOCK_MONOTONIC)`（NDK 头文件明确要求 steady clock 语义）。

### 5. 不绑核

禁止 `sched_setaffinity`。唯一允许的线程优先级操作是 audio 线程（URGENT_AUDIO），其余交给系统。ADPF 本身就是「告诉系统我想要什么」的官方通道，手动绑核只会让调度器失去调整空间。

## 后果

- 正面：升频由系统按真实需求决定，不会因为「不知道要干嘛」而降频。
- 正面：帧时间分解（CPU / GPU / 等待）来自同一处，可出 trace。
- 负面：CPU 侧要用 `CLOCK_THREAD_CPUTIME_ID` 才拿得到真实占用时间；GPU 侧要 `GL_EXT_disjoint_timer_query` 或 Vulkan timestamp query，两者都不可用时只能上报总时长。
- 负面：API 33 的 `createSession` 是「创建时定线程」，之后要加减线程得等到 34 的 `setThreads`；我们的线程集在启动后基本固定，可接受。
- 负面：刷新率回调依赖 Looper，多了一个常驻线程（极低负载，仅回调时才醒）。
- 负面：多线程同 session 的语义依赖 OEM 实现质量，必须在真机上实测。

## 替代方案与被否原因

- **手动绑核 + 手动调频**：需要 root，各厂商行为不同，且与系统调度器对抗。否决。
- **只用 api_level 判断 ADPF 可用**：OEM 裁剪会误判。否决（用 dlsym 探测）。
- **只上报 CPU**：漏掉 GPU bound 场景（手游常见）。否决，仅作为降级路径。
- **每帧读刷新率**：没有对应 NDK API，且每帧跨进程查询太贵。否决（用回调）。

## 验证方式

- 每帧日志：target / actual / 帧间隔，统计 p50/p95/p99。
- 降级测试：在 API 29/30/32 模拟器与 API 33+ 真机上各跑一次，断言 `has_adpf` 与日志一致，动画节奏不劣化。
- 刷新率切换测试：手动切系统刷新率（60↔120），断言 target 与 `setFrameRate` 都跟随，且掉帧计数不误报。
- 对比基线：开/关 ADPF 在同一场景下的 p95 帧时间差异，写进性能基线文档。
