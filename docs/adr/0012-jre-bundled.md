# ADR-0012 JRE 随 APK 分发与加载

- 状态：已接受
- 日期：2026-12-05
- 修订：2026-12-05 第三版，补两套库布局（jniLibs 裸名 / 解压绝对路径）、JDK 版本先 21 的事实、资产包格式

## 背景

JRE 必须随包提供（离线可用）。而 Android 10+ 对 targetSdk ≥29 的应用禁止从可写目录执行/dlopen 代码（W^X），这与「把 JRE 解压到数据目录再启动」的传统做法直接冲突。

## 决策

### 1. 分层放置

JRE 分两类内容，**它们的落地位置不同**：

- **native 部分**（`libjvm.so`、`libjava.so`、`libverify.so`、`libnet.so`、`libnio.so`、`libzip.so`、`libjli.so`、`libjsig.so` 等）进 `jniLibs/arm64-v8a/`，保持**原名**。
  - 保留原名是因为 libjvm 的 `DT_NEEDED` 依赖 libjava/libverify 等同名库，改名就要 patchelf 改整条 SONAME 链，收益不抵成本。
  - 只放运行时真正需要的库，裁剪调试库与不需要的 provider。
- **数据部分**（`lib/modules`、`lib/*.jar`、`conf/`、`release`）以资产包 `assets/jre/pack.zip` 形式随包，首次启动解压到 `files/jre/`，校验 sha256 后写入版本戳。
  - 用 zip 而不是 tar.xz：`java.util.zip` 能直接 inflate，不需要额外的 native xz 依赖，安装器 `JreInstaller` 是纯 Java。
  - 目录穿越用 `getCanonicalPath().startsWith(target)` 拦截；版本戳**最后写**，进程被杀不会留下半成品被当成可用。
- 两份 .so 要不要都留，由 `tools/make_pack.sh` 的 `STRATA_JRE_LIBS`（CI 输入 `jre_libs`）决定，默认 `both`：
  - `both`：jniLibs 和资产包各一份，APK 大约多 18 MB，换来 `jvm_locate()` 的绝对路径兜底；
  - `jni`：只在 jniLibs 留一份，资产包不含 .so。体积最小，但裸名映射一旦失败就没有第二条路（`jvm_boot` 直接返回 `STRATA_E_IO`）；
  - `assets`：只在资产包留一份，走解压后的绝对路径，用于在设备上验证兜底那条路。

  三种布局的实测（JRE 21.0.1+12，arm64-v8a，同一个 commit 的两次构建）：

  | 布局 | APK | assets/jre/pack.zip | pack.zip 内 .so | jniLibs .so |
  | --- | --- | --- | --- | --- |
  | `both` | 72,216,196 B | 48,309,824 B | 全量 | 32 |
  | `jni` | 64,127,840 B（−8,088,356 B，−11.2%） | 40,055,756 B | **0** | 32（含 `lib/libjsig.so` 在内的全部 JRE 库） |

  `jni` 布局下资产包必须完全不含 .so，这条由 CI 断言守着（`.github/workflows/build.yml` 的 pack 步骤：`jre_libs=jni` 时若 `pack.zip` 里还有 `.so` 就 `::error::` 退出）。此前的实现在去重分支里 `continue` 前漏删，导致 `lib/libjsig.so`（7,440 B）残留在包里。

### 2. JNI Invocation 的前提：必须来自我们自己的 libjvm.so

**不能**从系统拿 `JNI_CreateJavaVM`（`libandroid_runtime.so` 里那份是给系统进程用的，应用层调用必失败）。正确做法是从自带的 libjvm.so 里 `dlsym("JNI_CreateJavaVM")`。

因此必须自带一个**为 bionic 打过补丁的 aarch64 OpenJDK 构建**（Pojav 的 openjdk-build-multiarch 路线）。这是本项目最大的单项工程量，不是「拿个 Linux aarch64 JDK 塞进去」就能跑：

