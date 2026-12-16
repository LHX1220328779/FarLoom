# 原生被控端改动

固定上游 Sunshine `2026.914.233613`，提交 `63d35f702ee9e362e43263742981836ec0710384`；其 libvirtualhid 子模块为 `53e1a949fc0784af716b782ddfa6c647cafd1f05`。本目录补丁通过原有已配对、加密的控制通道工作，不增加网络监听、文本旁路或媒体中转。改动沿用 GPL-3.0-or-later。

## 构建与验证

`xrandr-display-slots.patch` 在已配对会话内按输出身份切屏，X11 布局变化通过 RandR 事件驱动采集重建。采集和绝对输入共用输出矩形，不更改显示模式。`x11-frame-buffer.patch` 保留 X11 暂存拷贝，去掉可引用 FFmpeg 输入缓冲时的额外整帧拷贝，不是零拷贝。见[双屏实控](../../reports/UBUNTU-DISPLAYS.md)与[同档性能记录](../../reports/UBUNTU-WAN.md)。

后续 `zz-x11-direct-shm.patch` 在上述基础上省去共享暂存区到帧缓冲的复制：每帧持有独立的 X11 共享存储，由 AVBuffer 引用保留其映射和 XCB 连接。旧 AVBuffer 仍被消费者引用时更换存储，不能覆盖旧帧。共享内存不可用时保留普通 XGetImage 回退。该实现不代表 X 服务器内部或 GPU 零复制；生命周期检查及同档媒体数据见[高画质稳定性](../../reports/HIGH-QUALITY-STABILITY.md)。冻结 RC7 仍是此前实现。

`nvenc-conversion.patch` 和 `zz-native-size-conversion.patch` 只调整 X11 捕获后、NVENC 上传前的 CPU 像素转换。源和请求尺寸相同、使用 HEVC NV12，且请求 1440p60、1440p120 或 4K60 时，未显式配置 `min_threads` 且 FFmpeg 检出至少 16 个可用逻辑 CPU，首个符合条件的会话可用 8 个转换线程；进程内其余会话沿用原值。显式设置 2 也会被保留。转换器初始化失败时释放预算，再用原配置重试。码率、纠错、切片、编码器、缩放滤镜与颜色范围未更改；不需要 CUDA Toolkit。早期同档对照见[原实测](../../reports/UBUNTU-WAN.md)，新增适用范围的 A/B 与逐字节检查见[高画质稳定性](../../reports/HIGH-QUALITY-STABILITY.md)。

`zz-input-release-order.patch` 复用前面的输入生命周期与 XTest 补丁。绝对鼠标模式保留用于右键兼容的 10 ms 左键松开延迟；已收到的松开不能被后继键盘或文字提交超越，因此先取消对应定时器并提交这个待执行的松开。真正仍按住的拖动不会因键盘输入被释放。新左键按下、切回相对鼠标和断开清理也会处理旧松开，避免旧定时器影响下一次拖动或取消定时器后遗留物理按键。

XTest 鼠标只在按钮松开时使用 `XSync`，确保服务器处理该松开后再允许独立键盘连接发送后继输入；移动和按下仍使用 `XFlush`。这不是所有跨设备、跨 ENet 通道的全局顺序保证，也没有加入人为等待。确定性回归提取实际主机处理函数、使用真实任务队列及假的平台输出；真实快速点击/输入和本地往返成本需另做媒体回归：

```bash
python3 -I host/native/tests/input_order.py
python3 -I host/native/tests/touch_reset.py
```

