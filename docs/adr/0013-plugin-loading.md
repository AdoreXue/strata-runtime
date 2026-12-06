# ADR-0013 插件加载与安全校验

- 状态：已接受
- 日期：2026-12-05
- 修订：2026-12-05 第二版，保留符号集按 present sink 参数化（对应技术栈评审 B-3），补审计实现细节
- 修订：2026-12-05 第三版，M1 实现期实测推翻参数化，改为单张无条件禁止表（见第 4 节）

## 背景

插件是第三方代码，必须能装、能升级、能卸载，同时不能成为任意代码执行的入口，也不能破坏「呈现所有权」等核心契约。

## 决策

### 1. 形态与清单

插件是**独立 APK**，内含 arm64-v8a 的 `.so` 与一份声明式 manifest（JSON，放 assets）。manifest 字段（版本化，未知字段必须忽略）：

```json
{
  "schema_version": 1,
  "id": "top.next.strata.gl",
  "name": "Direct GL",
  "version": { "major": 1, "minor": 0, "patch": 0 },
  "abi": { "major": 1, "minor": 0 },
  "kind": "graphics",
  "libraries": [ { "path": "libGL.so", "sha256": "…" } ],
  "capabilities": {
    "required": ["gl.es3.2", "present.egl"],
    "optional": ["gl.ext.timer_query", "vulkan.1.2"]
  },
  "depends": [],
  "sink": "egl"
}
```

- `sink` 只用于加载期校验「核心当前的 sink 能否服务这个插件」，**不再**影响保留符号集（见第 4 节修订）。
- `capabilities.required` 缺任意一条即拒载（**不是**降级——required 是硬承诺）；`optional` 缺了不拒载，运行期查询返回安全值（ADR-0006）。

### 2. 加载流程（全部在核心侧，宿主只提供路径字符串）

1. 宿主用 PackageManager 拿到插件包的 `nativeLibraryDir` 与签名证书哈希，交给核心。
2. 核心校验：路径 realpath 后必须位于 `/data/app/` 下且等于该包的 nativeLibraryDir；文件存在；ABI 匹配；sha256 与 manifest 一致；签名哈希与 manifest 一致（debug 构建可放宽）。
3. `dlopen(RTLD_NOW | RTLD_LOCAL)`：先按绝对路径打开（`extractNativeLibs` 打开时的解压布局）；绝对路径不存在时**回退到裸 soname**（如 `libstratum_sample_triangle.so`），因为 `extractNativeLibs=false` 时插件的 .so 只存在于 APK 内、由 app linker namespace 直接从 APK 映射，`nativeLibraryDir` 里并没有这个文件（与 JVM 的 `jvm_locate_bare` 同一套规则，ADR-0012 §1）。仍然**禁止**从数据目录加载：回退只允许 APK jniLibs 的 soname。
4. 符号审计（第 4 节）。
5. 调 `stratum_plugin_query` 协商 ABI（ADR-0004 的 size + major/minor/patch 三级协商），失败给出明确原因。
6. 按依赖 DAG 拓扑排序加载，检测环与版本冲突。

### 3. 为什么必须 RTLD_LOCAL

插件之间不直接解析对方符号（纪律③）。`RTLD_LOCAL` 让插件只能看见 libc 与核心显式提供的符号；跨插件调用必须走核心的版本化函数表。副作用是插件也不能通过 `dlsym(RTLD_DEFAULT, …)` 摸到别人的东西——这正是我们要的。

### 4. 符号审计：一张无条件禁止的保留集

审计目标是「导入（UND）符号」而不是「导出符号」：插件如果 `extern` 声明并调用 `eglSwapBuffers`，它在自己的 `.dynsym` 里就是一条 UND 记录。

**⚠ 修订（2026-12-05，M1 实现期）**：第二版把保留集按 `sink` 参数化，实现时立刻暴露了漏洞——插件声明 `sink: "any"` 时任何一张 sink 专属表都不生效，一个带着 `eglSwapBuffers` 导入的恶意插件顺利加载（宿主测试 `bad_plugin` 用例实际命中）。根因是**抢占呈现权与用哪种 sink 无关**：`any` 的意思是「两种 sink 都能跑」，约束应当更严而不是更松。故保留集统一为一张无条件禁止表。

