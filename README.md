# 远岚 FarLoom

从 Android 手机或另一台 Ubuntu 电脑控制已登录的 Ubuntu 22.04 桌面。电脑端从「我的设备」连接同账号电脑，或在「远程协助」中输入设备 ID 和临时或永久授权码。通过可达地址和一次 PIN 配对也可使用。手机会话使用当前系统输入法，并提供鼠标、办公快捷键和画质工具。 [电脑端连接](docs/PAIR-AND-CONNECT.md) [Android 使用说明](android/README.md) [交互规范](docs/INTERACTION.md)

两端共用 Tauri 2、React、TypeScript 和 Tailwind CSS 工作台。Ubuntu 被控端原生采集和编码。主控端原生解码、绘制远程画面并处理音频和输入。 [架构与目录](docs/ARCHITECTURE.md)

后续产品开发禁止 Qt，范围包括 Widgets、QML、QtCore、QtNetwork 和 PyQt/PySide，也包括后台服务、媒体桥及外壳内嵌组件。现有桌面控制／媒体实现、构建依赖和冻结包仍有 Qt，属于待迁移；Tauri/React 界面不代表整个产品已无 Qt。迁移优先复用已有非 Qt 的 React/TypeScript、Tauri/Rust 和原生媒体能力，保留个人自用所需的核心远控功能；下列现有构建与历史验证入口不作为迁移完成证明。 [当前开发约束](AGENTS.md#开发原则)

**后续性能目标（2026-12-08）：** 1080p（1920×1080）与 2K（2560×1440）的 30/60/90/120 FPS、4K（3840×2160）的 30/60/90 FPS 为必达项；4K120 持续极限优化。允许实时自适应码率，保持所选分辨率/FPS并同时验证高画质、输入响应及恢复。完整约束见[性能目标矩阵](docs/ACCEPTANCE.md#性能目标矩阵)和[开发规则](docs/DEVELOPMENT-RULES.md#验证与性能)。这是开发与交付要求，不是当前候选已通过的声明。

**最低画质约束：** 后续产品仅保留 1080P、2K、4K，移除低于 1920×1080 的档位、默认值和自动回退，不再安排低档画质开发或正向测试。旧低档配置须提示改选并确认应用后才能连接；小窗口显示与历史报告不受此范围变化影响。具体实现以对应候选的交付记录为准。

**个人自用开发范围（2026-12-08）：** 只围绕高画质、高帧率、低延迟及核心操作正常可用推进；不做边界、安全或专项审计，不以完整竞品/平台矩阵阻塞交付。普通流程通过即可集中提供个人测试包，性能未达项如实保留并继续优化。缩减验证范围不降低11档性能和常用鼠标操作要求；测试包不代表全部目标完成。[开发计划](docs/DEVELOPMENT-PLAN.md) [正常验收](docs/ACCEPTANCE.md) [鼠标操作](docs/ACCEPTANCE.md#鼠标操作验收)

## 当前验证状态

当前非Qt候选已完成配对、基本输入、剪贴板、文件与普通退出的分项隔离验证。2026-12-08的后继候选已通过最低1080p、鼠标事件顺序、持键失焦后返回首点击、右键滚轮及普通重连退出检查；新SDL修复已继承。真实Viewer/Core传输反馈也已在普通双端会话接通。自动码率的Host/Core/UI接线已构建成完整开发候选，软件后端的正常连接、输入及不支持提示通过分项验证，真实硬件调码仍未验；统一个人安装包正在准备。11档实际帧率、完整常用鼠标操作及实体设备体验尚未全部验收。普通流程可用后即可安排个人试用，不等待范围外专项；准确候选以工作区当前交付记录为准，不将不同候选的分项结果合称整包全通过。

### 历史候选记录

以下为对应版本当时的结果，不是当前后续测试清单；历史部署阻断或扩大验证要求不自动继承。

- **Ubuntu amd64 dev401 双缓冲实验** 已完成同包九轮、每轮 300 秒的 4K120 对照。并行 DRI3 三轮呈现 P05 为 119.572／119.473／119.591 FPS，均达标；第二对客户端产品与 Xwayland RSS 增量超过预定预算，整组未通过。较高内存水平也出现在 SHM 和串行 DRI3 中，尚不能归因于并行编码；串行 DRI3 仅一轮，不足以选定默认路径。当时实验保持默认关闭；后续不继承完整故障边界或资源对照计划，按当前个人使用范围选择必要改动。同包实时改码率、断流恢复及常规办公／声音／授权、切屏与画质调整回归已通过；无网卡 Ubuntu VM 中的 dev400→dev401 真实内置更新、PackageKit／polkit／PAM 授权安装、8 个合成配置文件保留及普通用户重开亦通过。公开更新源、实体升级后重连和其他交付缺口仍待验，该历史版本当时未获实机部署通过。[dev401 证据](reports/DESKTOP-401.md) [更新验证](docs/DESKTOP-UPDATES.md)
- **Ubuntu amd64 dev388 性能候选** 已补齐同一包自动模式下 4K60/90/120 的 300 秒观察：呈现 P05 分别为 59.783/88.112/84.431 FPS，前两档通过，4K120 未达到 114 FPS 门槛。60/90 保持主机 62.988 Mbps 目标；120 的四次无收益试降均自动回退。另通过 35 Mbps 限速后的完整自动恢复，约 118.6 秒回到原始 62.988 Mbps 并稳定保持。[五分钟补测](reports/DESKTOP-386.md#dev388五分钟补测与自动恢复)。随后通过三组硬件和一组软件切屏与移除恢复，每组 16 次输入后新返图，以及 H.264 改分辨率后的实际运动验证；加固夹具的像素和查看器生命周期检查。[显示恢复补强与采集原型](reports/DESKTOP-386.md#dev388显示恢复补强与采集原型)
- **dev389–400 DRI3 开发实验** 已进入独立本地包，默认关闭。编码前标记诊断确认旧帧已存在于主机 NV12 输出；dev397 仅等待 DMA-BUF 信号仍有一次倒退。dev398 增加生产者读取同步后，完整五分钟零倒退，原生呈现 P05 105.920 FPS，仍低于 114 FPS 门槛。dev400 增加同包可选 EGL 导入复用，继续核对实际正确性与性能。dev395 默认路径的切屏、改画质及办公／声音／恢复／授权回归，以及隔离 VM 真实升级与合成配置保留已通过，不能移记为新包成绩。dev399／400 另修复内置更新迟到回调打断重试和安装服务退出后卡住，五组隔离更新测试通过。**该历史阶段未向实体设备安装或公开发布新包。** [同步结果与限制](reports/DESKTOP-386.md#dev398生产者读取同步通过一轮内容检查性能仍未达标) [内置更新状态](docs/DESKTOP-UPDATES.md)
- **Ubuntu amd64 dev382 本地候选** 补齐会话菜单焦点与窗口边界，修复 XEmbed 拖动释键及 GTK 浮层裁空视频。宽窄浏览器回归通过；2026-12-05 同一包的私有双 NAT 整套功能 smoke 通过，覆盖鼠标、办公输入、失焦释放、断开、授权码复用与撤销，以及被控端“停止远控”、路由流量和清理。仅计短时功能验证，媒体性能与实体异网验收仍未完成。未发布、未系统安装。[dev382 记录与产物](reports/DESKTOP-382.md)
- **Ubuntu amd64 dev379** 在 1080p60 私有双 NAT 下通过实际鼠标操作与返图、gedit 中文输入、剪贴板发送和失焦释放回归。实体双机的 dev371 空白仍待在新候选上复验。dev367 的 Jammy 安装与升级、dev371 的私有 4K120 五分钟测试各有独立记录。 [dev379 功能记录](reports/DESKTOP-351.md#dev379-会话内键鼠) [实体 dev371 记录](reports/DESKTOP-351.md#两台实体电脑的-dev371-准备与实测状态) [安装与升级记录](reports/DESKTOP-351.md#dev367-ubuntu-2204-安装与最终包回归) [4K120 记录](reports/DESKTOP-351.md#dev371-4k120-五分钟复验与采集定位)
- **Android 共享工作台** 已生成四种 ABI 及通用未签名 APK。x86_64 QA 签名副本通过私有双 NAT 配对、办公输入及恢复。本轮 Tauri 调试包另验了指针轻点、拖动、双指右键、滚轮和本地缩放。实体异网复验及正式签名待完成。 [指针实测](reports/ANDROID-EMULATOR-WAN.md#2026-12-04-会话内指针手势) [APK 与复验记录](reports/ANDROID-RELEASE-ABIS.md#共享工作台发行构建2026-12-03)
- 正式微信扫码、公网穿透与中继部署、实体异网核心流程及同档性能对照仍待验收。UU 用作办公交互参考，CloudPlayPlus 2.0.0 build 100 用作指定性能对照。 [交付状态](reports/WORKSPACE-DELIVERY.md#当前交付判断) [参考基线](reports/REFERENCE-BASELINES.md) [冻结 RC7 记录](reports/RC7-NATIVE.md)

## 开发和复验

以下命令从仓库根目录运行。Ubuntu 构建使用本地已核验的原生依赖和工具链。Android 构建使用 JDK 17 与指定版本的 SDK/NDK。 [Ubuntu 构建与打包](docs/DESKTOP-CANDIDATES.md) [Android 构建准备](android/README.md#源码构建与验证)

```bash
npm ci --prefix frontend/workbench
make workbench
bash desktop/workbench/run.sh
CARGO_NET_OFFLINE=true bash desktop/workbench/build.sh --cuda-sdl

make android-build
make android-release
make android-release-abis
```

日常只做受影响组件的必要构建和正常操作检查。下列是已有工具入口，并非每轮全跑清单；其中旧Qt入口仅为历史参考，不用于新产品。历史收据重算不作为开发前置。

```bash
make test
make native-console-check
make studio-check
make android-check
bash android/tests/run.sh
```

日常复用同机隔离双端，从普通配对走输入、返图、断开重连；不重复网络或安全审计。集中出包后按用户实际两机环境短测。 [桌面候选门禁](docs/DESKTOP-CANDIDATES.md#同一候选的私有门禁) [Android 双 NAT](lab/wan-env/android-wan.md) [验收规程](docs/ACCEPTANCE.md)

```bash
/usr/bin/python3 -IB lab/wan-env/run-workbench-assist-stress.py \
  --build-record build/desktop-deb-379/build.json --gate smoke \
  --resolution 1080p --check-office --output build/wb379-office-replay-01
```

上述命令默认只预检，加 `--execute` 运行。替换为当次候选的构建记录和新输出目录。历史拓扑和扩展检查不再自动运行，只有定位普通使用问题需要时才选择对应工具。 [私有异网工具](lab/wan-env/README.md)

开发约定和优先级见仓库指引。实现及缺口见核心对照表。参考软件和依赖许可见来源声明。 [开发指引](AGENTS.md) [办公功能对照](docs/CORE-PARITY.md) [UI 设计](docs/UI-DESIGN.md) [来源与许可](NOTICE.md)

### 对外发布

个人核心正常流程可用后可先提供开发测试包，并注明尚未完成的性能项；公开发行继续在指定仓库建立独立发布检出，不以安全/边界专项缺失作为阻塞。使用核准的远端 `main` 提交号 `BASE`，并仅在发布检出设置 `git config --local farloom.publicSource true`。在开发仓库审核并暂存允许公开的路径，再投影到发布检出。审核差异并提交为 `BASE` 的直接子提交。 [公开仓库](https://github.com/LHX1220328779/FarLoom.git) [发布与验收规则](AGENTS.md#仓库协作与文档)

```bash
python3 -IB packaging/public-sync.py /绝对路径/FarLoom --base-commit "$BASE"
python3 -IB packaging/public-sync.py /绝对路径/FarLoom --base-commit "$BASE" --verify
```

从经核验的提交创建干净检出完成构建与测试。推送前复核远端基线，普通推送 `refs/heads/main:refs/heads/main`，再比对远端提交号。开发树、实验资料、私有证据、签名和配对材料留在本地。核实远端无任何引用时，可用仅包含脚本 `PUBLIC` 清单维护文件的无父提交作为 `BASE`，两条命令均加 `--initial-root`。 [发布同步脚本](packaging/public-sync.py)
