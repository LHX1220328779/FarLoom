# 电脑端安装与更新

当前完整开发包面向 Ubuntu 22.04 amd64，包含共享工作台、原生主控、原生被控和私有依赖。无需另装旧版远岚、Sunshine 或 Moonlight。安装使用系统软件包管理器，用户配置、身份和配对仍保存在原用户目录，不随升级覆盖。

从 dev380 起，远岚启动后自动检查更新，保持打开时每小时复查。发现新版本后，工作台显示「查看更新」。在「设置 → 软件更新」也可手动检查。发现的候选会保留至用户处理，已下载或正在安装时保留当前操作。

在软件更新页依次选择「下载更新」和「安装更新」。下载可取消，完整安装包保存在用户下载目录的 `FarLoom/` 中。安装前结束远控并停止本机被控服务，由系统 PackageKit 和 polkit 请求授权。完成后关闭并重新打开远岚。用户配置、身份和配对留在原用户目录。

dev342 等已有完整包可从内置更新源手动检查并直接升级到 dev380。更新源上线时需要同时提供匹配的 `.deb` 和 `desktop-update.json`。两台电脑分别在软件内确认更新。

更新使用包内指定的 HTTPS 清单，核对包名、通道、架构和 Debian 版本；下载大小及 SHA-256 必须匹配，随后检查 `.deb` 内的包名、版本、架构。未发布、网络错误、取消和安装拒绝分别显示，不将取不到更新说成“已是最新”。开发包没有正式发行签名。

公开更新源预留为 GitHub FarLoom Releases 中的 `desktop-update.json`；截至本次开发尚未发布。生成安装包和清单不等于已经上传。发布时将包及清单放在其指定 HTTPS 地址，后续使用相同软件包名和更高 Debian 版本。私有 QA 源可在组包时指定清单地址及独立 CA，不修改系统证书库。

```bash
bash desktop/workbench/build.sh
python3 host/native/build.py --cuda-toolkit build/cuda-toolchain-12.8/toolkit --assets-dir /usr/share/farloom/sunshine --output build/host-deb-345 --report build/host-deb-345/provenance.json
python3 packaging/build-workbench-deb.py --version '0.1.0-4~dev345' --host-build build/host-deb-345 --output build/desktop-deb-345 --download-base 'https://github.com/LHX1220328779/FarLoom/releases/download/desktop-dev345' --notes '优化设备 ID 与临时、永久授权码协助；修复新被控设备的身份持久化；连接前可独立设置分辨率、帧率和码率。'
```

完整包复用固定摘要 RC7 的私有库及兼容控制台，替换工作台、专用查看器和当前全部补丁构建的主机。构建核对源文件、原生产物、运行组件摘要；新包不会修改冻结 RC7 文件。`build.json`、`SHA256SUMS` 和 `desktop-update.json` 与包一起生成。各项实机结果仍以专项报告为准，不将安装包视为任意 NAT 或固定 80 Mbps 已通过。
