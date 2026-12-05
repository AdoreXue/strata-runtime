# 模块边界

依赖单向向下，上层不知道下层实现。当前状态：全部为**设计**，尚未实现。

## 分层

```
L3  host (Kotlin)      Surface / 生命周期 / 输入转发 / 插件路径
L2  libstrata.so       Rust 外层（JNI + 插件加载 + 协商 + panic 防火墙）
                       C++ 核心（静态链入）
L1  plugins (.so)      gl-gles32 / glfw-android / openal-oboe / kopper-zink
L0  平台               EGL / GLES / Vulkan / Oboe / ADPF / JNI Invocation
```

## L3 宿主职责（封闭清单）

提供 Surface；转发 Activity 生命周期；把 MotionEvent/KeyEvent 单向推入 native；读取插件 APK 的 nativeLibraryDir 与签名哈希；调用一次启动入口；响应核心发来的 *_request 回调（如申请权限、输入法弹出）。

宿主**不得**：拼 JVM 参数、决定帧率、持有 EGL、参与插件加载决策、在帧内被回调。

## L2 核心模块

| 模块 | 职责 | 明确不做 |
|---|---|---|
| lifecycle | 插件清单解析、DAG 排序、ABI 协商、加载/卸载 | 不解释插件语义 |
| caps | 启动探测、能力快照、查询路由、降级日志 | 不做每帧判断 |
| gfx | EGL/Surface 所有权、帧循环、present 队列、ADPF 上报 | 不实现具体 GL |
| jvm | 引导 JVM、classpath、guest 线程创建与 attach | 不管游戏逻辑 |
| input | 事件环、GLFW 事件合成、派发 | 不做 UI 布局 |
| audio | Oboe 流、混音器、时钟同步 | 不解析音频格式 |
| mem | 帧 arena、事件环、句柄表、块池 | 不接管 guest 的分配 |
| abi | 公开 C 头、版本常量、错误码 | —— |
| diag | 日志、计数器、trace dump | 不做上报 |

## 一帧的时序

1. input 线程从事件环取事件，合成 GLFW 事件，写入 guest 可见的队列（native 回调，不跨 Java）。
2. guest-render 被唤醒：核心帧开始，记录 target 帧时间与上一帧实际耗时（ADPF reportActual）。
3. guest 调 glfwSwapBuffers() → 兼容层转成 stratum_gfx_present_request()。
4. 核心帧尾：present sink 呈现（唯一呈现点，EGL sink 下即 eglSwapBuffers）、ADPF 上报、帧计时、arena 双缓冲翻转与重置、掉帧判定。
5. 若 Surface 失效（前后台切换）：未完成的 present 直接丢弃并按帧号对齐，不排队。

## 边界纪律（可检查）

1. 插件 ABI 纯 C，只有 stratum_plugin_query 一个导出符号。
2. 跨边界对象全是 u64 句柄，悬垂返回 STRATUM_E_STALE_HANDLE。
3. 插件拿不到 eglSwapBuffers / ANativeWindow_*，导入即拒载。
4. 渲染帧内的 JNI 调用计数必须为 0（debug 断言 / release 指标）。
5. 插件之间不得互相 dlsym；跨插件只经核心函数表。