- bionic 没有 glibc 的 `pthread_setname_np` 同名签名、`backtrace` 实现不同、`/proc` 布局细节差异；
- HotSpot 的 signal handler 与 ART 的 handler 会抢 `SIGSEGV` / `SIGBUS`；
- `libjvm` 依赖的 `libstdc++` 必须静态链接或自带。

### 3. 加载路径：裸名优先，绝对路径兜底

两套布局同时支持，核心按顺序尝试，**先裸名**：

- **(优先) 裸名 `dlopen("libjvm.so")`**：库在 jniLibs 里，由 linker 的 app 命名空间从 APK 内直接映射。这也是唯一在 targetSdk ≥29 的 W^X 限制下稳妥的路径——映射来源是 APK 本身，不是可写目录。
- **(兜底) 绝对路径 `<jre>/lib/[<arch>/]{server,client}/libjvm.so`**：整包解压到 `files/jre/` 的布局。老设备/老包装方式仍能用；某些 ROM 上如果裸名失败，这条路还能救。

实现见 `core/src/jvm.cpp`：`jvm_locate()` 走绝对路径，失败再 `jvm_locate_bare()` 裸名；裸名成功时保留已得到的 handle，绝不二次 dlopen（否则 HotSpot 会有两份自身状态）。`libjsig` / `libjli` 同样两套：绝对路径存在就用，否则裸名。

`extractNativeLibs` 保持 `false`；只有当裸名路线在真机上被证伪，才切 `true`（代价是安装体积翻倍），切换不改变上面任何设计。

### 4. 页大小：必须支持 16KB

Android 15 起存在 16KB 页大小的设备，未适配的 native 库在那些设备上**直接加载失败**。JRE 的库必须用 `-Wl,-z,max-page-size=16384` 构建（NDK r27 需要显式开，r28 起是默认），且所有 `.so` 的 `PT_LOAD` 对齐都要满足。这件事在构建期一次性做完（CI 里 `readelf -lW` 断言 `Align == 0x4000`），不能留到运行期探测。

### 4b. 原生库依赖闭包：libc++_shared.so 必须打进 APK

`libstrata.so` 与插件都由 clang++/rustc 链 C++ 运行库，`DT_NEEDED` 里有 `libc++_shared.so`。仓库没有 CMakeLists（C++ 由 cargo 的 build.rs 编译），AGP 不会替我们自动打包这份运行库 —— 缺了它，`System.loadLibrary("strata")` 直接抛 `UnsatisfiedLinkError`，App 在 `onCreate` 就闪退（M2 首版真机闪退的根因）。

打包规则：CI 从 `$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so` 复制进 `jniLibs/arm64-v8a/`，并加两道守卫：

1. 依赖审计：对每个自有 `.so` 跑 `llvm-readobj --needed-libs`，每个 NEEDED 要么在 `jniLibs/arm64-v8a/` 里，要么属于平台白名单（libc/libm/libdl/liblog/libandroid/libEGL/libGLESv3/libz）；
2. 对齐断言：自有 `.so` 与 `libc++_shared.so` 的 `PT_LOAD` 对齐必须是 `0x4000`。

插件侧同理：插件 APK 自己也要带 `libc++_shared.so`；当前样例插件跟随核心一起从 jniLibs 打包。

### 4c. 资产目录名两侧必须一致：assets/classes，不是 assets/app

`JreInstaller.ensureClasses` 用 `ensurePack(context, assetDir, ...)` 读资产，而 CI 的 `tools/make_pack.sh classes ... app/src/main/assets` 把引导类打进 **`assets/classes/`**。`JreInstaller` 一度写成 `"app"`（历史遗留命名），于是真机点 boot 直接抛 `FileNotFoundException` → UI 显示 `jre extraction failed: app/pack.sha256`。

教训：资产目录名是被两侧共享的隐式契约，必须由 CI 断言钉死。`build.yml` 的 `pack launcher classes` 步骤现在断言 (1) `app/src/main/assets/classes/pack.sha256` 存在，(2) `JreInstaller.java` 里确有 `ensurePack(context, "classes", "classes"`，任一不满足即 `::error::` 失败。JRE 包侧同理固定为 `assets/jre/`。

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

