# FarLoom 开发交接

当前源码入口为本目录。继续按日常办公、有效授权恢复、被控停止和高帧率目标开发。先读 [AGENTS.md](AGENTS.md)、[项目目标](DEVELOPMENT_CONSTRAINTS.md) 和 [当前基线](基线开发方案.md)。最新事实见 [H1-r6](docs/H1-R6.md)，下文历史候选保留供回退。

当前源码另含 [H1-r7 呈现候选](docs/H1-R7.md)，只在显示刷新率与请求 FPS 相近时请求 VSync。该候选构建与两项既有输入回归通过。r7a 补齐正常工作台诊断中的显示刷新率、同步请求和 SDL 返回状态，最新包位于 build/office-trial-20261217-h1-r7a-candidate。另一次获准小窗中确认 SDL 接受同步，观察器约48.52秒提前退出，48个完整秒的内容P05为42，未达60档目标。保留候选，稳定收益与精确输入代价仍未证实，下方 r6b 包保持原样可回退。

[r8 单次同窗定位](docs/H1-R8.md)在新获准75秒窗口内完成，总占用47.693秒并清理。近似共同29秒的源可见、提交前AVFrame、主控可见新内容均值分别59.621、54.931、49.828 FPS，邮箱仅替换2帧。源端短驻留内容更容易在采集后缺失，支持165Hz源显示与60FPS定时采样相位错配；后段仍含合成与观察缺口。私有r8-diagnosis包只加实际内容采样，生产源码未改，未形成性能改善结论。下一项是同负载只改被控已有60Hz实体模式并恢复165Hz的单变量比较，尚未执行，不能沿用已结束窗口。

## 当前试用

本机 build/office-trial-20261217-h1-r6b 含双端压缩包及解包目录，分别运行角色目录内的 ./host 和 ./controller。r6 修复独立 Viewer 的 Fcitx4 启用条件并重建 SDL，保留恢复启动阶段传输错误的有限重试。r6b 保持相同二进制，更新启动提示与包内说明。

两台真实 Ubuntu 已验证正常设备码首连、原生输入法「你好」、英文带空格、文档与 CSV、拖选、滚轮、保存关闭重开，以及6秒媒体短断后的同文档新画面和新增输入，无重新取码。被控停止起187.3毫秒内采到键和按钮释放，Viewer及媒体监听关闭。本轮Tailscale外层走有线，只作诊断。旧凭据主动恢复拒绝、精确单键返画和更多应用兼容性仍缺实测。

同UVG120实拍改用mpv改善被控供帧，区域复制读屏减轻主控观测干扰，但主控新内容12秒短窗P05仍为50，不能用约120的解码或提交宣称达标。被控缺2K/4K实体模式，主控缺独立高速观测，11档300秒、4K120与三类异网仍未验。原始记录留本地build/office-real-20261216-h1-r5，计时、无效第一轮及清理限制见r6说明。

## 目录与历史

- frontend/workbench 是 React/Tauri 工作台，src-tauri/core 管理授权、主机与会话。
- desktop/controller-rust 负责经过主机身份核对的连接，desktop/viewer 是 SDL/FFmpeg 查看器。
- host/rust 与 host/native 管理 Sunshine 及其补丁，account 是 HTTPS 设备目录。
- vendor、licenses、NOTICE.md、各组件锁文件和 host/native/dependencies.json 保留来源、许可与依赖版本。
- packaging/office-trial 是当前自有双端试用入口。android 是保留的独立客户端，本轮没有验收。
- farloom-office-preview 完整保留整合前源码、未提交改动、浅克隆 Git 和本地构建。它已从根 Git 排除，作为回退现场，后续改动写在根目录。
- farloom-session-baseline、各 lab、farloom-dev411-pairing、GTWall 安装包均留在本机。它们包含原始证据、机器配置、缓存或历史候选，未整体上传。按 [证据索引](docs/EVIDENCE.md) 定位。

根 Git 从 dev418 的 ef9470e155511b3b88eaf0db02b21e50c76f3406 继承浅历史，独立分支 integration/h1-root-20261216 保存当前工作。原 .git 没有移动或改写，不改远程默认分支，不强推。整合同时带入先前模型和原开发者的有效未提交改动，不能将这些实现全部归为本次新增。

## 构建和运行

当前工作区可从根目录运行以下命令，产物放在新的空目录。

~~~bash
bash packaging/office-trial/build-h1.sh "$PWD/build/office-trial-root"
~~~

