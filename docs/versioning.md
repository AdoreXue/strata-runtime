# 版本号规则

Strata 的 APK 版本号由三部分组成，规则固定在 CI 里，不靠人工维护。

## 规则

| 字段 | 形态 | 来源 |
| --- | --- | --- |
| 里程碑基名 | `0.1.0-m2` | 仓库根目录的 `VERSION` 文件（手改，随里程碑推进） |
| `versionName` | `0.1.0-m2.<sha7>` | `$VERSION` + 当前提交短 sha |
| `versionCode` | `10000 + GITHUB_RUN_NUMBER` | workflow 运行号，严格递增 |

`versionCode` 从 10000 起跳，不占用未来的号段；每次跑 `build.yml` 都变，所以后出的包一定压得住先装的包，设备上直接覆盖安装即可。

## 落地位置

- `VERSION`：唯一需要人工改的地方。进入 M3 就改成 `0.1.0-m3`。
- `app/build.gradle.kts`：读 `STRATA_VERSION_NAME` / `STRATA_VERSION_CODE` 环境变量；本地不带变量构建时退化为 `VERSION` 里的字符串与 `versionCode = 1`，这样离线编译不会因为缺变量失败。
- `.github/workflows/build.yml`：`compute version` 步骤算好两个变量写进 `$GITHUB_ENV`；`report apk` 步骤用 `aapt2 dump badging` 断言 APK 里确实是这两个值，防止出现「CI 算了但 Gradle 没吃」的哑火。
- `MainActivity`：界面第一行显示 `strata <versionName> (<versionCode>)`，装完一眼能看出跑的是哪次构建。

## 为什么不用别的做法

- **手工改 versionCode**：容易忘，忘一次就装不上（`INSTALL_FAILED_VERSION_DOWNGRADE`）。
- **用提交数**：数字不好读，也不能反映里程碑。
- **纯 semver `0.2.0-alpha.N`**：里程碑信息丢了，而 M0–M5 的口径是这个项目当前的沟通基础。
## 签名必须固定（否则 versionCode 再大也装不上）

versionCode 只解决「降级」这一半。Android 覆盖安装还要求**同一个签名证书**。
AGP 默认用 ~/.android/debug.keystore，而每个 GitHub Actions runner 都是全新环境，
那份 debug key 每次现生成——于是每次构建的证书指纹都不同，设备会拒绝覆盖安装
（INSTALL_FAILED_UPDATE_INCOMPATIBLE，界面表现和「版本相同」一样都是装不上）。

修法：把签名 key 提交进仓库 app/strata-debug.keystore（store/key 密码都是 android，
alias androiddebugkey，仅为开发期 debug 用途），app/build.gradle.kts 的
signingConfigs.strataDebug 指向它并同时挂到 debug/release 两个 buildType。
证书 SHA-256 固定为 70BDA29C5AFA5458B1003D71E9C2076B9E156B2735D9633C70738FEC6676ED44；
CI 的 report apk 步骤会用 apksigner verify --print-certs 断言这个指纹，
防止哪天 runner 又退回随机 debug key。

注意：固定 key 之前装过的旧包（随机签名）无法被新包覆盖，需要**先卸载旧 Strata 一次**，
之后所有构建共用一个证书，versionCode 递增即可无缝覆盖。
