# 远岚 FarLoom

Ubuntu 桌面非 Qt 开发试用。普通入口使用 React/Tauri 和 Rust，原生 viewer 使用 SDL、FFmpeg、Opus 和纯 C Moonlight common-C，Host 使用 Sunshine。远程视频不经过 DOM。

当前冻结试用版为 **0.1.0-4~dev411**，不是完整验收通过的稳定发行。首次拉取按下列方式固定到 `desktop-dev411`，随后由签名校验脚本下载同一 Release 资产：

```sh
git clone --branch desktop-dev411 --depth 1 https://github.com/LHX1220328779/FarLoom.git
cd FarLoom
bash packaging/fetch-release.sh desktop-dev411 "$HOME/FarLoom-dev411"
```

阅读下载目录中的 RELEASE-NOTES.md，保留该端原包并执行 prepare/install；不要交换两台设备的身份。dev411 没有本轮新增 Rust 更新器，后续更新能力另版交付。开发 prerelease 不使用 GitHub latest 作为发现入口。

## 源码构建

`make desktop` 构建壳和原生 viewer，需 Node.js 22.12+、Rust、CMake、pkg-config、GTK3/WebKitGTK 4.1 开发包，以及 SDL2、FFmpeg、Opus、OpenSSL 开发包。`vendor/moonlight-common-c` 是纯 C 源，不包含 Qt app。对应 Sunshine 完整同源树与依赖来源记录随 Release 的 source 归档提供，安装时使用签名完整 deb 的 Sunshine 及绝对 assets 路径。当前没有声称在干净机器上完成逐字节可复现构建。

Android 源码和 `make android-check` 保留；它的既有能力不自动移记到新的桌面候选。账号服务仍在 account/。

版本说明见 docs/DESKTOP-UPDATES.md。许可见 LICENSE、NOTICE.md、desktop/viewer/NOTICE.md 和 licenses/release-supplements；Release 中还附确切包与上游库的许可归档。公开源码不包含用户配置、身份、私钥或 QA 现场日志。

首次主控若缺原版发行包，可使用Release中先保存并核验的first-install.sh在主控本端生成同版本dpkg-repack恢复包，另行备份用户配置后再系统授权安装。恢复包仅留本机，不上传；未核验备份前不安装。GitHub下载资产名使用点号（如0.1.0-4.dev411），包内Debian版本仍是0.1.0-4~dev411。
