# ADR-0003 呈现所有权归核心（present sink 抽象）

- 状态：已接受
- 日期：2026-12-05
- 修订：2026-12-05 第二版，抽出 present sink 抽象（对应技术栈评审 B-3）

## 背景

插件各自渲染时最容易被破坏的契约就是「谁负责呈现」。一旦插件自己拿 ANativeWindow 或自己 eglSwapBuffers，就会出现双重 swap、帧率失控、分辨率切换撕裂，以及 ADPF 上报点错位。

第一版把呈现写死为「eglSwapBuffers」。这在路径 A 上没问题，但路径 B（Vulkan 后端）一旦进来，唯一呈现点就不是 eglSwapBuffers 而是 vkQueuePresentKHR，硬编码会把这条 ADR 弄成假的。

## 决策

### 1. 核心持有一个 present sink，它是唯一的呈现所有者

present sink 是核心内部的抽象（**不是**插件 ABI），负责「拿到可呈现的帧并交给系统」。每帧的 epilogue 只调它一次。

```c
// 核心内部契约，随 libstrata.so 一起编译，不导出给插件
#define STRATUM_SINK_ABI 1

typedef struct stratum_present_sink_v1 {
    uint32_t size;      // = sizeof(stratum_present_sink_v1)，用于版本协商
    uint32_t kind;      // STRATUM_SINK_EGL / STRATUM_SINK_VK

    // 窗口尺寸变化；0 表示失败，核心据此决定是否重建上下文
    int32_t (*resize)(void* self, uint32_t width, uint32_t height);

    // 帧开始：EGL sink 是空操作；VK sink 在此 acquire 下一张 swapchain image
    int32_t (*acquire)(void* self, uint64_t frame_id);

    // 帧结束：唯一的呈现点。EGL sink = eglSwapBuffers；VK sink = vkQueuePresentKHR
    int32_t (*present)(void* self, uint64_t frame_id);

    // 后端自报的刷新率（Hz），0 表示未知
    int32_t (*query_refresh_hz)(void* self, float* out_hz);

    void    (*destroy)(void* self);
} stratum_present_sink_v1;
```

两个实现：

| sink | 用途 | 呈现调用 | 说明 |
|---|---|---|---|
| STRATUM_SINK_EGL | 路径 A；路径 B 走 Kopper 时也是它 | eglSwapBuffers | Kopper 把 GL 跑在 Vulkan 上，但对外仍是 EGL 呈现入口，所以 sink 类型不该跟着驱动后端走 |
| STRATUM_SINK_VK | 未来直连 Vulkan 的 presenter | vkQueuePresentKHR | 需要自建 swapchain 与 image 生命周期 |

**关键区分：sink 是呈现机制，不是驱动后端。** 驱动是 GLES 还是 Kopper+zink，与 sink 是 EGL 还是 VK 正交。

### 2. 插件只能请求呈现，不能呈现

```c
// 插件 ABI（见 ADR-0004）。返回 0 表示请求已记录；同一帧内重复请求合并为一次
int32_t stratum_gfx_present_request(uint64_t frame_id, uint32_t flags);

#define STRATUM_PRESENT_DEFAULT        0u
#define STRATUM_PRESENT_ALLOW_SKIP     1u << 0  // 核心可丢弃此帧（用于过载降帧）
```

真正的 present 发生在核心帧循环的 epilogue，同一处按固定顺序做四件事：

1. `sink->present(frame_id)`
2. ADPF `reportActualWorkDuration`（见 ADR-0007，上报点必须与呈现点同帧配对）
3. 帧计时统计、掉帧/降帧判定
4. 触发下一帧的 frame id 递增

### 3. 资源所有权

核心独占：EGLDisplay、EGLConfig、EGLContext、EGLSurface、ANativeWindow 的引用计数；VK sink 下额外独占 VkInstance / VkSurfaceKHR / VkSwapchainKHR 与 image 生命周期。

插件**拿不到**以下符号（保留符号集按当前 sink 参数化，审计实现见 ADR-0013）：

- 恒禁止：`ANativeWindow_fromSurface`、`ANativeWindow_acquire`、`ANativeWindow_setBuffersGeometry`
- EGL sink 下禁止：`eglSwapBuffers`、`eglSwapBuffersWithDamageKHR`、`eglCreateWindowSurface`、`eglDestroySurface`
- VK sink 下禁止：`vkQueuePresentKHR`、`vkAcquireNextImageKHR`、`vkCreateAndroidSurfaceKHR`

只读查询允许：`eglGetCurrentContext`、`eglGetCurrentSurface`、`eglQuerySurface`——渲染层需要知道自己画到哪个 surface。

### 4. GLFW 兼容层

guest 调 `glfwSwapBuffers()` 时，兼容层翻译成 `stratum_gfx_present_request`，不直接 swap。MC 自己的循环照常，呈现权仍在核心（见 ADR-0009 的 libglfw 一节）。

### 5. 窗口变化

Surface 尺寸变化由宿主通知核心（`stratum_runtime_set_surface_size` 或 SurfaceHolder 回调），核心调 `sink->resize`，再通过事件环（ADR-0008）向插件派发 `STRATUM_EVENT_RESIZE`。插件不许轮询 ANativeWindow。

## 后果

- 正面：帧率上限、动态分辨率、丢帧策略、ADPF 上报全在一处实现，插件无感，且换后端不改契约。
- 正面：Surface 被系统回收/重建时，插件不持有任何窗口资源，不需要回收协议。
- 负面：VK sink 要自己处理 swapchain 重建（out-of-date / suboptimal / 尺寸变更 / 前后台切换），逻辑量比 EGL 大一个量级。M0 不实现。
- 负面：插件不能自己控制 vsync 间隔；需要「不限帧」时必须走核心策略 API。
- 负面：Kopper 下「EGL 呈现、Vulkan 驱动」容易让人误判 sink 类型，必须靠 `kind` 字段而不是猜。

## 替代方案与被否原因

- **把 eglSwapBuffers 写死成唯一呈现点**：路径 B 直接破约，且未来任何 Vulkan presenter 都得改契约。否决（这是第一版的问题）。
- **插件自己 swap，核心只做统计**：无法统一限帧，ADPF 上报点也无法保证。否决。
- **核心提供离屏 FBO，渲染完拷贝到窗口**：4K 下多一次全屏拷贝 3~5ms。否决（动态分辨率可按需采用）。
- **sink 做成插件 ABI 的一部分**：呈现是核心独占职责，暴露出去等于允许插件换掉呈现路径。否决。

## 验证方式

- 计数器断言：每帧 `present_request` 次数 == `sink->present` 次数，否则报错（防漏 swap / 双 swap）。
- 符号审计测试：造一个导入 `eglSwapBuffers` 的坏插件，断言被拒载并给出违反的契约名；VK sink 下换成导入 `vkQueuePresentKHR` 的坏插件，同样断言。
- 尺寸压力测试：连续 30 次 resize（含 0 尺寸、超大尺寸），断言无泄漏、无撕裂、sink 重建次数 == 预期。
- M0 现状：`core/src/presenter.cpp` 的 `presenter_present` 就是 EGL sink 的首个实现（尚未抽成 vtable），后续按本 ADR 拆分。
