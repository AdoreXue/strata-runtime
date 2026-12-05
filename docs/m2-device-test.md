# M2 设备侧验收流程

M2 的验收必须在真机上做：宿主机上跑不了 HotSpot 的 Android 分支，也看不到 APK 里库的真实映射方式。

## 1. 拿到带 JRE 的 APK

APK 的 JRE 不是每次构建都带（体积太大）。触发方式：

1. 先确认 fork 的 `strata-jre-aarch64` 有一个成功的 release 资产：
   `https://github.com/AdoreXue/android-openjdk-build-multiarch/releases/download/jre21-latest/jre21-arm64-<日期>-release.tar.xz`
2. 在主仓 Actions 里手动跑 `build`（workflow_dispatch），填：
   - `jre_url` = 上面那个 tar.xz 的直链
   - `jre_version` = 例如 `21.0.1+12-<日期>`
3. 该次运行的 `debug apk` 产物里就同时含 `assets/jre/pack.zip` 与 `jniLibs/arm64-v8a/libjvm.so`。

## 2. 安装

```sh
adb install -r app-debug.apk
```

首次启动会解压两个包（JRE + classes），体积大，第一次慢是正常的；第二次启动直接命中版本戳。

## 3. 按顺序点按钮

1. **boot embedded jvm** —— 只解压并 `JNI_CreateJavaVM`。
   - 期望：`bootJvm rc=0`，下面跟着 `jni=1.6 java=<版本> home=<files>/jre libjvm=<…>`。
   - `libjvm=` 显示 `libjvm.so (jniLibs)` 表示走的是从 APK 裸名映射那条路；显示绝对路径表示走的是解压兜底。
2. **run probe main** —— 起 VM 后跑 `top.next.strata.probe.Probe`。
   - 期望：界面出现 `runMain rc=0` 与一份报告，其中包含 `hello from <版本>`、`os = Linux …/aarch64`、`NPE handled, signal chain is alive`、`done`。
3. **load sample plugin** 与 **present one frame** —— 确认 M1 的呈现闭环在 JVM 起来之后依然工作（JVM 装上信号处理器后最容易在这里翻车）。

## 4. 判定标准

| 现象 | 结论 |
| --- | --- |
| `rc=0` + probe 报告完整 | M2 引导通过 |
| `rc=-7`（`STRATUM_E_IO`） | 两条布局都没找到 libjvm：检查 APK 里 `lib/arm64-v8a/libjvm.so` 是否存在，以及 `jniLibs` 是否被压缩 |
| `rc=-8`（`STRATUM_E_PLATFORM`） | `JNI_CreateJavaVM` 失败：看 logcat 里 HotSpot 自己的报错（通常是 modules 路径或 signal 冲突） |
| 进程在 boot 后立刻死掉 | 信号链问题：确认 `libjsig.so` 在 APK 里，且日志里出现 “libjsig preloaded” |
| 报告缺失但 `runMain rc=0` | `user.home` 不是可写目录：查注入的 `-Duser.home=` 是否等于 `files/` |

## 5. 日志

```sh
adb logcat -s strata:V JVM:V AndroidRuntime:E
```

要抓的三行：`JRE <dir>, libjvm <path>`、`libjsig preloaded`、`bootJvm rc=`。
