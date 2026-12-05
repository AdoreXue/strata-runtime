# M2 方案：JVM 引导与 JRE 来源

- 状态：调研完成，待决策
- 日期：2026-12-05
- 关联：ADR-0012（JRE 随包分发）、ADR-0008（JNI 边界）、ADR-0011（零 Java 回调）

## 1. 结论

1. **不能**用任何 Linux aarch64 JDK（glibc）。必须是给 bionic 打过补丁的构建，换页大小/信号/locale/jspawnhelper 等差异都在这一层。
2. **Pojav 的 GitHub release 资产不能按名字信**。实测 `jre17-ca01427` 的 `jre17-arm64-20220817-release.tar.xz`（20.1 MiB，名字里写着 arm64）根本**不是 Android 版**：解包后所有原生库都叫 `.dylib`，`lib/server/libjvm.dylib` 的 Mach-O 头是 `0xcffaedfe`、`LC_BUILD_VERSION platform=2`，即 **iOS**。它对我们毫无用处。同一发布线**也没有任何 jre21 产物**。
3. 因此路线改成：**M2.0 用一份核实为 ELF 的既有产物打通引导链路，M2.2 换成我们自建的 jre17 + jre21**。既有产物有两个来源，都还没核实完：2021-10-02 那个 tag 的 `jre17-arm64-20210825`（36.3 MiB，正在下载核实），或 Pojav 自己的 APK（147.0 MiB，JRE 是打进包里的）。
4. 自建的硬理由有两条，任何一条都足以否掉"直接用现成产物"：
   - **16 KB 页**：老构建按 4 KB 对齐，在 16 KB 页设备上 `dlopen` 直接失败（Android 15 起已有这类设备，Play 要求 16 KB 支持）。构建期才能解决。
   - **来源不可靠**：见第 2 条。我们不能把一个连目标平台都没标注清楚的二进制塞进发行版。

## 2. 候选与实测

| 候选 | 版本 | 体积 | 能用吗 | 判定 |
|---|---|---|---|---|
| Pojav android-openjdk-build-multiarch | jre17-ca01427，2022-08-17 | tar.xz 20.1 MiB | **不是 Android**：Mach-O `platform=2`（iOS），全是 `.dylib` | **作废** |
| 同上 | jre8-40df388，2022-08-11 | tar.xz 26.2 MiB | 只服务 1.7 以下 | 不需要 |
| 同上 | jre17-ec28559，2021-10-02 | tar.xz 36.3 MiB | 疑似真正的 Android 构建，待核 | **M2.0 候选** |
| PojavLauncher APK | gladiolus，2025-01-17 | apk 147.0 MiB（JRE 在内） | 现代 Android JRE 确实在包里 | **M2.0 候选（兜底）** |
| 同上 jre21 | — | — | **没有发布产物**，只有 buildjre17-21 分支的构建脚本 | 自建 |
| Termux openjdk-21 | 21.0.13.1（2026-11-18） | deb 106 MB（含 JDK 工具） | bionic + clang，server VM 可用 | 不嵌入：路径烘焙到 /data/data/com.termux/files/usr，且依赖 libandroid-shmem / libandroid-spawn / libiconv |
| Azul Zulu / Amazon Corretto | — | — | 无 Android 目标 | 排除 |
| OpenJDK Mobile 官方项目 | — | — | 无持续发布 | 排除 |

Pojav 构建仓的事实：四个架构矩阵（aarch32/aarch64/x86/x86_64），跑在 ubuntu-22.04 runner，脚本链是 `1_ci_build_arch_*.sh` → `2_ci_build_global.sh` → `3_getlibs.sh` → `4_buildlibs.sh` → `5_clonejdk.sh` → `6_buildjdk.sh` → `7_removejdkdebuginfo.sh` → `8_tarjdk.sh` → `9_repackjre.sh`，补丁在 `patches/`，可用 `BUILD_FREETYPE_VERSION`、`JDK_DEBUG_LEVEL`、`JVM_VARIANTS`（client/server）等变量裁剪。**fork 就能跑**，这是我们把 jre21 拿到的现实路径。

### 2.1 实测：那个 20.1 MiB 的 "arm64" 资产是 iOS 构建

下载并解开 `jre17-arm64-20220817-release.tar.xz`（21 057 916 B），结果：

