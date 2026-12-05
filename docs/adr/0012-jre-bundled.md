# ADR-0012 JRE 随 APK 分发与加载

- 状态：已接受
- 日期：2026-12-05

## 背景

JRE 必须随包提供（用户选择离线可用）。而 Android 10+ 对 targetSdk ≥29 的应用禁止从可写目录执行/dlopen 代码（W^X），这与「把 JRE 解压到数据目录再启动」的传统做法直接冲突。

## 决策

- **native 部分进 jniLibs**：libjvm.so、libjava.so、libverify.so、libnet.so、libnio.so、libzip.so 等保持**原名**直接放进 jniLibs/arm64-v8a/，由系统安装到 nativeLibraryDir，从那里 dlopen。走系统的加载路径，天然满足 W^X 与 SELinux。
  - 保留原名是因为 libjvm 的 DT_NEEDED 依赖 libjava/libverify 等同名库，改名就要 patchelf 改 SONAME 与依赖，收益不抵成本。若将来与系统库重名（目前无冲突）再改名并 patchelf。
  - 只放**运行时真正需要**的库，裁剪调试库与不需要的 provider，控制 APK 体积。
- **数据部分进 assets**：modules、lib/*.jar、conf/、release 文件打包为 assets/jre/…，首次启动解压到 files/jre/，校验 sha256 后再用。
- **java.home** 指向 files/jre，-XX:-UsePerfData 关闭 hsperfdata 写入，避免在只读路径上失败。
- **版本**：首版 JDK 17（MC 1.20.1）；JDK 21 作为第二个 assets 目录并存，按目标版本选。

## 后果

- 正面：无需网络、无需把可执行文件放数据目录，符合平台限制。
- 正面：JRE 升级随 APK 升级，行为可复现。
- 负面：APK 体积 +45~60MB（取决于裁剪）。
- 负面：GPLv2+CE 的分发义务——必须提供对应源码的获取途径（README 附构建脚本与上游链接）。
- 负面：多版本 JRE 会让 APK 更大，后期可能需要「按需下载 JDK 21」作为补充通道。

## 替代方案与被否原因

- **解压到数据目录再 dlopen libjvm**：targetSdk 29 下不可靠（W^X + SELinux），且与纪律冲突。否决。
- **首次启动下载**：用户明确选了离线可用，否决。
- **用系统自带的 ART 直接跑 .class**：不是 HotSpot，MC 的 JIT/内联行为完全不同，性能与兼容性都不可接受。否决。

## 验证方式

- 启动日志打印 java.home、JVM 版本、libjvm 加载路径，断言路径在 nativeLibraryDir。
- 首次启动解压耗时与空间占用记录；二次启动不重复解压（版本戳比对）。
