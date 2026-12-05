# ADR-0015 构建与 CI 分工

- 状态：已接受
- 日期：2026-12-05

## 背景

开发机是 aarch64 的 Android 容器（proot Ubuntu），官方 Android SDK 的 aapt2/zipalign 只有 x86_64 Linux 版本，本机打不出 APK；同机可用内存约 3GB，跑 Gradle + clang 容易 OOM。

## 决策

**双轨**：

- **本机（快验）**：rustup + NDK + cmake/ninja，只做 cargo-ndk 交叉编译与 x86_64 桌面侧单元测试（核心逻辑不依赖 Android 的部分在 Linux 上直接 gcc/clang 跑）。不跑 Gradle。
- **GitHub Actions（产出）**：ubuntu-latest 上装 JDK 17 + NDK + rustup target + cargo-ndk，缓存 ~/.cargo 与 ~/.gradle 与 NDK，产出 app-debug.apk 作为 artifact。公开仓库不限分钟数。

约束：
- 构建必须可复现：固定 NDK 版本、固定 Rust toolchain（rust-toolchain.toml）、固定 Gradle wrapper 版本。
- 交叉编译参数集中在 .cargo/config.toml 与 gradle 的 externalNativeBuild 二选一，禁止两处各写一份（当前选 cargo-ndk 主导，Gradle 只管打包）。
- 桌面侧测试与 Android 侧构建共享同一套 C++ 源，靠宏区分后端。

## 后果

- 正面：本机改一行几秒出 .so，不必等 CI。
- 正面：CI 是唯一可信的 APK 来源，产物可追溯（commit + artifact）。
- 负面：本机与 CI 的工具链版本必须手动对齐，否则会出现「本机能编 CI 不能编」。
- 负面：真机验证仍是人工环节（装 APK、抓日志）。

## 替代方案与被否原因

- **全 CI**：每次改动等 5~10 分钟，热路径调优无法进行。否决。
- **本机自建 aarch64 aapt2 链**：可用但脆（termux deb + 手工 d8/apksigner），维护成本高于收益。否决。

## 验证方式

- CI 每次构建产出 artifact，附带 git commit 与 toolchain 版本清单。
- 本机构建脚本与 CI 脚本共用同一份 versions.env。
