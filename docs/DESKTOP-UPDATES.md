# FarLoom dev412 — 签名内置更新与非 Qt 文件整合开发试用

本版是 Ubuntu 22.04 amd64 的统一非 Qt 开发候选，包内版本 **0.1.0-4~dev412**，GitHub实际下载资产名 **farloom_0.1.0-4.dev412_amd64.deb**。这是个人试用，未声明完整产品、性能或实体异网验收通过。

包大小 **38,600,596 字节**，SHA256 **77dfad32de20b23a800454be23d0e6829edb1e6fb9a00e4f8687de97ec4751fd**。本版使用新的 Rust 壳与安装 helper，没有覆盖或改变 dev411 冻结包。普通入口仍为 `farloom` 和桌面菜单。发布前权限检查发现初次未公开候选继承了组可写目录/配置，已仅修包内权限；实际deb全成员root属主及非组写权限检查通过，四个ELF内容未变，原失败证据保留。

## 内置更新

Rust 更新器使用固定 `LHX1220328779/FarLoom` 的公开 GitHub Releases 列表作为 development 通道，拒绝 draft 和不匹配的 tag，只在 Ed25519 验签之后按真实 Debian 版本比较。开发 prerelease 不依赖 GitHub latest。清单限定包名、amd64、development、精确版本/tag/下载文件名、字节数与 SHA256；不接受界面指定任意更新源。

应用内检查和下载后，再核包元数据。安装由固定原生 `/opt/farloom/bin/farloom-update-install` 经 pkexec/polkit 请求管理员授权；helper 重新验证签名，在 root 私有暂存内复制并复核包，然后调用系统 apt 安装并核实际版本。活动远控或Host尚未退出时阻止安装，成功后正常重开；没有 Qt updater 或旧服务回退。

dev412 是首个包含这条新更新链的版本。主控旧 dev342 或本机 dev411 首次安装仍使用本 Release 的固定下载与备份入口；安装 dev412 后，下一更高签名版本才可用于完整的产品内升级与配置保留实测。当前单元/打包成绩和已公开 manifest 不等于该闭环已经实测通过。

## 首次安装与恢复

主控无需 GitHub 登录或开发工具链，使用固定tag的HTTPS地址先保存包、脚本、公钥、校验清单及签名，再按交付的固定摘要校验后执行。`fetch-release.sh` 可从源码或与可信公钥同目录使用；它不执行下载的安装脚本。

普通用户先正常退出远岚，再执行：

```sh
bash first-install.sh 0.1.0-4~dev342 /一个新的私密备份目录
```

这条主控命令核当前完整安装状态、版本、amd64 和 `dpkg --verify`。差异保留且停止安装；`dpkg --verify` 不是全面真实性证明。缺 `dpkg-repack` 时通过标准APT请求系统授权安装工具，然后只在该机本地生成同版本恢复deb，核Package/Version/Architecture及关键入口。恢复包有自己的新SHA，不能当作原发行包字节副本，禁止上传。

随后 `deploy.sh prepare` 另行私密备份该用户的配置、数据与状态，完成才 `install`；XDG试用配置在两步保持同一真实绝对根。已安装dev411的另一端用预期原版本 `0.1.0-4~dev411`，也保留其已有原deb和历史快照。两端身份独立，不复制凭据、不修改ToDesk/RustDesk、Tailscale或网络。

安装后用正常 `farloom` 启动。需要显式回退时先退出新版本，再执行 `bash deploy.sh rollback /上述私密目录/backup`，试用数据保留在 `after-trial/`；实际回退演练仍未完成。安装 assets 固定在 `/usr/share/farloom/sunshine`，任意解包目录不等于完整Host安装。

## 实现与验证范围

本版整合 native files crate 和前端已有文件入口，使用原有协议及真实传输调用；未把新界面或下载结果冒充真实文件收发成功。core已完成更新器7项、真实发行签名/deb交叉1项、core16项、TypeScript/Vite/打包及Rust release编译；打包检查新壳/helper/viewer实际加载依赖、入口、策略和元数据，复用未变媒体项。

修正包已在一次私有软件X显示中通过普通入口显示与标准关闭：真实工作台出现，应用与显示进程均exit0、无owned产品残留；没有启动Host、远控或更新操作。该短验不能替代root-owned实际安装环境的更新验证。

仍待实体逐项核验：普通启动关闭、配对与授权、首帧、键鼠、实际文件收发、声音、恢复，以及下一更高版本的真正系统授权更新与重开保留配置。viewer仍为H264/HEVC SDR 4:2:0软件解码；硬解、HDR、AV1、4:4:4、完整IME/剪贴板、显示切换、实时/自动码率和完整高档性能未因本次发布而通过。

## 来源与许可

本tag和source归档包含对应的Rust core/Host/controller/files/updater、React/Tauri和原生viewer源，纯C common-C/ENet/nanors及同源Sunshine/媒体依赖来源，许可归档与包内notices保留。248个已编译Rust crate的实际声明及许可文本已归档，dev411缺的dlopen2、dlopen2_derive和selectors全文已补入新包。

发行Ed25519公钥固定在产品与源码，SPKI DER SHA256为 **d8181b87131c082bd83e1c3e893dfc7da80fbf9913b23e93d45b1a1991b826a6**。签名保护来源和完整性，不代表功能验收。新壳/helper已remap本机源码路径；沿用的Sunshine只含普通源码诊断路径，非运行查找依赖。没有用户配置、身份或私钥进入源码/Release。