脚本复用本机已有 Rust、sysroot、Sunshine 和完整运行时，从 SDL 2.32.10 原包应用当前 Fcitx4 补丁重建库，缺压缩包则从 SDL 官网下载，不处理身份资料。build/office-h1 中的 cargo、target、toolchain 和前端 node_modules 为指向保留原树的本地缓存链接，构建会更新缓存，已打包历史候选保持原样。可用 FARLOOM_DEPS_DIR、FARLOOM_BUILD_DIR、FARLOOM_RUNTIME_BUILD_DIR 指定其他已有缓存和运行时。查看器在根 build/office-h1/viewer 单独配置，工作台从根源码重新链接。

新克隆先按 [源码构建](packaging/build-desktop-source.sh) 准备 Node、Rust、GTK/WebKitGTK、SDL2、FFmpeg、Opus、XCB、OpenSSL 开发依赖，再运行 make desktop。该命令只构建工作台和查看器。完整 Sunshine、资源及私有兼容库的来源与重建见 [host/native](host/native/README.md) 和 [依赖清单](host/native/dependencies.json)。本机 H1 打包入口需要现成运行时，不能把源码克隆描述成可直接生成完整试用包。

保留 H1-r2 双端包位于 farloom-office-preview/build/office-trial-20261216-h1-r2。分别解压主控与被控包，在两台授权 Ubuntu 22.04 amd64 X11 登录桌面以普通用户运行 ./controller 和 ./host。两端使用相同 HTTPS 设备目录公开配置及已有 Tailscale。host 开启「允许控制本机」，controller 输入设备 ID 和本次临时码。设备目录配置和身份不随包发布，见 [设备目录](account/README.md)。--check 仅检查包文件和动态库。

G5 和 H1 原包保留在旧 build 内。回退前先由被控关闭允许控制，双方退出并确认无残留进程和按键，随后从相应旧包启动。不要混用运行中的两个候选或配对状态。

根源码重建候选位于 build/office-trial-root-20261216-r2，两端名为 FarLoom-dev418-office-h1-root-r2。已从根源码重建前端、工作台和 Viewer，并通过打包、解包及双端 --check。日志在 build/office-h1/root-build.log 和 root-package.log。该候选仍没有真实双机验收。

历史 H1-r3 位于 build/office-trial-20261216-h1-r3。得焦、超时重试及首帧前再次断流改动、61 项 Rust 测试和两项查看器输入回归见 [H1-r3](docs/H1-R3.md)。当前入口为上方 r6b，构建脚本默认版本同步为 r6b。[办公正常入口与回收](packaging/office-trial/OFFICE-RUN.md) 保留真实双机复跑方式。

## 已知事实与待验证问题

H1-r2 已完成构建、打包和解包自检，尚无本版真实双机验收。G5 有线真实编辑、滚轮、保存重开与被控停止有历史记录，相关 1080p30 实拍连续 300 秒可见新帧 P05 为 27 FPS，低于目标 28.5 FPS。

优先确认在同一个编辑器文件副本上首连、短断后的首张可读新画面和首次有效点击键入，以及被控主动停止时释放按键和拖选、拒绝旧会话恢复。首帧提交事件不等于实体可见或可操作，历史 recover-3 是 Viewer 暂停约半秒和重新取码，不能代替真实短断恢复验收。

11 档视频目标及 4K120 持续优化仍需按 [验收细则](docs/ACCEPTANCE.md) 实测。preswap/RESULTS.md 对应 retire 第 11 轮，第 13 轮没有实测证据。读屏本身会影响提交，需用相同 UVG 实拍负载区分供帧、传输解码、呈现和观测开销。

此前根目录整理时没有启动双机，后续 r6 已完成上方真实办公和短断诊断。新的实机仍按当前授权、空闲、管理回传和清理条件执行，不复用旧进程或租约。既有只读预检和本轮受限短断工具的适用条件见证据索引。

## 上传范围

根 Git 保存可分发产品源码、已有补丁、依赖锁、构建脚本、文档和证据索引。缓存、安装包、下载视频、原始录屏和网络记录、私有配置、凭据、配对材料、机器专属 SSH 包装器与 GTWall 专有文件均保留本地并忽略。GTWall 接入仍需厂商支持且明确许可的接口，当前候选使用自有 Workbench。[组件来源](NOTICE.md) · [本轮补丁说明](docs/H1-COMPONENTS.md)

历史 r4 位于 build/office-trial-20261216-h1-r4，重试预算跨短暂重连保留，核心42项测试通过。Rubylight v7.9.4 的版本、平台和许可见 [r4记录](docs/H1-R3.md#h1-r4-与-rubylight-参考) 和 [r6取舍](docs/H1-R6.md#上游与取舍)，没有新增产品组件或配置项。
