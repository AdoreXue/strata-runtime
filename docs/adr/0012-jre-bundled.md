# ADR-0012 JRE 随 APK 分发与加载

- 状态：已接受
- 日期：2026-12-05
- 修订：2026-12-05 第二版，补 JNI Invocation 前提、路径注入清单、页大小要求（对应技术栈评审 B-6 与事实修正 2）

## 背景

JRE 必须随包提供（离线可用）。而 Android 10+ 对 targetSdk ≥29 的应用禁止从可写目录执行/dlopen 代码（W^X），这与「把 JRE 解压到数据目录再启动」的传统做法直接冲突。

## 决策

### 1. 分层放置

- **native 部分进 jniLibs**：`libjvm.so`、`libjava.so`、`libverify.so`、`libnet.so`、`libnio.so`、`libzip.so` 等保持**原名**直接放进 `jniLibs/arm64-v8a/`，由系统安装/映射到 nativeLibraryDir 语境内。
  - 保留原名是因为 libjvm 的 `DT_NEEDED` 依赖 libjava/libverify 等同名库，改名就要 patchelf 改整条 SONAME 链，收益不抵成本。
  - 只放运行时真正需要的库，裁剪调试库与不需要的 provider。
- **数据部分进 assets**：`lib/modules`、`lib/*.jar`、`conf/`、`release` 打包为 `assets/jre/…`，首次启动解压到 `files/jre/`，校验 sha256 后再用。
- **版本**：首版 JDK 17（MC 1.20.1）；JDK 21 作为第二个 assets 目录并存，按目标版本选。

### 2. JNI Invocation 的前提：必须来自我们自己的 libjvm.so

**不能**从系统拿 `JNI_CreateJavaVM`（`libandroid_runtime.so` 里那份是给系统进程用的，应用层调用必失败）。正确做法：

```c
void* jvm = dlopen("libjvm.so", RTLD_NOW | RTLD_LOCAL);     // 裸名，不是绝对路径，见第 3 节
auto create = (jint (*)(JavaVM**, void**, void*))dlsym(jvm, "JNI_CreateJavaVM");
```

因此必须自带一个**为 bionic 打过补丁的 aarch64 OpenJDK 构建**（Pojav 的 openjdk-build-multiarch 路线）。这是本项目最大的单项工程量，不是「拿个 Linux aarch64 JDK 塞进去」就能跑：

- bionic 没有 glibc 的 `pthread_setname_np` 同名签名、`backtrace` 实现不同、`/proc` 布局细节差异；
- HotSpot 的 signal handler 与 ART 的 handler 会抢 `SIGSEGV` / `SIGBUS`；
- `libjvm` 依赖的 `libstdc++` 必须静态链接或自带。

### 3. 加载路径：裸名 dlopen，不预设绝对路径

本项目 `extractNativeLibs=false`（见下），此时 nativeLibraryDir 目录是空的，`dlopen("/data/app/…/lib/arm64/libjvm.so")` 会失败。两个方向：

- **(默认) 裸名 `dlopen("libjvm.so", …)`**：由 linker 的 app 命名空间从 APK 内直接映射未压缩的库。前提是所有 JRE 库都真的在 `lib/arm64-v8a/` 下、且未压缩打包。
- **(兜底) `extractNativeLibs=true`**：安装时把库解压到 nativeLibraryDir，可绝对路径加载，代价是安装体积翻倍（JRE 45~60MB → 再加一份）。

先用默认路径实现，并在 M1 用一条断言验证（见验证方式）；验证失败就切兜底，切换只是 `AndroidManifest` 的一个属性 + 构建脚本的一个开关，不影响其它设计。

### 4. 页大小：必须支持 16KB

Android 15 起存在 16KB 页大小的设备，未适配的 native 库在那些设备上**直接加载失败**。JRE 的库必须用 `-Wl,-z,max-page-size=16384` 构建（NDK r27 需要显式开，r28 起是默认），且所有 `.so` 的 `PT_LOAD` 对齐都要满足。这件事在构建期一次性做完，不能留到运行期探测。

### 5. 启动参数：显式注入一切路径

`extractNativeLibs=false` 时不能指望系统给默认值，全部显式给：

```
-Djava.home=<files>/jre
-Djava.io.tmpdir=<cache>            # 必须可写；systemd-tmpdir 类默认值在 Android 上不存在
-Duser.home=<files>
-Duser.dir=<files>/instances/<name> # 游戏运行目录
-Djava.library.path=<nativeLibraryDir>
-Dfile.encoding=UTF-8
-XX:-UsePerfData                     # 否则 hsperfdata 写到只读路径报错
```

外加 LWJGL 的 libname 注入（见 ADR-0009 第 2 节）。

**不要用 `-Xrs`** 来回避信号问题——它会让 JVM 关掉自己的信号处理，反而让 NPE 之类变成不可诊断的崩溃。

### 6. 信号冲突

HotSpot 与 ART 都要接管 `SIGSEGV` / `SIGBUS` / `SIGFPE`：

- 首选 `libjsig`：把 JRE 自带的 `libjsig.so` 在 `dlopen(libjvm)` **之前**加载，它会把信号转发给 JVM 自己的 handler，同时保留系统的原 handler；
- 兜底：`-XX:-ImplicitNullChecks`，减少依赖 SIGSEGV 做空指针检测的次数；
- 两者都上，不二选一。崩溃时日志必须能区分「JVM 捕获的 Java 异常」与「进程级崩溃」。

## 后果

- 正面：无需网络、无需把可执行文件放数据目录，符合平台限制。
- 正面：JRE 升级随 APK 升级，行为可复现。
- 负面：APK 体积 +45~60MB（取决于裁剪）；两个 JDK 并存再加一份。
- 负面：GPLv2+CE 的分发义务——必须提供对应源码的获取途径（README 附构建脚本与上游链接）。
- 负面：自带 OpenJDK 构建是长期维护负担（每次 JDK 升级都要重新打 bionic 补丁）。
- 负面：裸名 dlopen 依赖「库确实未压缩地进了 APK」，一旦打包配置被改动会静默退化。

## 替代方案与被否原因

- **解压到数据目录再 dlopen libjvm**：targetSdk 29 下不可靠（W^X + SELinux）。否决。
- **用系统自带的 ART 直接跑 .class**：不是 HotSpot，JIT/内联行为完全不同，性能与兼容性都不可接受。否决。
- **从 libandroid_runtime.so 拿 JNI_CreateJavaVM**：系统进程专用，应用层必失败。否决。
- **首次启动下载 JRE**：用户明确选了离线可用。否决。

## 验证方式

- **加载路径断言**：启动日志打印 java.home、JVM 版本、libjvm 的实际映射路径（读 `/proc/self/maps` 里 libjvm 的行），断言来自 `base.apk` 而不是数据目录。
- **兜底开关可测**：把 `extractNativeLibs` 切到 true 再跑同一套断言，确认两条路都能起来（防止将来被迫切换时才发现不通）。
- **页大小检查**：构建产物用 `readelf -l` 断言 `LOAD` 段对齐为 `0x4000`。
- **信号测试**：跑一段故意触发 NullPointerException 和 StackOverflowError 的 Java 代码，断言进程存活、有 Java 栈、不是 signal 11 崩溃。
- **解压耗时**：首次启动解压耗时与空间占用记录；二次启动不重复解压（版本戳比对）。
