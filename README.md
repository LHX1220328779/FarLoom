# 远岚 FarLoom

FarLoom 用于在已授权设备间远程办公。目标是在不同网络下看清桌面小字，流畅操作鼠标和键盘，短断线后能继续编辑，被控端可以随时结束会话。

## 当前验证状态

当前 H1-r6b 双端位于本机 build/office-trial-20261217-h1-r6b，从本根源码构建、打包并通过解包自检。修复独立 Viewer 未启用本机 Fcitx4 中文输入法，以及恢复期间明确传输错误的处理。两台真实 Ubuntu 已验证正常首连、中文与英文编辑、拖选、滚轮、保存重开、有效授权下 6 秒短断后的同文档恢复和被控停止释键。本轮 Tailscale 外层走有线，只作诊断。公网场景、11 档 300 秒实体帧率及全面兼容性仍未验。[本轮真实结果与限制](docs/H1-R6.md) · [H1 使用说明](packaging/office-trial/H1.md)

在已授权的 Ubuntu 登录桌面，双方解压对应的试用包。被控端运行 `./host` 并开启「允许控制本机」。主控端运行 `./controller`，在「连接对方」输入设备 ID 和临时码。默认路径使用现有 Tailscale 与同一 HTTPS 设备目录。被控端可随时关闭本机访问。 [设备服务配置](account/README.md)

全屏实拍视频目标为 1080p 和 2K 各 30、60、90、120 FPS，4K 30、60、90 FPS 共 11 档稳定达标。4K120 持续优化，可自适应调节码率。每档用两台真实 Ubuntu 和实体屏连续测 300 秒，关闭插帧，逐秒统计首次可见的新内容帧，保留零帧秒，P05 至少为目标的 95%。 [性能目标矩阵](docs/ACCEPTANCE.md#性能目标矩阵) · [鼠标操作](docs/ACCEPTANCE.md#鼠标操作验收) · [网络场景](docs/ACCEPTANCE.md#网络场景)

### 历史候选记录

- G5 有线双机验证了设备码连接、原尺寸画面、点击、拖选、滚轮、中英文编辑、保存重开和被控停止。相关有线 1080p30 实拍连续 300 秒的可见新帧 P05 为 27 FPS，低于 28.5 FPS 目标。 [G5 记录与复跑条件](packaging/office-trial/README.md)
- dev418 调整了设备服务初始化和重新检查时的反馈。dev417 有本机连接、输入、重连和诊断记录。 [桌面更新说明](docs/DESKTOP-UPDATES.md) · [dev417 发行页](https://github.com/LHX1220328779/FarLoom/releases/tag/desktop-dev417)
- dev415 以及更早的私有候选记录了不同环境下的安装、输入和媒体实验。1080p 四档的历史窗口 P05 分别为 29、59、88、117 FPS，各自绑定对应私有构建和观测方式。 [dev415 发行页](https://github.com/LHX1220328779/FarLoom/releases/tag/desktop-dev415)

## 开发和复验

当前目录是源码与 Git 的唯一开发入口。frontend/workbench、desktop、host、account、vendor 和 packaging 均位于本目录。原 farloom-office-preview 完整保留为本地回退现场，历史包和原始实机证据保持原位。[接手和复跑](HANDOFF.md) · [证据索引](docs/EVIDENCE.md)


在本根目录运行 `bash packaging/office-trial/build-h1.sh` 复建 H1。本地工具链、依赖及输出路径见[打包入口](packaging/office-trial/build-h1.sh)。在各自解包目录用 `./host --check` 或 `./controller --check` 检查文件和依赖。按试用说明从正常产品入口实测。

团队可根据实测调整开发顺序，重构或替换界面、协议、媒体链路和测量方法。选型和排障时查阅上游源码与官方文档，核实依赖和许可。 [开发原则](AGENTS.md#开发原则) · [开发参考](docs/DEVELOPMENT-RULES.md) · [待验证问题](docs/DEVELOPMENT-PLAN.md) · [验收细则](docs/ACCEPTANCE.md) · [来源与许可](NOTICE.md)

### 对外发布

个人试用版注明适用条件和未验项。按授权范围发布可分发源码、构建说明及复现步骤，核对版本、依赖、署名与许可。私有配置、身份、签名密钥、配对材料和实机原始资料留在本地。 [FarLoom 仓库](https://github.com/LHX1220328779/FarLoom) · [协作约定](AGENTS.md#仓库协作与文档)
