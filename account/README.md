# 设备目录与可选微信账号服务

设备 ID、临时授权码和永久授权码可独立于微信登录使用。服务继续采用现有 Node.js/SQLite 目录、HTTPS 客户端、Host 内存证书租约和原生媒体协议；服务不传输视频。客户端安装不要求用户安装 Node.js、Sunshine 管理服务或第三方远控账户。

当前源码提供可部署服务，不包含已上线的公共服务地址。未配置服务的客户端允许填写设备 ID 和授权码，在提交处明确说明服务未配置；不提供地址/PIN 退路。正式微信登录尚须外部应用与域名配置，不能把私有身份验证当作微信成功。

## 普通部署

服务端需要支持 `node:sqlite` 的 Node.js、持久化 SQLite 目录，以及双方客户端可访问的 HTTPS 源。运行 `node account/server.mjs`，配置 `FARLOOM_ACCOUNT_DB` 为数据库绝对路径、`FARLOOM_ACCOUNT_ORIGIN` 为无附加路径的 HTTPS 源。服务默认监听 `127.0.0.1:8789`，由已有 HTTPS 反向代理转发 `/v1/`；可用 `PORT` 修改服务内部端口。

没有 `WECHAT_APP_ID/WECHAT_APP_SECRET` 时，能力握手返回 `loginProvider=device`、`devicePairing=true`、`wechatAvailable=false`。设备注册、临时码与永久码均正常提供，微信入口显示未配置。

客户端原生配置只含 `origin`、`providerKind`、可选公共 `caCertificate`；无设备凭据、密码或私钥。`providerKind=device` 使用设备服务，并可接受同一服务随后启用的真实微信能力。正式微信专用配置仍接受 `wechat`，历史隔离验证配置仍接受 `private`，后者不能显示为微信。

配置优先级为启动环境 `FARLOOM_ACCOUNT_PROVIDER_CONFIG`、用户配置目录 `farloom/account-provider.json`、系统 `/etc/farloom/account.json`、安装运行目录 `etc/account-provider.json`。部署者可随安装提供系统配置，用户不需手动填写服务器或 IP。用户文件须 0600；系统文件须 root 所有且不可由其他用户修改，可为 0644。配置不能是链接，HTTPS 源不允许用户信息、路径、查询或片段。TLS 按系统 CA 或显式公共 CA 验证。

## 设备正常流程

1. 启动应用后完成真实服务握手和设备注册，立即持久化本机注册身份；无需微信登录。
2. 点“允许控制本机”，原生 Host 按当前正常生命周期准备配置、屏幕和证书，目录确认可接入后签发首枚临时码。
3. 控制方填写九位设备 ID，选择临时/永久授权码并输入对应码。目录验证指定类别，临时码只在实际签发连接授权后消耗。
4. 控制方生成本次短期 TLS 身份；目录等待 Host 应用租约后才返回主机身份和可达地址。媒体继续核实证书并走现有原生 Viewer。
5. 临时码十分钟有效，刷新会换码。永久码以随机盐 scrypt 摘要保存在设备目录，可跨客户端及服务正常重启使用；设置空值撤销。
6. 正常关闭应用上报离线并清理租约；设备 ID 保留。重开后再次允许控制，永久码仍可连接。关闭本机允许开关正常撤销并停止所属 Host。

`account-identity.json` 只保存服务范围绑定的设备注册信息，不保存登录 session、授权码、grant 或 TLS 私钥。原有设备配置和证书库保留，设备码连接不写入原手动配对库。切换为不同服务仍拒绝悄悄替换注册身份。

## 微信所需外部条件

启用正式微信需要微信开放平台网站应用的 AppID、服务端 AppSecret、已登记回调域名和对应 HTTPS 站点。两项微信环境值须同时提供；AppSecret 仅在服务端。反向代理增加 `/oauth/wechat/callback`，客户端只打开微信官方 `qrconnect`，服务端交换 code 并确认登录后才设置 signed。登录/退出不删除设备注册或永久授权码；同账号目录和同账号连接仍要求真实登录 session。

## 网络与验证范围

目录提供设备发现和授权，不自动打通不可达的媒体地址，当前实现没有通用 NAT 穿透和公网媒体中继。部署需另外提供现有可达网络或适用的媒体转发路径。私有双 NAT 测试的显式 DNAT 地址转换只在测试 carrier 中，未硬编码进客户端，也不能作为公共网络可用的证明。

普通组件检查：`node --test account/device-normal.test.mjs`；Core 定向检查为 `normal_device_pairing_without_login_persists_and_reconnects`。真实 Tauri 双端步骤和结果由候选根目录的运行报告记录，组件测试不替代画面和输入证据。
