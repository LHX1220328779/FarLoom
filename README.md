# 远岚 FarLoom

FarLoom（远岚）用于已授权设备之间的跨网络远程办公。目标是在真实 Ubuntu 桌面上看清小字、键鼠准确跟手、短断线后恢复，并让被控端随时结束会话，同时完成全屏实拍高帧率验证。

## 当前状态

- 源码、构建脚本、离线依赖和实验资料统一位于 `/home/lhx/FarLoom`，当前分支为 `integration/h1-root-20261216`。
- H1 自有双端已在两台真实 Ubuntu X11 桌面验证设备码首连、中英文编辑、拖选、滚轮、保存重开、6 秒媒体短断恢复和被控停止释键；该轮 Tailscale 外层走有线，仅作诊断。
- 高帧率呈现定位记录在 [docs/H1-R8.md](docs/H1-R8.md)，后续轮次记录在 `docs/H1-R9.md` 等新文件。11 个必达档 300 秒、4K120 和三类异网尚未通过，正式口径见 [开发目标与验收](DEVELOPMENT_CONSTRAINTS.md)。
- 旧独立预览、重复源码、旧候选和下载缓存已清理。Orca 与 Git 工作区记录中，FarLoom 只保留当前 `/home/lhx/FarLoom` 工作区；开发历史保存在该仓库提交和 Orca checkpoint 记录中。`build/`、`deps/` 和根内少量复跑辅助由 Git 忽略，产品源码、脚本和文档由 Git 管理。

## 构建与运行

从根目录构建 H1 双端候选：

```bash
bash packaging/office-trial/build-h1.sh "$PWD/build/office-trial-root"
```

脚本默认使用根内 `deps/`、`build/office-h1/` 和 `build/` 中的已打包运行时，也可用 `FARLOOM_DEPS_DIR`、`FARLOOM_BUILD_DIR` 和 `FARLOOM_RUNTIME_BUILD_DIR` 指定其他缓存。用户入口和实机复跑分别见 [H1.md](packaging/office-trial/H1.md) 与 [OFFICE-RUN.md](packaging/office-trial/OFFICE-RUN.md)。

## 目录

| 路径 | 内容 |
| --- | --- |
| `frontend/workbench/` | React/Tauri 工作台、授权与设备交互 |
| `desktop/` | 连接控制器、SDL/FFmpeg Viewer 与文件等桌面模块 |
| `host/`、`account/` | 原生 Host、Sunshine 补丁与 HTTPS 设备目录 |
| `packaging/`、`vendor/`、`tools/`、`lab/` | 打包入口、依赖源码/许可、工具和实验代码 |
| `docs/` | 当前实测记录 |
| `build/`、`deps/` | 本机构建缓存、打包运行时和离线依赖（Git 忽略） |
| `farloom-*/`、`gtwall-*` | 保留的少量本机测试辅助与参考资料（Git 忽略） |

## 开发与文档

- [开发与协作指引](AGENTS.md)
- [开发目标与自主原则](DEVELOPMENT_CONSTRAINTS.md)
- [当前基线与实测索引](基线开发方案.md)
- [当前高帧率定位](docs/H1-R8.md)
- [原生宿主说明](host/native/README.md)
- [来源与许可](NOTICE.md)
