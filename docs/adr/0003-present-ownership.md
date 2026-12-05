# ADR-0003 呈现所有权归核心

- 状态：已接受
- 日期：2026-12-05

## 背景

插件各自渲染时最容易被破坏的契约就是「谁负责呈现」。一旦插件自己拿 ANativeWindow 或自己 eglSwapBuffers，就会出现双重 swap、帧率失控、分辨率切换撕裂，以及 ADPF 上报点错位。

## 决策

核心独占：EGLDisplay、EGLConfig、EGLContext、EGLSurface、ANativeWindow 的引用计数，以及**唯一的 eglSwapBuffers 调用点**。

插件只能通过函数表请求呈现：

```c
// 返回 0 表示请求已记录；同一帧内重复请求合并为一次
int32_t stratum_gfx_present_request(uint64_t frame_id, uint32_t flags);
```

真正的 swap 发生在核心帧循环的尾部（epilogue），同一处做三件事：
1. eglSwapBuffers；
2. ADPF reportActual（CPU 与 GPU 耗时）；
3. 帧计时统计与降帧/掉帧判定。

对 GLFW 兼容层：guest 调 glfwSwapBuffers() 时，兼容层把它翻译成 present_request，不直接 swap。这样 MC 自己的循环照常，呈现权仍在核心。

插件**拿不到**以下符号：eglSwapBuffers、eglCreateWindowSurface、ANativeWindow_fromSurface、ANativeWindow_acquire。核心在加载插件后用 dl_iterate_phdr 读其动态符号表，若发现上述导入则拒绝加载（见 ADR-0013）。

## 后果

- 正面：帧率上限、动态分辨率、丢帧策略、ADPF 上报全在一处实现，插件无感。
- 正面：Surface 被系统回收/重建时，插件不持有任何窗口资源，不需要回收协议。
- 负面：插件不能自己控制 vsync 间隔；需要「不限帧」之类行为时必须走核心的策略 API 而不是自己 swap。
- 负面：多窗口/多 Surface 场景要核心多实例化上下文，复杂度上移。

## 替代方案与被否原因

- **插件自己 swap，核心只做统计**：实现简单，但无法统一限帧，也无法保证 ADPF 上报点正确。否决。
- **核心提供离屏 FBO，插件渲染完核心拷贝到窗口**：多一次全屏拷贝（4K 下 3~5ms），不可接受。否决（但动态分辨率可按需采用）。

## 验证方式

- 符号审计测试：造一个故意导入 eglSwapBuffers 的坏插件，断言被拒载并给出错误码。
- 计数器：每帧 present_request 次数与 eglSwapBuffers 次数必须相等，否则报错（防止漏 swap 或双 swap）。
