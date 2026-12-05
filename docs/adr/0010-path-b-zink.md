# ADR-0010 图形路径 B：Kopper + zink + Turnip

- 状态：已接受（门禁式）
- 日期：2026-12-05
- 修订：2026-12-05 第二版，补 Vulkan 加载路径与权限现实（对应技术栈评审 B-4），能力声明保守化

## 背景

部分模组（如 Voxy）需要桌面 GL 4.6 与 compute。GLES 3.2 无论怎么翻译都到不了 4.6 的完整语义。

路径 B 用 Mesa fork（启 **Kopper**：EGL 直接跑在 Vulkan 上）+ **zink**（GL→Vulkan）+ **Turnip**（Adreno 的 Vulkan ICD）。

## 决策

### 1. 只作为可选插件，默认关闭

- 通过 manifest 声明 required 能力，由核心按优先级选择；两条路径对使用者透明，隐藏的切换不需要重编核心。
- 不满足条件时**自动回落**到路径 A，写一条带原因码的日志，不弹错、不崩。
- 插件形态、加载与审计完全遵守 ADR-0004 / ADR-0013（独立 APK、nativeLibraryDir、符号审计）。

### 2. 能力声明保守化：只声明 Vulkan 1.1 / 1.2

**不声明 1.3。** Turnip 对 1.3 的支持取决于 Mesa 版本与具体 Adreno 世代，不是所有设备都稳定；manifest 承诺驱动兑现不了的能力，等于把「优雅降级」变成「静默崩溃」。

- manifest 里 `vulkan.maxApiVersion` 写 **1.2**（保守），实际能力运行时从 `vkGetPhysicalDeviceProperties` 读到什么就报什么，两处不一致时以运行时为准、以 manifest 为下限。
- 需要的扩展逐条列出并逐条校验：`VK_KHR_swapchain`、`VK_KHR_maintenance1..3`、`VK_EXT_descriptor_indexing`、`VK_KHR_create_renderpass2` 等 zink 实际用到的集合；缺任何一条即回落。
- 声明 `VK_API_VERSION_1_1` 作为最低门槛（Android 10 起系统要求支持 1.1）。

### 3. Vulkan 加载路径：系统 loader 不认外部 ICD

这是路径 B 最容易踩空的地方：**系统 `libvulkan.so` 的 ICD 搜索路径由 /vendor/etc/vulkan/icd.d 与系统属性决定，应用塞进去的 Turnip 它看不见**（且 SELinux 也不允许应用改这些路径）。

两种可行做法，默认选 (a)：

- **(a) 自带 loader**：插件包内带 Mesa 的 loader（`libvulkan.so`），通过环境变量指向自带 ICD 后再 `dlopen`：
  - `VK_DRIVER_FILES`（loader ≥ 1.3.207 的新名）或 `VK_ICD_FILENAMES`（旧名，已弃用）指向 `<nativeLibraryDir>/vulkan/icd.d/turnip.json`；
  - 必须**先**设环境变量再加载 loader，且只影响本进程；
  - 走这条路的代价是体积（loader + Mesa + Turnip 共 30~60MB）与「两套 Vulkan 同时存在」的调试复杂度。
- **(b) 直接吃 ICD**：不开 loader，`dlopen` Turnip 的 `libvulkan_freedreno.so`，取 `vk_icdGetInstanceProcAddr` 手工装配 instance/device。
  - 优点：不依赖 loader 行为，体积最小；
  - 缺点：所有 `VK_KHR_*` 扩展的链式加载要自己拼，层（validation）不能挂。**只作为最小化备选**，不作为默认。

### 4. 权限现实：Turnip 需要 /dev/kgsl-3d0

Turnip 直接对接 Adreno 的内核驱动 kgsl，需要能打开 `/dev/kgsl-3d0`。零售设备上这个节点通常**不对普通应用开放**（SELinux 标签 + 设备节点权限），因此：

- 门禁里加一条实测：`open("/dev/kgsl-3d0", O_RDWR)` 失败即判「不支持」，原因码 `STRATUM_GATE_NO_KGSL`；
- 这意味着**未 root 的 Adreno 机型大概率走不到路径 B**。这是现实约束，不是实现缺陷，必须写在用户可见的能力报告里，而不是让用户以为是 bug；
- 不提供任何绕过 SELinux 的手段（不搞 magisk 模块、不引导 root）。

### 5. 呈现：Kopper 下 sink 仍是 EGL

Kopper 把 EGL 实现架在 Vulkan 上，但对外仍然是 `eglSwapBuffers`，所以 present sink 类型是 `STRATUM_SINK_EGL`（见 ADR-0003 的「sink 是呈现机制，不是驱动后端」）。只有将来做纯 Vulkan presenter 时才引入 `STRATUM_SINK_VK`。

### 6. 门禁清单（任一失败即回落，附原因码）

| 检查 | 失败原因码 |
|---|---|
| Android API ≥ 29 且设备报告支持 Vulkan | STRATUM_GATE_NO_VULKAN |
| 能加载到自带 loader（或备选：能 dlopen 到 ICD） | STRATUM_GATE_NO_LOADER |
| ICD 枚举到物理设备 | STRATUM_GATE_NO_DEVICE |
| GPU vendor == 0x5143（Qualcomm） | STRATUM_GATE_WRONG_VENDOR |
| `/dev/kgsl-3d0` 可打开 | STRATUM_GATE_NO_KGSL |
| 驱动版本不在黑名单 | STRATUM_GATE_BLACKLISTED |
| 扩展集完整、Vulkan ≥ 1.1 | STRATUM_GATE_MISSING_EXT |
| manifest required 能力满足 | STRATUM_GATE_CAP_MISMATCH |

**不写死机型名。** 判断依据只有运行时探测到的 vendor / driverVersion / 扩展集，黑名单按 driverVersion 区间维护，不按「某某手机型号」。

## 后果

- 正面：高阶能力与默认路径解耦，普通用户不受影响。
- 正面：能力声明保守 + 门禁细化，用户看到的是「为什么不支持」而不是闪退。
- 负面：体积大（Mesa + Turnip 30~60MB），编译链复杂（meson + Android 交叉编译 + 自建 loader）。
- 负面：不同 Adreno 世代 bug 多（尤其 a6xx 早期），必须有黑名单与快速回落。
- 负面：未 root 设备上大概率不可用（第 4 节），路径 B 的实际覆盖面远小于宣传面。
- 负面：许可为 MIT + 部分 LGPL，动态链接分发需保留替换权（提供 .so 与源码链接）。

## 替代方案与被否原因

- **把 zink 做成默认路径**：兼容性与性能都不稳定。否决。
- **依赖系统 loader 自动发现 Turnip**：做不到，系统 loader 不读应用目录。否决（这是第一版没写清的地方）。
- **自己写 GL 4.6 翻译层**：工作量与正确性都不可行。否决。

## 验证方式

- **门禁测试（可离线做）**：伪造 ICD 缺失 / vendor 不符 / kgsl 打不开 / 黑名单命中 / 扩展缺失五种情况，断言自动回落且日志含对应原因码。
- **loader 测试**：打印实际使用的 loader 路径与 ICD 路径，断言是插件包内的，而不是 `/system/lib64/libvulkan.so`。
- **版本一致性**：manifest 声明的 1.2 与运行时 `vkGetPhysicalDeviceProperties.apiVersion` 对比，断言不越界。
- **真机**：Adreno 机型（能 root 的）上跑 Voxy 场景，对比路径 A 的渲染正确性与帧时间；未 root 机型上断言得到 STRATUM_GATE_NO_KGSL 而不是崩溃。
