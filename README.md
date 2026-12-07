# 远岚 FarLoom

Ubuntu 桌面非 Qt 开发试用。普通入口使用 React/Tauri 和 Rust，原生 viewer 使用 SDL、FFmpeg、Opus 和纯 C Moonlight common-C，Host 使用 Sunshine。远程视频不经过 DOM。

当前冻结试用版为 **0.1.0-4~dev413**，不是完整验收通过的稳定发行。首次拉取按下列方式固定到 `desktop-dev413`，随后由签名校验脚本下载同一 Release 资产：

```sh
git clone --branch desktop-dev413 --depth 1 https://github.com/LHX1220328779/FarLoom.git
cd FarLoom
bash packaging/fetch-release.sh desktop-dev413 "$HOME/FarLoom-desktop-dev413"
```

阅读下载目录中的 RELEASE-NOTES.md，保留该端原包并执行 prepare/install；不要交换两台设备的身份。本版已集成Rust签名更新器，在软件内检查、下载并由系统授权安装后重开；实际跨Release升级保留配置仍须使用后续更高版本实测。开发 prerelease 不使用 GitHub latest 作为发现入口。

## 源码构建

`make desktop` 构建壳和原生 viewer，需 Node.js 22.12+、Rust、CMake、pkg-config、GTK3/WebKitGTK 4.1 开发包，以及 SDL2、FFmpeg、Opus、OpenSSL 开发包。`vendor/moonlight-common-c` 是纯 C 源，不包含 Qt app。对应 Sunshine 完整同源树与依赖来源记录随 Release 的 source 归档提供，安装时使用签名完整 deb 的 Sunshine 及绝对 assets 路径。当前没有声称在干净机器上完成逐字节可复现构建。

Android 源码和 `make android-check` 保留；它的既有能力不自动移记到新的桌面候选。账号服务仍在 account/。

版本说明见 docs/DESKTOP-UPDATES.md。许可见 LICENSE、NOTICE.md、desktop/viewer/NOTICE.md 和 licenses/release-supplements；Release 中还附确切包与上游库的许可归档。公开源码不包含用户配置、身份、私钥或 QA 现场日志。

本版仅新增旧安装目录迁移：configure时将产品专属的/opt/farloom及bin真实目录规范为root:root/0755，不递归用户数据；四个ELF与签名更新器来自原dev412，真实更高版本内置升级仍需现场验证。