| 检查项 | 实测值 |
|---|---|
| 成员数 / 解压后 | 310 个 / 101.3 MiB，无顶层目录（直接 `bin/` `conf/` `legal/` `lib/` `release`） |
| 原生库文件名 | `lib/libjli.dylib`、`lib/libjava.dylib`、`lib/server/libjvm.dylib`、`bin/java` |
| 文件头 magic | `0xcffaedfe`（MH_MAGIC_64 小端） |
| Mach-O filetype | 6（MH_DYLIB） |
| `LC_BUILD_VERSION` | platform = **2（iOS）** |

结论：这是 iOS 产物，Android 上连 `dlopen` 都进不去。**教训**：这份发布线的资产名字里不写平台（jre8 那批才带 `-ios` 后缀），任何二进制在用之前必须验 `ELF\x7fELF` / `e_machine=EM_AARCH64`，不能看名字。

### 2.2 Pojav 的 APK 里确实躺着 Android 版 JRE 21（实测中央目录）

用 HTTP Range 只读了 `PojavLauncher.apk`（154 187 535 B）的尾部中央目录（1014 个条目），确认它把运行时当成 zip 条目打包：

| 条目 | 压缩后 | 解压后 |
|---|---|---|
| `assets/components/jre-21/bin-arm64.tar.xz` | 5 399 593 | 5 397 948 |
| `assets/components/jre-21/universal.tar.xz` | 23 523 014 | 23 515 864 |
| `assets/components/jre-new/bin-arm64.tar.xz` + `universal.tar.xz` | 5 010 409 + 21 896 780 | — |
| `assets/components/jre/bin-arm64.tar.xz` + `universal.tar.xz` | 4 349 093 + 9 542 389 | — |

`jre-21` 与 `jre-new` 的 `version` 文件内容都是 `655141c7aed79be8db0a7227faa90e88b3b7e021`（构建仓的 commit，不是 JDK 版本号）。

含义：
- **Android aarch64 的 JRE 21 确实存在现成二进制**，体积 29 MB 压缩 / 解压后大约 100 MB。
- 它是"bin-<arch> + universal"两段式，和 `jre17-arm64-2022xxx.tar.xz` 的单包结构不一样；我们的提取器要么支持两段拼接，要么只认自己做的单包。
- 拿它当 M2.0 起步物是可行的（还能直接验证 1.21 目标），但**来源是别人的构建**，16 KB 对齐未知，且分发时要交代出处。

## 3. 引导时序（照 Pojav 实测，逐条可核对）

Pojav 的 `JREUtils.java` 里顺序是：

1. `dlopen("libjli.so")`
2. `dlopen("libjvm.so")` —— 裸名失败再试绝对路径 `<jre>/lib/<arch>/server/libjvm.so`（存在 server 用 server，否则 client）
3. `libverify.so` / `libjava.so` / `libnet.so` / `libnio.so` / `libawt.so` / `libawt_headless.so` / `libfreetype.so` / `libfontmanager.so`
4. `<jre>/lib/<arch>/` 下**所有** `.so` 递归 dlopen 一遍
5. 我们的 `libopenal.so` 等
6. `VMLauncher.launchJVM(String[])` → `JNI_CreateJavaVM`

**`<arch>` 是运行时探出来的**：代码会找 `<jre>/lib/aarch64` 这类目录并把它记为 `DIRNAME_HOME_JRE`，不是写死。

`LD_LIBRARY_PATH` 的实际拼法是：

```
<jre>/lib/aarch64/jli : <jre>/lib/aarch64 : /system/lib64 : /vendor/lib64 : /vendor/lib64/hw : <nativeLibraryDir>
```

环境变量除 `JAVA_HOME`、`HOME`、`TMPDIR`、`LD_LIBRARY_PATH`、`PATH` 外，还有 `POJAV_NATIVEDIR`。

必带的 `-D`（每条都有明确原因，别删）：

