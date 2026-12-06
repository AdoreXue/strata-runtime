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
