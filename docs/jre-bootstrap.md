# M2 方案：JVM 引导与 JRE 来源

- 状态：调研完成，待决策
- 日期：2026-12-05
- 关联：ADR-0012（JRE 随包分发）、ADR-0008（JNI 边界）、ADR-0011（零 Java 回调）

## 1. 结论

1. **不能**用任何 Linux aarch64 JDK（glibc）。必须是给 bionic 打过补丁的构建，换页大小/信号/locale/jspawnhelper 等差异都在这一层。
2. 现成可用的 bionic 构建**只有 Pojav 那一条线**：最新 jre17 资产停在 **2022-08-17**，没有 jre21 的发布产物。
3. 因此路线是：**M2 先用 Pojav jre17 产物把引导链路跑通（今天就能拿到 20.1 MiB 的 tarball），同时 fork 它的构建仓在自家 CI 出我们自己的 jre17 + jre21**。两者产物布局一致，切换只换 assets 里的一个目录。
4. 我们自建的唯一硬理由不是性能，是 **16 KB 页**：2022 年的构建按 4 KB 对齐，在 16 KB 页设备上直接加载失败（Android 15 起已有这类设备，Play 也要求 16 KB 支持）。这一条在构建期才能解决，改不了运行期。

## 2. 候选与实测

| 候选 | 版本 | 体积 | 能用吗 | 判定 |
|---|---|---|---|---|
| Pojav android-openjdk-build-multiarch | jre17-ca01427，2022-08-17 | tar.xz 21.1 MB（20.1 MiB） | bionic，aarch64，可直接跑 | **M2 起步用它** |
| 同上 | jre8-40df388，2022-08-11 | tar.xz 26.2 MiB | 只服务 1.7 以下 | 不需要 |
| 同上 | jre17-ec28559，2021-10-02 | tar.xz 36.3 MiB | 更老的构建 | 不用 |
| 同上 jre21 | — | — | **没有发布产物**，只有 buildjre17-21 分支的构建脚本 | 自建 |
| Termux openjdk-21 | 21.0.13.1（2026-11-18） | deb 106 MB（含 JDK 工具） | bionic + clang，server VM 可用 | 不嵌入：路径烘焙到 /data/data/com.termux/files/usr，且依赖 libandroid-shmem / libandroid-spawn / libiconv |
| Azul Zulu / Amazon Corretto | — | — | 无 Android 目标 | 排除 |
| OpenJDK Mobile 官方项目 | — | — | 无持续发布 | 排除 |

Pojav 构建仓的事实：四个架构矩阵（aarch32/aarch64/x86/x86_64），跑在 ubuntu-22.04 runner，脚本链是 `1_ci_build_arch_*.sh` → `2_ci_build_global.sh` → `3_getlibs.sh` → `4_buildlibs.sh` → `5_clonejdk.sh` → `6_buildjdk.sh` → `7_removejdkdebuginfo.sh` → `8_tarjdk.sh` → `9_repackjre.sh`，补丁在 `patches/`，可用 `BUILD_FREETYPE_VERSION`、`JDK_DEBUG_LEVEL`、`JVM_VARIANTS`（client/server）等变量裁剪。**fork 就能跑**，这是我们把 jre21 拿到的现实路径。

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
| jre17 tar.xz（上游产物） | 20.1 MiB |
| 解压后 | 待实测（含 `lib/modules`，通常 60–90 MB） |
| 进 APK 的 native 部分（不压缩映射） | 直接吃 APK 体积，估算 +40 MB 起 |
| 数据部分（modules/jars/conf）放 assets | 压缩后约 15–20 MB |

裁减手段（自建时做，按收益排序）：`jlink` 只留 `java.base,java.desktop,java.logging,java.management,java.naming,jdk.unsupported`；删 `jmods/`、`demo/`、`man/`、`include/`；server-only（不要 client）；`strip` 全量；modules 用压缩格式。

## 6. 里程碑与验收

**M2.0 引导链路（用 Pojav jre17 产物）**
- 目标：`stratum_jvm_boot()` 起 JVM，跑一个 `System.out.println` + `System.getProperty("java.version")` 的 `Main`，日志里能看到 JVM 版本与 `java.home`。
- 验收：手机上一键启动，日志出现 `java.version=17.x`；`/proc/self/maps` 里 `libjvm.so` 的映射路径来自 `base.apk`（ADR-0012 的加载路径断言）；进程无 signal 11。

**M2.1 JRE 提取器**
- assets → `files/jre/`，sha256 校验 + 版本戳，二次启动不重复解压。
- 验收：首次启动解压耗时与占用记入日志；杀掉重进不重复解压；篡改 assets 会被 sha256 拒绝。

**M2.2 自建 JRE（16 KB 对齐 + jlink 裁剪）**
- fork `android-openjdk-build-multiarch` 的 `buildjre17-21` 分支进我们仓库，CI 出 `jre17`/`jre21` aarch64 产物。
- 验收：`readelf -l` 断言 `LOAD` 对齐 0x4000；跑通 M2.0 的同一套验收；体积记录与 jlink 前后对比。

## 7. 风险

- **HotSpot 与 ART 抢信号**：`libjsig` 先加载 + `-XX:-ImplicitNullChecks` 兜底（ADR-0012 已定），但要在设备上真的跑一次 NPE/StackOverflow 才算验证过。
- **jre21 只有自建这一条路**，MC 1.21 之前必须完成 M2.2；否则 1.20.1 之外的目标版本都跑不了。
- **GPLv2+CE 的分发义务**：我们分发的是未修改的二进制时义务轻；如果打了补丁（16 KB 对齐要打），必须给出对应源码与补丁，README 里放构建脚本与上游链接。
- **上游维护风险**：Pojav 那条构建线本身已经一年半没出 jre17 发布，我们的 fork 要能独立维护。