| 参数 | 原因 |
|---|---|
| `-Djava.home=<jre>` | extractNativeLibs=false 下没有默认值 |
| `-Djava.io.tmpdir=<cache>` | Android 没有 /tmp |
| `-Duser.home=<files>` | 同上 |
| `-Dos.name=Linux` `-Dos.version=Android-<ver>` | LWJGL / 游戏侧按 Linux 分支走 |
| `-Dorg.lwjgl.opengl.libname=libGL.so` | 路径 A（见 ADR-0009 的 B-1 修正） |
| `-Dorg.lwjgl.vulkan.libname=libvulkan.so` | 路径 B |
| `-Dorg.lwjgl.freetype.libname=<nativeLibraryDir>/libfreetype.so` | 用我们发的 freetype，不用 JRE 里那份 |
| `-Djdk.lang.Process.launchMechanism=FORK` | `jspawnhelper` 在 Android 上起不来，默认 POSIX_SPAWN 会直接炸 |
| `-Djava.awt.headless=true` | 我们不做 AWT 窗口 |
| `-XX:ActiveProcessorCount=<n>` | 部分厂商核数报错，导致 JVM 开错线程池 |
| `-XX:-UsePerfData` | hsperfdata 写只读路径 |

## 4. 和 ADR-0012 的差异（需要你裁决的两点）

1. **ADR-0012 说 native 库"保持原名进 jniLibs"**。实测 Pojav 布局是 `<jre>/lib/aarch64/*.so`，`libjvm.so` 的 `DT_NEEDED` 是裸名（`libjava.so`、`libverify.so`…）。放进同一层目录能解析，**但**jniLibs 目录会同时装着「JRE 的 40+ 个库」和「插件」，符号审计和 `locateLibs` 的全量 dlopen 都要显式排除插件与核心自身。
2. **16 KB 页**：2022 构建按 4 KB 对齐，在 16 KB 设备上 `dlopen` 直接失败。自建时加 `-Wl,-z,max-page-size=16384`，并在 CI 里 `readelf -l` 断言 `LOAD` 段对齐 `0x4000`。

## 5. 体积预算

| 项 | 估 |
|---|---|
| jre17 tar.xz（上游产物，Android 版待核） | 36.3 MiB（2021 版）/ 21.1 MiB（已作废的 iOS 版） |
| 解压后 | 待实测（含 `lib/modules`，通常 60–90 MB） |
| 进 APK 的 native 部分（不压缩映射） | 直接吃 APK 体积，估算 +40 MB 起 |
| 数据部分（modules/jars/conf）放 assets | 压缩后约 15–20 MB |

裁减手段（自建时做，按收益排序）：`jlink` 只留 `java.base,java.desktop,java.logging,java.management,java.naming,jdk.unsupported`；删 `jmods/`、`demo/`、`man/`、`include/`；server-only（不要 client）；`strip` 全量；modules 用压缩格式。

## 6. 里程碑与验收

**M2.0 引导链路（用一份核实为 ELF 的既有产物，仅作引导链路验证）**
- 目标：`stratum_jvm_boot()` 起 JVM，跑一个 `System.out.println` + `System.getProperty("java.version")` 的 `Main`，日志里能看到 JVM 版本与 `java.home`。
- 验收：手机上一键启动，日志出现 `java.version=17.x`；`/proc/self/maps` 里 `libjvm.so` 的映射路径来自 `base.apk`（ADR-0012 的加载路径断言）；进程无 signal 11。

**M2.1 JRE 提取器**
- assets → `files/jre/`，sha256 校验 + 版本戳，二次启动不重复解压。
- 验收：首次启动解压耗时与占用记入日志；杀掉重进不重复解压；篡改 assets 会被 sha256 拒绝。

**M2.2 自建 JRE（16 KB 对齐 + jlink 裁剪）**
- fork `android-openjdk-build-multiarch` 的 `buildjre17-21` 分支进我们仓库，CI 出 `jre17`/`jre21` aarch64 产物。
- 验收：`readelf -l` 断言 `LOAD` 对齐 0x4000；跑通 M2.0 的同一套验收；体积记录与 jlink 前后对比。

## 6.4 补丁集与 JDK 版本的对齐（实测，2026-12-05）

先钉 tag 再构建，仍然在打补丁这步失败（exit 123）。逐条查证后得出：

- `patches/jre_17/android/2_fix_os_linux.diff` 要求 `get_temp_directory()` 紧接着 `// check if addr is inside libjvm.so`，并要求文件里已有 `os::Linux::dll_path(void* lib)`。
- 拿 17u 的 `jdk-17+35`、`17.0.1+12`、`17.0.2+8`、`17.0.3+7`、`17.0.4+8`、`17.0.5+8`、`17.0.6+10`、`17.0.7+7`、`17.0.8+7`、`17.0.9+9`、`17.0.10+7` 全部比对：**没有一个是 A 命中**（17.0.5 起才有 `dll_path`，但 `get_temp_directory` 后面还隔着 `file_exists()`）。
- 换 `jdk21u` 的 `jdk-21.0.1+12`：**A 与 B 都命中**。

