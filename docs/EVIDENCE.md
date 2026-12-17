# 实测与复跑证据索引

本页可随源码上传，原始资料保留在 /home/lhx/FarLoom 本机。历史记录只支持它实际覆盖的版本、网络和观察方式。根目录 [基线](../基线开发方案.md) 与 [历史架构复审](../ARCHITECTURE-REVIEW-20261216.md) 可继续查阅。

| 记录 | 本地位置 | 支持的结论与限制 |
| --- | --- | --- |
| H1-r2 双端 | farloom-office-preview/build/office-trial-20261216-h1-r2 | 自有双端已构建、打包、解包自检，没有本版双机验收 |
| 根源码重建 | build/office-trial-root-20261216-r2 | 前端、工作台、Viewer 从根源码构建，双端打包解包与 --check 通过，未实测 |
| H1-r3 | build/office-trial-20261216-h1-r3 | 得焦、超时、恢复改动后重建双端，61 项 Rust 测试及两项查看器输入回归通过，真实办公和性能待验 |
| H1-r4 | build/office-trial-20261216-h1-r4 | 跨短暂重连保留预算，双端重建解包和核心 42 项既有测试通过，真实办公和性能待验 |
| H1-r5/r6/r6b | build/office-trial-20261217-h1-r6b 与 build/office-real-20261216-h1-r5 | 真实中文、同文档6秒短断后可读画面与输入、保存重开、停止释键；外层有线。恢复时刻与无效第一轮见 H1-R6.md，11档未验 |
| r6 实拍定位 | 上述实机目录的 video-120-r6-* | 同UVG120比较FFplay/mpv与直接/区域复制读屏，提交和内容分开，不是300秒实体验收 |
| r6b 小窗诊断 | 上述实机目录的 small-r6b-100s 与 cleanup-small-r6b.json | 获准三分钟，总占用117.53秒，1280×720客户区、1080p60流、100秒首次内容P05为38，未达目标；真实输入已保存，产品与输入已清理 |
| r7/r7a 呈现候选 | build/office-trial-20261217-h1-r7a-candidate 与 docs/H1-R7.md，r7原包保留 | 构建、输入回归和双端自检通过。r7a另获三分钟小窗，确认SDL接受60Hz同步；观察器提前退出，48个完整秒内容P05为42，未达标，稳定收益和输入代价未证实 |
| 整理前快照 | farloom-office-preview/build/office-h1/before 与 handoff.* | 原模型改动归属和回退现场，原产品 .git 也保留 |
| G5 办公 | farloom-session-baseline/evidence/physical-20261215-g | 有线实际编辑、滚轮、中文、保存重开和主动停止，具体操作及产物见各记录 |
| 300 秒实拍 | farloom-session-baseline/evidence/physical-20261215-d | 相关 1080p30 可见新帧 P05 为 27，提交计数约 30、不同刷新计数约 29，三者分开解释 |
| 呈现定位 | farloom-session-baseline/evidence/physical-20261215-present/rates | official 为 Moonlight 对照，test-120-3 读回 P05 约 76，观测会干扰提交；preswap 对应 retire 第 11 轮，第 13 轮缺实测 |
| 旧恢复 | 上述 rates/recover-3 | G5 Viewer 暂停约 500 毫秒和重新取码，未证明 H1 原会话短断恢复 |
| 网络路径 | farloom-office-lab/runs | 按两端接口及媒体实际流量判定网络场景，旧 Tailscale 热点预检曾走有线 |
| 上游研究 | 技术调研与实测记录.md | 带版本和来源的历史研究，当前采用前需按具体问题核对上游 |

既有只读预检脚本为 farloom-session-baseline/evidence/physical-20261215-present/snapshot.sh，依赖本机 physical/remote、X11 会话和机器地址。看门入口为 farloom-office-lab/wired-firewall.py，需要被控管理员开启临时 nft 窗口，退出后确认 Removed 并复查规则及产品进程。r6 已通过该工具的受限单次 socket 触发真实6秒断流，本次内存调用按实际Tailscale媒体地址和接口限定范围，原工具默认有线参数不能直接套用。具体记录见 [r6](H1-R6.md)。

复跑办公使用 [H1 正常入口](../packaging/office-trial/H1.md)，在真实编辑器打开项目文档和 CSV 的副本。保留同一应用进程与文档，记录短断前后首张可读新画面、首次有效点击键入的返画、被控停止及释键结果。保存副本并重开核对，结束关闭允许控制并退出双方。所有临时资源按本轮实际创建情况回收。

视频按 [验收细则](ACCEPTANCE.md) 逐档连续 300 秒，以实体可见新内容统计每秒和 P05，缺帧秒保留为零。短窗和内部提交用于定位，不能据此宣布性能达标。缺硬件模式、未获授权网络或观测条件不足时逐项注明。
