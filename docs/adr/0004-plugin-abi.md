# ADR-0004 插件 ABI：纯 C 函数表 + 三级版本

- 状态：已接受
- 日期：2026-12-05

## 背景

插件是独立 APK 提供的 .so，可能由第三方用 C、C++、Rust、Zig 写。ABI 一旦不稳定，插件生态就无法存在；而想一次定死又不可能。

## 决策

**唯一导出符号**：

```c
int32_t stratum_plugin_query(uint32_t host_abi, stratum_plugin_desc* out);
```

- 调用方先把 out->size 填成本结构体大小，被调方按 min(size, 自身已知大小) 写回，实现结构体扩展的双向兼容。
- host_abi 由核心传入，插件返回自身所需的最小 host ABI。

**函数表而非逐符号 dlsym**：插件拿到一张 const 函数表（渲染、能力查询、日志、内存、事件订阅），核心拿到插件的一张函数表（init/frame/event/shutdown）。表内每个槽位新增只能追加到尾部，删除只能标记 deprecated 并保留空位。

**三级版本**：
- major：不兼容。核心拒载，错误码 STRATUM_E_ABI_MAJOR。
- minor：纯追加（新槽位、新能力 id）。核心接受，插件按自己的 minor 使用，低版本槽位读作 NULL。
- patch：语义修正，不改变结构。

核心需同时兼容当前 minor 与前一个 minor。

**线程与 GL 上下文契约**：

- `init` / `shutdown` 在调用 `stratum_plugin_attach` / `stratum_plugin_detach` 的线程上执行，**此时没有 EGL 上下文 current**。
- `draw_frame` 在核心的帧线程上执行，**核心已为该线程 `eglMakeCurrent`**。
- 因此 GL 对象只能在 `draw_frame` 里创建、使用、销毁；插件应在首帧惰性建 GPU 资源。在 `init` 里调 GL 是进程级崩溃，核心无法捕获（M2 真机实测：样例插件在 init 里编译着色器 → 点 LOAD SAMPLE PLUGIN 整个进程消失）。

## 后果

- 正面：一次 dlopen + 一次 query，之后全是直接函数指针调用，热路径零查找。
- 正面：结构体 size 协商使「老插件跑新核心」「新插件跑老核心」都可预期降级。
- 负面：函数表一旦发布就近乎永久，前期必须留足保留槽（预留 32 个 uintptr_t）。
- 负面：不能靠 C++ 虚表/异常，插件必须自行处理错误码。

## 替代方案与被否原因

- **逐函数 dlsym**：启动慢、命名空间污染、无法版本协商。否决。
- **C++ 抽象基类**：跨编译器 ABI 不稳（libc++ 版本、RTTI、异常），NDK 各版本之间都可能炸。否决。
- **Binder/AIDL 跨进程**：隔离好但每帧调用延迟不可接受。否决。

## 验证方式

- ABI 一致性测试插件：以「旧 size / 旧 minor」构造 desc 调新核心，断言不崩且返回值正确。
- 用不同编译器（clang、rustc、gcc）各编一份最小插件，全部能被核心加载。
