# 远岚 FarLoom

Android 手机或 Ubuntu 电脑控制已获授权的 Ubuntu 桌面。两端共用 Tauri 2、React 和 TypeScript 工作台，采集、编解码和输入在原生会话内运行。

这是开发源码。桌面 dev380 在私有双 NAT 完成 1080p60 键鼠回归。应用启动后检查更新，用户可在工作台内下载并授权系统安装。实体异网和正式发行仍待验收。 [桌面更新](docs/DESKTOP-UPDATES.md)

## 开发

- 工作台网页资源可用 `npm ci --prefix frontend/workbench` 和 `npm --prefix frontend/workbench run build` 构建。
- Android 源码检查用 `make android-check`。编译需要 JDK 17、Android SDK 37、Build Tools 36.0.0 和 NDK 29.0.14206865。用 `python3 -I android/restore-deps.py` 校验恢复固定上游静态库，再从 `android/source` 运行 `./gradlew :app:assembleNonRootDebug`。
- Ubuntu 工作台、原生查看器和被控端的构建配方在 `desktop/workbench`、`desktop/native` 和 `host/native`。完整开发包使用固定原生依赖和 RC7 运行时，由 `packaging/build-workbench-deb.py` 组装。纯源代码检出可先运行工作台资源构建和源码测试。
- 设备目录服务位于 `account/`。部署需要配置身份服务，客户端也可使用已可达的设备地址配对。 [账号服务](account/README.md)

[许可与上游](NOTICE.md)
