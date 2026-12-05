# ADR-0007 线程模型与 ADPF 调度

- 状态：已接受
- 日期：2026-12-05

## 背景

帧时间由最慢的线程决定。渲染提交、输入采样、主线程逻辑如果各自被系统随便调度，抖动会直接变成卡顿。Android 提供 ADPF（Performance Hint API）让应用把「目标帧时间」和「实际耗时」告诉系统，由系统决定升频，而不是我们手动绑核。

## 决策

**线程清单**：

| 线程 | 归属 | 职责 |
|---|---|---|
| core-ctl | 核心 | 生命周期、插件加载、caps 探测、JVM 引导 |
| guest-main | 核心创建、guest 使用 | MC 主逻辑（跑 net.minecraft.client.main.Main） |
| guest-render | 核心创建、guest 使用 | 渲染线程，持有 EGL context 的 current 绑定 |
| input | 核心 | 从事件环取出、合成、派发给 guest |
| audio | Oboe 回调线程 | 混音，禁止阻塞、禁止分配、禁止加锁 |
| io | guest 自建 | 网络与磁盘 |

guest 线程**必须**由核心创建：只有核心知道何时 attach 到 JVM、何时设置 EGL current、何时把线程加入 hint session。

**ADPF**：PerformanceHintManager 建一个 session，把 guest-render 与 input 加入同一 session（同一帧的输入延迟会影响出帧）。每帧：
- 帧开始：reportActualCpuDuration(上一帧 CPU 耗时) + reportActualGpuDuration(若 GPU 时间戳可用)
- 目标帧时间：由核心策略给出（默认 16.67ms / 8.33ms，跟随显示刷新率）

**API 门禁**：PerformanceHintManager 需要 API 31。minSdk 29 时，29/30 走降级路径——固定帧节奏 + 不绑核，日志记录一行「ADPF 不可用」。

**不绑核**：禁止 sched_setaffinity。唯一允许的线程优先级操作是 audio 线程（对应 Android 的 URGENT_AUDIO 优先级），其余交给系统。

## 后果

- 正面：升频由系统按真实需求决定，热的时候不会因为「不知道要干嘛」而降频。
- 正面：帧时间分解（CPU/GPU/等待）直接来自同一处，可出可视化 trace。
- 负面：ADPF 需要真实的时间戳来源，CPU 用 CLOCK_THREAD_CPUTIME_ID，GPU 需要 GL_EXT_disjoint_timer_query 或帧完成回调，两者都不可用时只能上报 CPU。
- 负面：多线程同 session 的语义依赖 OEM 实现质量，需要在机型上实测。

## 替代方案与被否原因

- **手动绑核 + 手动调频**：需要 root，且各厂商行为不同。否决。
- **只上报 CPU**：实现简单但漏掉 GPU bound 场景（手游常见）。否决，作为降级路径保留。

## 验证方式

- 每帧日志：target / actual.cpu / actual.gpu / 帧间隔，统计 p50/p95/p99。
- 对比测试：开/关 ADPF 在同一场景下的 p95 帧时间差异（写进性能基线文档）。