### 7. JDK 版本：首版 21，17 单独排期

自建 CI 用的 Android 补丁集（`patches/jre_17/android/*`）实测**是照 JDK 21 写的**：

- `2_fix_os_linux.diff` 要求 `get_temp_directory()` 紧跟 `// check if addr is inside libjvm.so`，且文件里已有 `os::Linux::dll_path(void* lib)`；
- jdk21u 的 `jdk-21.0.1+12` 两个上下文都命中；17u 从 jdk-17+35 到 17.0.10+7 **没有一个是匹配的**（17.0.5 起才有 dll_path，但 get_temp_directory 后面隔着 `file_exists()`）。

因此首版随包的是 **JRE 21**（MC 1.20.1 在 21 上可跑），17 的补丁适配单独排期，不挡主线。两者共用同一套加载逻辑，切换只是换一个 assets 目录。

### 8. 一个进程只能有一个 JVM：宿主必须记住已经 boot 过

HotSpot 在进程内只能创建一次（`JNI_CreateJavaVM` 第二次返回 `STRATUM_E_ALREADY_INITIALIZED`，rc=-3）。真机验收时点完「boot embedded jvm」再点「run probe main」，因为两个按钮各自调用了一次 `ensureJvm()`，第二次 boot 被拒，界面显示 `boot failed rc=-3`——JVM 其实已经在跑。修法是宿主侧把 `ensureJvm()` 做成幂等：首次成功 boot 后置 `jvmBooted=true`，后续按钮直接复用（`MainActivity.ensureJvm()`）。这不是 JVM 的缺陷，是宿主的生命周期责任：核心的 `jvm_boot` 明确返回 ALREADY_INITIALIZED 而不是崩溃，是契约正确的表现。

## 后果

- 正面：无需网络、无需把可执行文件放数据目录，符合平台限制。
- 正面：JRE 升级随 APK 升级，行为可复现。
- 负面：APK 体积 +45~60MB（取决于裁剪）；两个 JDK 并存再加一份。
- 负面：GPLv2+CE 的分发义务——必须提供对应源码的获取途径（README 附构建脚本与上游链接）。
- 负面：自带 OpenJDK 构建是长期维护负担（每次 JDK 升级都要重新打 bionic 补丁）。
- 负面：两套布局都要维护，裸名路线依赖「库确实未压缩地进了 APK」，一旦打包配置被改动会静默退回到解压路线，日志里必须有明确一行说明走的是哪条。

## 替代方案与被否原因

- **整包解压到数据目录再 dlopen libjvm**：targetSdk 29 下 W^X 可能直接拒载。否决为主路线，仅作兜底。
- **用系统自带的 ART 直接跑 .class**：不是 HotSpot，JIT/内联行为完全不同，性能与兼容性都不可接受。否决。
- **从 libandroid_runtime.so 拿 JNI_CreateJavaVM**：系统进程专用，应用层必失败。否决。
- **首次启动下载 JRE**：用户明确选了离线可用。否决。

## 验证方式

- **加载路径断言**：启动日志打印 java.home、JVM 版本、libjvm 的实际映射路径（读 `/proc/self/maps` 里 libjvm 的行），断言来自 `base.apk` 而不是数据目录；同时打印走的是裸名还是解压布局。
- **两条路都可测**：把同一份 JRE 分别以 jniLibs 与解压两种方式布好，确认两条路都能起来（防止将来被迫切换时才发现不通）。
- **页大小检查**：构建产物用 `readelf -l` 断言 `LOAD` 段对齐为 `0x4000`。
- **信号测试**：跑一段故意触发 NullPointerException 的 Java 代码（`tools/probe/Probe.java`），断言进程存活、有 Java 栈、不是 signal 11 崩溃。
- **解压耗时**：首次启动解压耗时与空间占用记录；二次启动不重复解压（版本戳比对）。
