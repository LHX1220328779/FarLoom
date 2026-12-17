# H1 真实办公复跑

在两台已授权 Ubuntu 的实际登录 X11 桌面执行。测试前核对双方空闲、实体屏、管理连接与当前网络授权，并以本轮实测状态为准。

## 入口

- 普通办公基线：`build/office-trial-20261217-h1-r6b`。
- 高帧率定位：`build/office-trial-20261217-h1-r8-diagnosis`，最新结果见 [docs/H1-R8.md](../../docs/H1-R8.md) 与后续记录。
- 主控与被控分别使用对应包内的 `controller` 和 `host`；先运行 `--check`，配置由已有 `FARLOOM_ACCOUNT_PROVIDER_CONFIG` 或原配置目录提供。
- 普通启动走已配置的 Tailscale；本轮有线窗口确认就绪后再加 `--path wired`。可用 `timeout --signal=TERM --kill-after=5s 900s ./host` 限定会话时长，主控改为 `./controller`。

## 办公操作

1. 将被控端真实文档和 `measurements.csv` 复制到私有测试目录，用编辑器打开副本，保留 PID、路径、字号和显示模式。
2. 被控开启允许控制，主控从正常表单输入本轮设备 ID 与临时码；记录提交至首张可读画面的时间。
3. 核对小字、指向、点击、拖选、首格滚轮、中文/英文输入、快捷键、保存和重开，记录主控返画与远端应用结果。
4. 保持原编辑器、文档和授权，仅中断产品媒体/控制约 6 秒；管理 SSH 与目录服务保持在线。恢复后记录首张可读新画面与首次有效操作。
5. 按住按键或拖选时由被控关闭允许控制，核对键鼠释放、传输停止、旧会话失效，以及重新授权后的新连接。

## 工具与回收

只读预检使用 `farloom-session-baseline/evidence/physical-20261215-present/snapshot.sh`；短断工具为 `farloom-office-lab/wired-firewall.py`，按本轮实际接口、地址对和端口限定范围。结束后由被控关闭允许控制，双方正常退出，核实本次启动的 Workbench、Viewer、Sunshine、播放器和临时规则均已回收，报告端口、配对与 GPU 已释放；保存副本与结果。