**无条件禁止（任何 sink，共 18 项）**

窗口所有权：
- `ANativeWindow_fromSurface`、`ANativeWindow_acquire`、`ANativeWindow_release`、`ANativeWindow_setBuffersGeometry`

核心生命周期：
- `stratum_runtime_shutdown`、`stratum_presenter_create`、`stratum_presenter_present`、`stratum_presenter_destroy`

EGL 呈现与 Surface 所有权：
- `eglSwapBuffers`、`eglSwapBuffersWithDamageKHR`
- `eglCreateWindowSurface`、`eglDestroySurface`、`eglCreatePlatformWindowSurface`、`eglCreatePlatformWindowSurfaceEXT`

Vulkan 呈现与 Surface 所有权（路径 B）：
- `vkQueuePresentKHR`、`vkAcquireNextImageKHR`
- `vkCreateAndroidSurfaceKHR`、`vkDestroySurfaceKHR`

**允许（只读查询）**：`eglGetCurrentContext`、`eglGetCurrentSurface`、`eglQuerySurface`、`glGetError` 之类的只读状态查询——渲染层需要知道自己画在哪个 target 上。

**实现方式**：`dl_iterate_phdr` 找到该插件对象的 `PT_DYNAMIC`，解析 `DT_SYMTAB` / `DT_STRTAB` / `DT_GNU_HASH`（或 `DT_HASH`）拿到符号数量，遍历 `st_shndx == SHN_UNDEF` 的项，把 `st_name` 解析出的名字与保留集求交集。**注意只读 `.dynsym`**，`.symtab` 在 strip 后的产物里通常不存在。

命中即拒载，错误信息必须点明违反了哪条契约，例如：
`plugin 'top.next.strata.gl' rejected: imports eglSwapBuffers (violates ADR-0003 present ownership; use stratum_gfx_present_request)`

### 5. 审计的已知盲区（写清楚，不假装严密）

- `dlsym(handle_from_dlopen_of_libEGL, "eglSwapBuffers")` 这类动态查找绕得过静态审计；
- 自带的同名库（插件包内再塞一份 `libEGL.so`）也可能拿到 swap 能力；
- 因此审计是「提高门槛 + 明确契约」，不是沙箱。真正的隔离要靠：插件必须签名、来源可追溯、以及呈现路径本身不在插件手里。

## 后果

- 正面：插件被卸载/升级时，核心只需重新登记哈希，不重启进程。
- 正面：越权在加载期就被拦下，而不是运行时随机崩。
- 正面：保留集与 sink 解耦，路径 B 进来后不需要再改这一篇，也不会再出现「声明 any 就绕开检查」的漏洞。
- 负面：每次插件更新都要重算哈希（宿主侧做，成本可忽略）。
- 负面：`RTLD_LOCAL` 下插件不能互通，跨插件调用要核心转发，多一层间接。
- 负面：审计盲区无法消除（第 5 节）。

## 替代方案与被否原因

- **插件是 zip/dir 形态**：无法从 nativeLibraryDir 加载，撞 W^X。否决。
- **插件与核心同进程但用 seccomp 隔离**：Android 上不可用。否决。
- **只信任签名不做符号审计**：签名只能证明来源，证明不了行为。否决。
- **把保留符号集写死一份**：曾以「路径 B 一进来就得改代码」为由否决，改为按 sink 参数化；M1 实测证明参数化会漏掉 `sink: "any"`，且违反呈现契约与 sink 类型无关，故回到单张无条件禁止表。

## 验证方式

- **恶意插件用例集**（每种都必须拒载且进程存活）：导入 `eglSwapBuffers`、导入 `vkQueuePresentKHR`（sink=vk 场景）、哈希不符、ABI 不符、依赖成环、缺 required 能力。
- **反向用例**：一个只导入 `eglGetCurrentContext` 的合法插件必须能加载（防止审计过严把正常插件也拦了）。
- **错误信息断言**：拒载日志里必须出现违反的契约名与建议 API，不能只有「加载失败」。