结论：这批补丁是照着 **JDK 21 源码**写的，`patches/jre_17` 这个目录名已经名不副实。所以：
1. **jre21 用这套补丁能直接编**（当前 CI 正在跑）。
2. **jre17 用这套补丁编不出来**，要救它得自己回移补丁到某个 17 版本，或从上游更早的提交里取当年的补丁快照。这条单独排期，不挡主线。

## 6.5 决策点（需要你选一个）

| 方案 | 拿到什么 | 代价 | 我的建议 |
|---|---|---|---|
| **S1 自建优先**：fork `buildjre17-21` 进我们仓，CI 出 jre17+jre21（16 KB、jlink 裁剪），M2.0 期间用 2021 老包临时顶 | 可长期维护、可裁剪、许可干净、16 KB 达标 | 首次要在我们 runner 上调通它的脚本链（我估 1–2 轮 CI，每轮 40–90 分钟） | **已选（用户 2026-12-05 定）** |
| **S2 现成优先**：先从 Pojav APK 抽出 `jre-21` 两段包，M2.0/M2.1 直接对着它做，自建排到 M2.2 | 今天就能推进引导链路，还能顺带验 1.21 | 别人的构建、16 KB 未知、体积没裁（+100 MB） | 如果 M2 想马上看到 `JNI_CreateJavaVM` 跑起来 |
| **S3 混合**：S1 的 CI 立刻起（后台跑），同时按 S2 抽包做引导 | 两条都不耽误 | 我要多写一个两段式解包路径 | 工程上最省时间，但要多维护一条临时路径 |

## 6.6 16 KB 对齐的实测坑（2026-12-05）

第一轮 jre21 构建：**编译成功**，但 CI 的「Verify 16 KB page alignment」全红——
`lib/libnet.so`、`libio`、`libprefs`、`librmi`、`libsctp`、`libsyslookup`、`libverify`、`libzip`、
`lib/server/libjsig.so`、`lib/server/libjvm.so` 的每个 `LOAD` 段都是 `0x1000`。

根因不是链接器不支持，而是**参数在半路被清空了**：

- 我们原本用 workflow 的 `env: LDFLAGS=-Wl,-z,max-page-size=16384` 注入。
- `setdevkitpath.sh:76` 有一句 `export LDFLAGS=""`，把注入值抹掉。
- `6_buildjdk.sh:54` 只做 `export LDFLAGS+=" -L$PWD/dummy_libs -Wl,--undefined-version"`，
  configure 时用 `--with-extra-ldflags="$LDFLAGS"`（`6_buildjdk.sh:111`）。
  于是 max-page-size 从未到达链接器。

修法（两处，双保险）：

1. `6_buildjdk.sh:54` 直接把 `-Wl,-z,max-page-size=16384` 并进 append，不依赖外部 env。
2. `android-wrapped-clang` / `android-wrapped-clang++` 里检测到 `-shared` 时再补一次同样的参数，
   防止 OpenJDK 某条链接路径不走 `EXTRA_LDFLAGS`。

顺带记下：`setdevkitpath.sh` 里 `CPPFLAGS` 也是先设后清（`CPPFLAGS=""`），说明这套脚本默认
"所有编译参数都在脚本内部拼"，外部 env 注入这条路对它不可靠。

## 7. 风险

- **HotSpot 与 ART 抢信号**：`libjsig` 先加载 + `-XX:-ImplicitNullChecks` 兜底（ADR-0012 已定），但要在设备上真的跑一次 NPE/StackOverflow 才算验证过。
- **jre21 只有自建这一条路**，MC 1.21 之前必须完成 M2.2；否则 1.20.1 之外的目标版本都跑不了。
- **GPLv2+CE 的分发义务**：我们分发的是未修改的二进制时义务轻；如果打了补丁（16 KB 对齐要打），必须给出对应源码与补丁，README 里放构建脚本与上游链接。
- **上游维护风险**：Pojav 那条构建线本身已经一年半没出 jre17 发布，我们的 fork 要能独立维护。
