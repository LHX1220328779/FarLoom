# FarLoom dev411 — 非 Qt 开发试用

本次首次仓库分发面向 Ubuntu 22.04 amd64，保留普通 `farloom` 和桌面入口，包含 React/Tauri 壳、Rust core/Host/controller、原生 SDL viewer、Sunshine 与所需资产及私有媒体库。它是个人开发试用，不是完整功能、性能或正式发行验收通过声明。

安装包版本 `0.1.0-4~dev411`，大小 **39,824,812 字节**，SHA256 **`10c1ef0051f6bdb5b791806f94e1a4ae4e5fafdbd2360ba249ec0e880c291ce3`**。这是原冻结包，没有把后来的文件传输或新 Rust 更新器挂入此版本；dev411 本身不能据此宣称已经支持本次新签名更新流程，后续统一包另发新版本。

构建、三个产品 ELF 与 26 个私有库的加载解析、入口脚本语法、桌面文件与包结构已检查；没有 Qt 运行库、旧 service/viewer/console 或隐式旧程序回退。真实配对、画面、键鼠、声音、故障恢复与实体异网仍按分项实测记录，未以安装包替代实测。当前 viewer 是 H264/HEVC SDR 4:2:0 软件解码；硬解、HDR、AV1、4:4:4、完整中文 IME、剪贴板、文件传输、显示切换和完整高档性能不在本次完成声明内。

## 从仓库拉取并校验

先从本 tag 的源码检出执行 `packaging/fetch-release.sh desktop-dev411 /一个尚不存在的私密目录`。脚本通过 HTTPS 获取签名校验清单，以源码中固定 Ed25519 公钥验签，然后下载 deb 和安装工具并逐文件校验。源代码归档、完整许可证补充归档也在同一 Release；无需将开发机的整个 build 目录复制到主控。

在每台设备自己的桌面用户会话下正常退出 FarLoom，保留该端现有原版本包和身份，再执行：

```sh
cd /已校验的下载目录
./deploy.sh prepare /该端已保留的原版本.deb /该端新建的私密备份目录
./deploy.sh install /该端新建的私密备份目录
farloom
```

`prepare` 检查原包版本和当前系统安装版本相符，并以 0700 目录保存包及用户配置/数据/状态；`install` 只通过系统 apt 请求授权，不自行启动产品。普通路径为 `/usr/bin/farloom` → `/opt/farloom/bin/farloom-workbench`，Sunshine assets 安装到 `/usr/share/farloom/sunshine`，不能把任意解包目录当作完整可运行 Host。独立配置须在备份与启动时使用同一真实绝对 `XDG_CONFIG_HOME`。两端不交换身份，不修改 ToDesk/RustDesk、Tailscale 或网络，不使用旧 cap-drop ALL 试用环境。

回退先退出试用 FarLoom，然后执行 `./deploy.sh rollback /该端私密备份目录`；恢复该端原包和配置，并把试用数据留在备份下 `after-trial/`。这是用户主动回退，不是新程序隐式调用旧 Qt。原 dev342 回退包没有随本 Release 公开，使用该端已保留原包。

## 来源、签名和许可

本 tag 包含对应冻结候选的非 Qt 产品源码与纯 C Moonlight common-C/ENet/nanors；Sunshine 同源补丁、构建输入记录及许可证随来源归档提供。manifest 和 SHA256SUMS 使用新 Ed25519 发行链签名，公钥随源码固定，SPKI DER SHA256 为 `d8181b87131c082bd83e1c3e893dfc7da80fbf9913b23e93d45b1a1991b826a6`。签名证明资产来源与完整性，不代表软件已通过实体或正式验收。

冻结 deb 的 dlopen2、dlopen2_derive、selectors 原来只有许可证声明、缺少独立全文；本 Release 的许可证补充归档保留对应上游 MIT/MPL-2.0 完整文本及来源，未声称原包内已经含有这些文本。下一候选会补入包内。冻结二进制含普通源码诊断路径，用于 panic/assert 定位，不是运行查找依赖，也不含用户身份或秘密。开发 Release 设为 prerelease，GitHub `latest` 不会返回它；后续 development 更新通道读取公开 Releases 列表。
