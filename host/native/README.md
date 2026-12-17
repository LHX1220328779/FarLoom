# 原生被控端改动

本目录固定上游 Sunshine `2026.914.233613`（提交 `63d35f702ee9e362e43263742981836ec0710384`）及其 `libvirtualhid` 子模块（`53e1a949fc0784af716b782ddfa6c647cafd1f05`），补丁沿用 GPL-3.0-or-later。依赖与子模块提交记录在 [dependencies.json](dependencies.json)。

## 构建与测试

准备匹配清单的源码与 `build/native-deps` 后，从仓库根目录运行：

```bash
python3 host/native/build.py --prepare --apply-patches --jobs 4
python3 host/native/tests/run.py
python3 host/native/tests/run.py --integration
python3 -I host/native/tests/input_order.py
python3 -I host/native/tests/touch_reset.py
python3 -I host/native/tests/environment_order.py
```

构建默认使用本机已有工具链和缓存；`--assets-dir /usr/share/farloom/sunshine` 可将主机资源放入 FarLoom 自有目录。`--cuda-toolkit` 为可选的 CUDA/NvFBC 构建模式，普通构建与 VA-API/软件编码路径保持可用。

## 主要补丁范围

- 显示与采集：输出身份与槽位切换、X11 帧缓冲与共享存储、NVENC 转换、CUDA/NvFBC 支持，以及默认关闭的 DRI3 实验路径和相关生命周期检查。
- 输入与文本：释放顺序、水平滚轮、绝对指针设备滚轮归属、Fcitx 4 原生文本、触摸坐标与断线重置。
- 会话与服务：实时音频、音频恢复、实时码率、视频发送节拍、RTSP 建立超时、请求身份和文件传输授权围栏。

回归和构建细节以 `host/native/tests/` 中的可执行入口为准。