`zz-xtest-horizontal-wheel.patch` 将 X11 后备路径的负水平增量映射到按钮 6，正增量映射到按钮 7，与 evdev 的水平滚轮方向统一。双 NAT 回归在被控 GTK 应用中收到左右两个方向，并在主控读取了对应重绘。 [dev379 证据](../../reports/DESKTOP-351.md#dev379-会话内键鼠)

`zzzzzzzzzzzzzzzzzzzzzzzzzzz-absolute-wheel-device.patch` 修复 Linux uinput 双鼠标设备的设备归属。dev418 固定的 libvirtualhid `53e1a949fc0784af716b782ddfa6c647cafd1f05` 将相对和绝对指针分别创建为两个 evdev 节点，绝对移动已把 `last_motion_device_` 置为 absolute，但滚轮仍固定提交给 relative 节点。G1/G3 记录中 GTK 收到 device 22 的轴、绝对指针来自 device 23，首格漏滚与此路径吻合。补丁给 absolute 节点增加 REL_WHEEL、REL_HWHEEL 及可用的高精度轴码，并将滚轮提交到最近一次移动的节点。按键仍沿原按下设备路由，垂直/水平符号、120 单位遗留刻度累积和高精度原值均保持不变；没有双发、合成额外滚轮事件、改造 XTest 后备或更改输入队列顺序。

`high_resolution_scrolling` 只选择滚轮消息粒度，不能把两个 uinput 节点合并，因此现有配置不能直接规避 device 22/23 的切换。独立 dev418 候选的低成本增量入口如下。它临时补丁化已校验的缓存源码，复制原 96 MiB Ninja 目录后只重编 uinput 后端、其静态库和 Sunshine 链接。脚本无论成功还是失败都会恢复缓存源码；输出仅是独立 `/tmp/farloom-mouse-wheel.*` 目录下的 Sunshine 和构建收据。运行不接触 GPU、网络、桌面或设备。

```bash
cd /home/lhx/FarLoom
/usr/bin/python3 -IB farloom-office-preview/host/native/mouse-wheel-build.py \
  --cache /tmp/farloom-host-build.lfCjVi6a
```

候选不是已验证的 FarLoom 发布件。实机执行者把这一个 Sunshine 文件复制到全新独立运行时 `app/bin/sunshine`，保留其他原版 runtime 文件与 `manifest.json`，记录实际 SHA-256，再用该隔离 Workbench 进程按 G1/G3 顺序复验首格滚轮、原地单格、绝对移动后单格及点击顺序。不要在共享 `app` 符号链接上部署。候选不合适时只恢复这一个文件的已记录原始 D5 哈希 `96cafb7dcf06fd77e60a5b1d77192f99d70d17830b9740ebbc7d21dddc241dcb`，或直接回收新建的试验目录；不需要改配置或其他组件。

`zzz-environment-order.patch` 将 Linux 的 AMD/RADV 环境设置移到启动阶段：如需清理特权环境，先完成清理，再设置这些选项，最后启动 DRM、EGL 和日志线程。原来的覆盖与追加规则保持不变。应用配置的 `env` 仍支持按配置顺序展开变量，并传给启动的子进程；它不再修改 Sunshine 自身的环境，也不污染后续刷新。

`python3 -I host/native/tests/environment_order.py` 检查启动顺序、并发读取期间是否调用全局 `setenv`、变量展开和实际子进程继承。该检查能稳定检出错误的环境写入，不等同于重现或确认历史启动崩溃的根因。

`build.py` 使用 `dependencies.json` 固定的源码、依赖及本地工具链；构建目录与产物保存在 `build/`。默认不编译 CUDA；传入 `--cuda-toolkit` 可启用 GPU 颜色转换和 NvFBC。CUDA Toolkit 仅用于构建，cudart 静态链接；最终用户仅需匹配的显卡驱动，VA-API 与软件编码仍保留。各路径的实际可用性须单独验证。

完整工作台 deb 使用 `--assets-dir /usr/share/farloom/sunshine`，将主机资源放入远岚自己的目录，可与系统 Sunshine 并存。未指定时保留原 `/usr/share/sunshine` 构建路径；出处清单记录实际 `assets_dir`，组包器核对它与安装目录一致。资源路径改变不影响用户目录里的证书、配对或音频恢复逻辑。

`zzzz-cuda-x11.patch` 将 X11 的 8 位 NV12/YUV444 转换接入 CUDA，修正 NV12 取值和输入纹理尺寸，并支持 NvFBC 的输出名称。10 位 X11 保留软件转换；NvFBC 在本机已取得约 119 fps 的五分钟接收/解码提交样本，限自动码率、临时异网载体；不等于 120 个独立内容帧或固定 80 Mbps 验收通过。`zzzzz-live-audio.patch` 经当前会话的加密输入切换电脑音频输出、移动已经播放的应用，并在认证状态接口报告实际结果。手机独立调节本地音轨音量，不要求重新连接视频。

`zzzzzzzzzzzzzzz-lab-x11-dri3.patch` 是显式 `FARLOOM_LAB_X11_DRI3=1` 才启用的实验，默认关闭。仅原生尺寸、8-bit SDR NV12、CUDA 设备及 DRI3/Sync/GBM 能力匹配时选用；从 DRM render 节点的 canonical PCI 身份匹配 CUDA GPU，不打开 modesetting card。每个采集图像独占 GBM buffer／X Pixmap／导出 FD。单独 X Sync 和 DMA-BUF poll 均曾无法消除旧帧；dev398 在两者之后读取目标 Pixmap 的 1×1 像素并等待有效回复，确认生产者读取复制结果后才消费，像素立即丢弃。X 回复与 DMA-BUF 等待各有一秒上限，异常终止采集。

dev398 的完整五分钟轮未观察到内容倒退，但呈现 P05 105.920 FPS 仍低于 114 FPS。逐帧 EGL 导入保留为默认实验路径；dev400 可另设 `FARLOOM_LAB_DRI3_IMPORT_CACHE=1`，对存活池图像保留弱引用及 EGL 导入，每次外部写入同步后重新绑定，过期条目删除，用于同包对照。更早缺少生产者读取同步的缓存和重新绑定版本都出现过内容倒退，不能沿用短轮成绩。GL 合成光标后经自有 RGBA 纹理调用 CUDA 内核直接写 NV12，完成同步先于 NVENC 提交与图像复用。其他格式或初始化能力不符保留原路径；仍缺持续性能达标、完整故障／多屏及 Android 回归，不能据此启用默认。

dev401 新增默认关闭的 `FARLOOM_LAB_DRI3_CONCURRENT_ENCODE=1`，仅用于原生 DRI3 4K120 SDR NV12 HEVC 的并行转换／编码对照。两块独立 CUDA 输出交替使用，一条持久线程最多接受一笔编码；收到匹配当前帧的编码包后才释放该帧的写入权。没有新图时等待编码完成并复用最后提交的图像，改码率前排空，退出先 join，额外输出在 NVENC 资源注销后释放。CUDA 完成状态不确定时连同设备保留资源到进程退出。`tests/test_dri3_encode_worker.py` 覆盖真实 handoff 头文件的顺序、不可变帧、失败与排空；CPU 检查不能代替 GPU 串流结果，实测见 [性能记录](../../reports/DESKTOP-386.md)。

通道检查使用 `tests/dri3_channels.py --checkout <确切源码> --build <确切主机构建> --output build/<新目录> --execute`，在独立 compute 命名空间比较实际 CUDA 对象、生产色彩矩阵、完整 NV12 与 padding。`python3 -IB host/native/tests/test_dri3_lifetime.py` 测试实际补丁提取的 XCB/GBM 生命周期；`python3 -IB host/native/tests/test_dri3_completion.py` 覆盖 CUDA 提交、解除映射、完成等待及清理错误。两者均不启动 GPU。

dev393 起的错误路径会尝试解除映射并排空 CUDA 工作，dev394 另加入 GL 完成检查。失败的转换器不再复用；无法证明完成时，将源图像、纹理、输出 frame 和编码器上下文保留到进程退出，并阻止该进程再次启用 DRI3。这是故障时避免过早释放的策略，不能称为无泄漏恢复。CPU fake 的 16 个生命周期／错误场景通过不代表真实驱动故障注入通过。实测范围见 [实验记录](../../reports/DESKTOP-386.md#dev389392dri3-实验集成与转换改进)。

`zzzzzzz-audio-independent.patch` 进一步将 Linux 手机采集固定在未静音、0 dB 的虚拟输出，电脑播放用独立 PulseAudio loopback 分支。开关只增删该分支，不重建手机采集和视频；电脑输出尊重已配置的音频设备，断开恢复原默认输出。电脑播放初始化失败时保留手机采集，并报告电脑未播放，不能把界面请求当作成功。

`zzzzzzzz-live-bitrate.patch` 在 FFmpeg NVENC 异步编码路径接入可选自动码率：配对 HTTPS 启动参数指定首帧百分比，会话内经现有加密控制通道调整，认证状态接口报告编码器目标。分辨率、帧率和会话保持；其他编码后端不宣称支持实时调整。`zzzzzz-video-pacing.patch` 根据当前编码码率、FEC 和封装预算分批发送，不以旧的固定 800 Mbps 突发。发送预算同时计入每帧至少两个 FEC 校验包及整包填充，避免低码率、高帧率时预算不足而让编码队列反复丢弃 32 帧。网络拥塞时仍可能丢包，目标码率不等于已实测吞吐或呈现帧率。

`zzzzzzzzz-nvfbc-session.patch` 将现有 XRandR 稳定槽位选择接入 NvFBC，按捕获后端实际提供的输出过滤显示器列表；采集返回时附带主机计时，另记录驱动报告的新帧/重复抓取数。驱动的新帧标记也不保证内容发生变化，不将抓取次数当作物理屏独立呈现帧数。NvFBC 仍需当前驱动支持，未改成所有硬件的默认路径。

`zzzzzzzzzz-audio-restore.patch` 在断开时从远控采集输出迁回播放流；会话内主动更换默认输出时保留用户的新选择。恢复不会改物理设备的音量或静音；电脑 loopback 清理失败不会阻止恢复应用输出，并记录实际恢复结果。常规退出、客户端异常退出和服务正常停止分别核对；强制杀死整个进程命名空间不能依赖析构恢复，实机工具必须先正常停止原生进程。

`--prepare` 只下载并解开清单锁定的工具和依赖归档，**不检出 Sunshine，也不准备已有的 `build/native-deps`**。运行前须有匹配清单的源码及子模块，以及[电脑原生构建](../../desktop/native/README.md)准备的 `build/native-deps`。构建器会核对该目录的依赖清单和归档摘要；新机器上生成了不同清单时会拒绝，不能把本机已有缓存条件写成完整自动引导已验证。

以下源码准备命令用于新的空构建目录；已有正在修改的固定检出无需重复执行：

```bash
git clone --no-checkout --no-recurse-submodules \
  https://github.com/LizardByte/Sunshine.git build/sunshine-host-native
git -C build/sunshine-host-native checkout --detach 63d35f702ee9e362e43263742981836ec0710384
git -C build/sunshine-host-native submodule update --init --recursive -- \
  third-party/build-deps third-party/glad third-party/libdisplaydevice \
  third-party/libvirtualhid third-party/lizardbyte-common \
  third-party/moonlight-common-c third-party/Simple-Web-Server
```

`dependencies.json` 逐项记录上述子模块及递归 ENet、nanors 的提交。准备匹配的 `build/native-deps` 后，从仓库根目录执行：

```bash
python3 host/native/build.py --prepare --apply-patches --jobs 4
python3 host/native/tests/run.py
python3 host/native/tests/run.py --integration
python3 host/native/tests/touch_coordinate.py
python3 host/native/tests/touch_reset.py
```

RTSP 建立阶段使用 `rtsp-setup-timeout.patch`：从认证启动请求开始，待连接会话至少保留 30 秒；配置的 `ping_timeout` 更长时沿用其值。每个 RTSP 请求建立新 TCP 连接，慢速路由可能让完整握手超过上游默认的 10 秒。此补丁只调整待连接计时器，不修改已经建立的流的 ping、断线输入释放、认证或加密；中间请求不续期。

回归用隔离 loopback、私有 Xvfb、软件编码器探测和新生成的测试证书，实际执行认证 HTTPS 启动及 AES-GCM RTSP 请求。它先完成 OPTIONS、DESCRIBE 和音频 SETUP，等 11 秒再发视频 SETUP，要求旧版拒绝、新版接受；随后要求新版在 31 秒时已过期，最后认证取消。证书和主机日志只存在隔离 tmpfs；不连接真机或执行完整媒体串流。保留改动前二进制后执行：

```bash
python3 host/native/tests/rtsp_setup_timeout.py \
  --old build/rtsp-timeout/old-sunshine \
  --candidate build/sunshine-host-build/sunshine \
  --bundle build/frame-ref/rc5-final/unpacked \
  --output build/rtsp-timeout/result.json
```

集成检查需要系统 GTK、fcitx 4、Google Chrome 和 Xvfb；优先使用系统 Xvfb，或已有核验目录 `build/lab/verified/xvfb/root/usr/bin/Xvfb`。检查分配私有 Xvfb 显示、D-Bus 会话、fcitx 配置与 Chrome profile，测试目标只包含合成文字，不操作当前桌面或手机。结果保存在本轮 `build/host-text.*/results.json`。

## DRI3 首次发布前的准备事务

DRI3 编码循环等待 capture owner 交付的首张真实图像，不再从编码线程通过继承的 X11 `dummy_img()` 调用 `snapshot()`。首帧等待有界且响应取消/重建；进入该阶段后的转换失败终止当前流，不重新开启启动回退。

`zzzzzzzzzzzzzzzz-dri3-startup-transaction.patch` 为 DRI3 首次采集发布前增加准备事务。capture 线程仍唯一拥有 display、输出选择和后端切换；编码线程在自己的线程内准备真实 device/session，并在失败时先释放候选 display 引用，再交回结构化结果。只有普通 automatic 模式、无其他消费者、未发布且没有采集/转换/编码工作、编码与采集资源的清理均已证实时，owner 才构造一次 SHM。原始配置直接传递，输出名、XRandR 输出标识、根窗口、深度、物理/逻辑几何必须相同；SHM 再失败即终止。成功准备的 session 直接进入实际编码循环，客户端无需重连。

该事务保留可辨识的失败：显式实验模式不重试；运行期/重建不重新进入启动事务；EGL 解除 current、context destroy、terminate、X11 资源释放完成屏障或 FD 关闭无法证实时保留资源并隔离。进入 FFmpeg 硬件上下文、帧池、codec 或 frame binding 后，现有依赖的析构接口无法反馈全部驱动清理结果，因此这些初始化失败也返回 unknown 并隔离，**没有声称它们可安全重试**。隔离不影响非 CUDA 的 VA-API/软件后端；后续 CUDA capture 启动拒绝绕过隔离。10 秒是准备消息的等待上限，不能中断阻塞在驱动 API 内的线程。

无 GPU 回归执行 `python3 -IB host/native/tests/test_media_startup.py` 和 `python3 -IB tests/test_native_media_policy.py`。前者从维护补丁编译生产准备屏障、真实 session 包装函数、完整 AVCodec 工厂和受检 cleanup 方法；仅以 fake 平台 API 注入失败，不加载驱动或启动显示/网络。AVCodec 工厂测试使用本地固定 FFmpeg 头文件（默认 `build/sunshine-host-tools/ffmpeg/include`，可用 `FARLOOM_FFMPEG_HEADERS` 指定），不链接 FFmpeg。CPU 测试及有界编译不代替新候选包的 GPU 故障注入、同屏回退、多会话、切屏与释放实测；旧开发包成绩不覆盖此修改。

## fcitx 4 中文输入

上游 libvirtualhid 的 Linux 文本实现将每个 Unicode 字符转换为 `Ctrl+Shift+U`、十六进制数字、Enter。该序列依赖应用的输入框实现：同一独立 fcitx 会话中，GTK 输入框能够接收，Chromium 文本框会丢失文本。

`sunshine-text.patch` 在 Linux/X11 的原生已提交文本入口接入 `fcitx_text.cpp`。检测到当前用户的 fcitx 4 进程、已加载的 Unicode 模块和有效配置后，使用该模块的实际快捷键，再输入 `0x` 前缀的 Unicode 码点并确认。fcitx 的搜索语法会把无前缀的纯数字按十进制解释，不能仅替换组合键。检测读取用户配置，不修改输入法、全局快捷键或剪贴板；普通实体按键及办公组合键仍走原有输入路径。

本实现：

- 使用原生 `keyboard->submit`，严格检查 UTF-8，不把无效字节和代理项转换为按键。
- 读取 fcitx 的 `Unicode/Key` 配置，支持 Ctrl、Alt、Shift、Super 与单个字母/数字组合；已禁用或未知组合拒绝输入并记录失败。已确认属于 fcitx 4 而模块不可用时，不发送可能触发其他应用动作的猜测组合。
- 首次文本输入记录一次所选后端及探测原因，不记录文字或会话地址。环境要求 fcitx，但会话总线失败、服务未确认或模块不可读时拒绝发送，不静默改发 `Ctrl+Shift+U`；只有明确发现 fcitx 5 服务时才保留其上游行为。
- 配置在该主机进程首次文本输入时读取；运行期间变更 fcitx 或模块快捷键后，需要重启被控服务。
- 每个字符确认后留出 5 毫秒供 fcitx 向 Chromium 异步提交。零间隔事件在实际 Chromium 检查中丢字，因此保留该文本专用间隔；不把它称为零延迟，也不改变鼠标与视频处理。
- 首先完成手机上的中文候选，再发送已提交文字。已有输入法候选与修饰键的冲突继续由 Android 端控制；原生测试检查合成修饰键成对释放。

2026-11-23 的独立 GTK、Chromium/fcitx 检查覆盖普通中文、英文大小写与数字混排、重复字符、90 余字符连续输入、emoji 和 CJK 扩展字符，以及远端输入法启用/关闭状态；8 个适配路径检查通过。同轮保留 Chromium 原路径失败，并确认每次适配输入前后修饰键、X11 键盘映射与剪贴板所有者相同。该结果验证主机模块，不能代替手机到实际应用的端到端验收；Android JNI 的完整 UTF-8 编码也需独立核对。

其他输入法、非 X11 平台以及未测试的办公应用不按此次结果宣称修复。已确认的 fcitx 5/IBus 等环境保留上游文本行为，后续按对应实际输入协议补齐。缺少输入法服务、fcitx 5 服务和未加载模块分支在私有 D-Bus 中验证；真实 Sunshine 进程的后端选择与手机端上屏仍须单独验收。

上游依据：

- Sunshine 固定提交的 `src/platform/virtualhid_input.cpp` 与 `third-party/libvirtualhid/src/platform/linux/uhid_backend.cpp`。
- [fcitx 4 Unicode 模块](https://github.com/fcitx/fcitx/blob/master/src/module/unicode/unicode.c)及 [字符查询解析](https://github.com/fcitx/fcitx/blob/master/src/module/unicode/charselectdata.c)。

## X11 多屏原生触摸

`touch-coordinate.patch` 将原生触摸的显示器内坐标映射到 X11 根桌面内的目标区域，使用根桌面尺寸和当前显示器的偏移与尺寸计算设备 CTM。仅调整当前客户端持有的虚拟触摸设备，通过其实际 libevdev 句柄取得 `/dev/input/event*`，再与 XInput 的 `Device Node` 属性匹配。上游 Linux 的同名搜索可能返回其他客户端的设备，因此触摸屏/触控板节点单独使用句柄查询；笔、键盘、鼠标和手柄节点发现保持原有逻辑。

首个触点、显示器切换和设备尚未就绪后的有界重试会核对映射；同一手势的移动使用缓存，相同 CTM 不重复写属性。切换前取消已有触点；失败时暂停触摸并限频记录，不向未知设备提交，取消后的 MOVE 不会在另一块屏幕重新创建触点。每个新手势重新核对根桌面尺寸，可覆盖手势间的桌面布局调整。手势进行中其他显示器单独改变布局仍须重新开始触摸，不能视为已验证的热插拔支持。

主机仅在 Linux/X11 构建接入该模块，使用已安装的 X.Org XI2 协议头和 `libxcb` 发出可检查错误的请求，不安装全局 Xlib 错误处理器、不调用 shell、不更改显示模式。其他平台保留上游触摸路径。私有 Xvfb 检查覆盖 8224×2466 根桌面中的两个不同尺寸、非零偏移区域，拒绝未知及重复节点，确认其他设备的 CTM 不变，并检查映射缓存和失败重试。另编译实际 libvirtualhid 句柄查询方法验证不同持有者互不混淆。这些检查不产生真实触摸事件，也不代替手机到物理屏的四角、拖动和跨屏验收。

`touch-reset.patch` 补齐保留会话的断线与恢复边界：原先主机只释放键鼠和手柄，未收到 UP 的触摸可能留在保留的客户端对象内，使恢复后的同 ID DOWN 被当作旧触点更新。现在在会话重置及恢复重绑前，向该客户端的触摸与已使用的笔发送 CANCEL_ALL。笔取消沿用上次坐标，不将指针移到桌面原点；其他客户端的设备不受影响。`touch_reset.py` 从当前主机源码提取实际触摸、笔、取消及恢复方法，覆盖 DOWN→断线重置→DOWN→UP、漏掉断线重置后的恢复、首次触点重新核对映射、笔按钮释放及客户端隔离，共 25 项。该回归使用内存设备记录，不宣称覆盖真实断网和输入驱动行为。

## 请求身份与文件授权

`zzzzzzzzzzzzzzzzzzzzzzzz-file-transfer.patch` 将 HTTPS 首请求的精确叶证书绑定到该 Request 的共享所有权及所属连接。`launch`、`resume` 和文件接口使用同一绑定；没有绑定、连接上下文已销毁、认证失败或超过有界身份表容量时拒绝。当前所有这些接口在响应后关闭连接；同一连接后续 Request 没有首请求绑定，明确拒绝，不沿用最后握手者或客户端的 `uniqueid`。

会话构造在原认证锁内重新验证证书与启用状态，并把只读的撤销标记传入 launch、stream 和文件 RUNNING generation。禁用、解除配对、清空配对、账号租约删除或到期会永久使旧标记失效；重新启用、配对或续接创建的新标记不能复活旧请求或旧 generation。RTSP 分派与 stream 启动拒绝失效标记，文件会话清单与选择器排除失权会话。原文件操作及最终提交仍同时检查认证和同一 generation，并保留认证锁／会话生命周期锁与最终 rename 的围栏。HTTP 身份锁只保护查表，认证锁只覆盖短身份决定，不覆盖整个连接或媒体工作。

CPU 集成回归 `tests/request-identity.py` 从给定来源提取完整 HTTPS/socket、TLS verify、launch/resume/make_launch_session、认证变更、RTSP 分派和文件会话方法，链接该来源的生产 `crypto.cpp`，使用私有合成证书。媒体显示、应用启动、stream 建立及 RUNNING inventory 是明确的测试替身；不能据此宣布真实媒体越权已复现或实体授权验收通过。`tests/file-transfer.py` 保留文件协议与生产 Qt 请求的相邻回归。逐请求测试另覆盖 Qt 固定 H1 但连接同 CN 的 H2 时拒绝且服务端未收到 HTTP 字节。

在仓库根目录，以未使用的输出目录重放 32 份补丁并编译检查相关生产文件：

```bash
python3 -IB host/native/tests/request-identity-replay.py --output build/identity-replay-new
python3 -IB host/native/tests/request-identity.py --source build/identity-replay-new/source --output build/identity-tests-new --build-only
unshare -Urn -- bash -c 'ip link set lo up && exec setpriv --bounding-set=-all --inh-caps=-all --ambient-caps=-all --no-new-privs python3 -IB host/native/tests/request-identity.py --source build/identity-replay-new/source --output build/identity-tests-new --run-only'
```

`--qt-client` 可指定刚编译的 `desktop/workbench/tests/file-transfer-client.pro` 测试程序，加入 H1/H2 检查。重放程序复用固定本地仓库与原编译参数，执行正式 `build.py:verify_replay`；不启动全包、GPU、媒体或部署。上述 TLS 检查只在无外网的私有网络命名空间中使用 loopback，是 CPU 认证集成测试，不计为异网产品验收。

响应解析按声明的 Content-Length 完成单响应；已观察到的同批多余字节会拒绝，不保证等待并拒绝未来才到达的尾随字节。文件暂存目录使用 0700；同 UID 的本机写入者仍可篡改其内容，这不属于远端路径输入可以突破的边界，也没有新增针对同 UID 恶意进程的完整性保证。

文件请求的授权围栏同时携带本次 Request 的不可变证书、原授权 token 以及弱 Request/Connection 上下文。初始授权、活动 generation 选择、操作开始和结果/提交阶段都在认证锁内检查原 token；活动 stream 必须持有同一个 token。相同证书重新启用、重新配对或租约更新不能替换旧请求的 token，也不能使旧请求列出新会话的授权。暂存读写与扫描继续在文件模块锁内执行；认证锁和会话锁只覆盖短授权决定、登记/取消及最终 rename，不覆盖长磁盘 I/O。已进入的暂存 I/O 可能在撤销时结束，但结果围栏会阻止交付读取数据，撤销的上传无法发布并会清理暂存。已通过最终围栏的操作以该围栏为完成点，之后才发生的撤销不追溯取消已完成操作。

`tests/request-identity-boundary.py` 在提取的生产代码中只插入可释放调度闸门，不替换授权判断，覆盖取身份后、初次授权后、操作前及最终提交前的撤销/恢复交错，并检查新请求正例、文件字节、发布与清理。闸门差异与真实 TLS 原始结果均写入独立输出目录；旧版可用同一驱动的 `--causal-only` 重现。媒体和 RUNNING 库存仍为明确替身，不能代替产品验收：

```bash
python3 -IB host/native/tests/request-identity-boundary.py --source build/identity-replay-new/source --output build/identity-boundary-new --build-only
unshare -Urn -- bash -c 'ip link set lo up && exec setpriv --bounding-set=-all --inh-caps=-all --ambient-caps=-all --no-new-privs python3 -IB host/native/tests/request-identity-boundary.py --source build/identity-replay-new/source --output build/identity-boundary-new --run-only'
```
