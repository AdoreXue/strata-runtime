# ADR-0013 插件加载与安全校验

- 状态：已接受
- 日期：2026-12-05

## 背景

插件是第三方代码，必须能装、能升级、能卸载，同时不能成为任意代码执行的入口，也不能破坏「呈现所有权」等核心契约。

## 决策

插件形态：**独立 APK**，内含 arm64-v8a 的 .so 与一份声明式 manifest（JSON，放 assets 或 META-INF）。

加载流程（全部在核心侧，宿主只提供路径字符串）：
1. 宿主用 PackageManager 拿到插件包的 nativeLibraryDir 与签名证书哈希，交给核心。
2. 核心校验：路径 realpath 后必须位于 /data/app/ 下且等于该包的 nativeLibraryDir；文件存在；ABI 匹配；sha256 与 manifest 一致；签名哈希与 manifest 一致（debug 构建可放宽）。
3. dlopen(RTLD_NOW | RTLD_LOCAL)，只允许绝对路径，**禁止**从数据目录加载。
4. 符号审计：dl_iterate_phdr 读插件动态符号表，若导入 eglSwapBuffers / eglCreateWindowSurface / ANativeWindow_fromSurface / ANativeWindow_acquire 等被核心独占的符号，拒载并给出违反的契约名。
5. 调 stratum_plugin_query 协商 ABI，校验 manifest 的 required 能力，失败给出明确原因。
6. 按依赖 DAG 拓扑排序加载，检测环与版本冲突。

## 后果

- 正面：插件被卸载/升级时，核心只需重新登记哈希，不重启进程。
- 正面：越权行为在加载期就被拦下，而不是运行时随机崩。
- 负面：每次插件更新都要重算哈希（宿主侧做，成本可忽略）。
- 负面：RTLD_LOCAL 下插件之间不能互相解析符号——这正是我们要的，但需要给插件提供「经核心转发」的调用方式。

## 替代方案与被否原因

- **插件是 zip/dir 形态**：无法从 nativeLibraryDir 加载，违反平台约束。否决。
- **插件与核心同进程但用 seccomp 隔离**：Android 上不可用。否决。

## 验证方式

- 恶意插件用例集：导入 eglSwapBuffers、哈希不符、ABI 不符、依赖成环、缺 required 能力，五种都必须拒载且进程存活。
