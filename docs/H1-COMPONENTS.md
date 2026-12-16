# H1 组件与补丁来源

本次根目录整合保留已有组件和补丁，没有引入新的媒体框架。适用的当前候选平台为 Ubuntu 22.04 amd64 X11。版本依据现有依赖清单和本地候选，构建通过不表示实机验收通过。

| 组件 | 来源与版本 | 许可与采用依据 |
| --- | --- | --- |
| 工作台 | FarLoom dev418 加本地 H1-r2 改动，React/Tauri 依赖见 package-lock.json 和 Cargo.lock | 原创整合代码 GPL-3.0-or-later，各依赖保留自身许可；提供自有授权、设备和停止入口 |
| Viewer 通信 | Moonlight common-C f900dd4767759c7b9d0e93bcea666b55c69ea62f，vendor 内保留源码及本地 InputStream.c 文本调整 | GPLv3，ENet 与 nanors 的各自许可在源码内；复用成熟媒体与输入协议 |
| Sunshine | LizardByte/Sunshine 63d35f702ee9e362e43263742981836ec0710384，子模块由 host/native/dependencies.json 锁定 | GPLv3，libvirtualhid 等保留其上游许可；H1 运行时继续用已有 G5 滚轮修复构建 |
| SDL | libsdl-org/SDL release-2.32.10，加 desktop/viewer/sdl2-2.32.10-fcitx4.patch | zlib 许可，候选内 SDL2-LICENSE.txt；兼容已授权桌面的 Fcitx4 中文输入 |
| 滚轮修复 | host/native 中 absolute-wheel-device 与 x11-detent 补丁 | 按被修改 Sunshine/libvirtualhid 文件原许可分发；解决真实 GTK 编辑器首格滚动问题，原 G5 实测留本机 |
| FFmpeg、Opus、私有兼容库 | 完整运行时的 manifest、许可目录及原 release 对应源码 | 以实际选用构建和链接方式的许可为准，不能把已安装二进制当作新引入的无来源组件 |

[总体许可](../NOTICE.md) · [Viewer 许可说明](../desktop/viewer/NOTICE.md) · [Sunshine 重建](../host/native/README.md) · [锁定上游与依赖](../host/native/dependencies.json)

GTWall 历史适配源保留在功能开关之后。专有安装器、提取资源与授权材料不入库，也不进入当前 H1 双端包。当前没有足以采用厂商画面和键鼠传输接口的公开许可依据，继续交付自有两端。
