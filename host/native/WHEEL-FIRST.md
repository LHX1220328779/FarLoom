# G4 首次单格为何无位移

**保留原 G4 主机候选。** 已用 GTK 3.24.33 上游函数复现“首格零、下一格一”的机制。要把 G4 首格归因于这个机制，还缺同一事件的 XI2 垂直轴值和 gedit 收到的滚动增量。本轮交付只读观察模块和离线回归，没有改动 Sunshine 的发送路径、增加滚轮事件或注入预滚动。

## 证据与适用范围

沿用基线记录的 FarLoom `desktop-dev418`（`ef9470e155511b3b88eaf0db02b21e50c76f3406`）、libvirtualhid `53e1a949fc0784af716b782ddfa6c647cafd1f05` 和 [G4 同设备补丁](zzzzzzzzzzzzzzzzzzzzzzzzzzz-absolute-wheel-device.patch)。[G4 实测](../../../farloom-session-baseline/evidence/physical-20261215-g/wheel-fix2/RESULTS.md)对应的现有 `/tmp/farloom-mouse-wheel.m3kghvp0/sunshine` 已复核 SHA-256 `fe47a0443965a7a43617760f4b3ef1b519b2d9433c27c62b186a41aaa33d131f`。

| 有线记录 | 按动作顺序折算的位移（格） | 窗口观察 |
|---|---|---|
| [G1](../../../farloom-session-baseline/evidence/physical-20261215-g/base1/events.jsonl) 和 [G3](../../../farloom-session-baseline/evidence/physical-20261215-g/native1/events.jsonl) | 各 0、1、0 | 00、02 前移动源 23，滚轮源 22，01 原地滚动 |
| [G4](../../../farloom-session-baseline/evidence/physical-20261215-g/wheel-fix2/events.jsonl#L30) | 0、1、1、1、1、1、3 | 六个单格与一组三格合计九次垂直轴事件，源均为 22。00 前缺移动记录，02、03、05、06 前移动源也是 22 |

同一会话内比较设备号。G4 的 `[22,1,1,0]` 中第二项是 0 号轴模式，第三项只表示垂直滚动轴在事件掩码中。首次按下后的 205 份被控采样中滚动值始终为零。第二次原地滚动到 76.7207515865774 像素。[axis1](../../../farloom-session-baseline/evidence/physical-20261215-g/axis1/events.jsonl) 只有候选与主控预检两条记录，未见 `axis_notch`。

GTK 3.24.33，提交 [8ff9b2f8](https://github.com/GNOME/gtk/tree/8ff9b2f83ff491cbfcbf9b30c706bd917679e7cc)，下列文件均为 LGPL-2.0-or-later。只在临时目录内提取函数做对照。开发机 GTK 包为 `3.24.33-1ubuntu2.2`，被控 gedit 实际加载版本和发行版差异待核。

* [GDK 轴缓存](https://github.com/GNOME/gtk/blob/3.24.33/gdk/x11/gdkdevice-xi2.c#L856-L933)新增或重置轴时清除有效位。首个轴值只建立基准，增量为零。后续取相邻值之差除以 increment。
* [设备变化](https://github.com/GNOME/gtk/blob/3.24.33/gdk/x11/gdkdevicemanager-xi2.c#L974-L998)和[特定顶层窗口进入](https://github.com/GNOME/gtk/blob/3.24.33/gdk/x11/gdkdevicemanager-xi2.c#L2146-L2164)均可重置基准。普通 XY 移动没有滚轮轴时不更新该轴。G4 减少了切换，首次建轴和进入窗口仍可能发生。未采到本次具体重置分支。
* [XI_Motion 转换](https://github.com/GNOME/gtk/blob/3.24.33/gdk/x11/gdkdevicemanager-xi2.c#L1756-L1799)在两个增量均为零时标记平滑滚动停止。[平滑滚动窗口](https://github.com/GNOME/gtk/blob/3.24.33/gdk/gdkwindow.c#L9626-L9632)会过滤模拟离散滚动。[GtkScrolledWindow](https://github.com/GNOME/gtk/blob/3.24.33/gtk/gtkscrolledwindow.c#L3560-L3586)仅在纵向增量非零且允许滚动时按该增量改变纵向位置。用正文高 672 近似实际 page_size，[步长公式](https://github.com/GNOME/gtk/blob/3.24.33/gtk/gtkscrolledwindow.c#L1308-L1313)给出 76.7207515865774 像素，与后续每格吻合。实际 page_size 未直接读取，位移吻合不能单独证明输入类型。

## 低优先离线复算

在项目根目录运行。D 下保留已核对的三个上游源码文件，临时目录回收后可从同一提交的 `gdk/x11/gdkdevice-xi2.c`、`gdk/x11/gdkdevicemanager-xi2.c`、`gtk/gtkscrolledwindow.c` 取本地副本，按文件名平放。脚本校验三项 SHA-256，不下载依赖。

~~~bash
D=/tmp/farloom-wheel-first.SGK2dHSf
N=farloom-office-preview/host/native
G=farloom-session-baseline/evidence/physical-20261215-g
W=$(mktemp -d /tmp/farloom-wheel-replay.XXXXXXXX)
nice -n 18 /usr/bin/python3 -IB "$N/wheel-first-replay.py" --gtk "$D" --work "$W" --evidence "$G"
~~~

[脚本](wheel-first-replay.py)分别输出历史记录和独立函数结果。GLib 数组与 XI2 掩码保留，设备类型和轴数使用最小替身。轴号 3、increment 120、等差样本只用于函数验证。首次、原地、纯 XY 后、显式重置后、再次原地的增量依次为 `0,1,1,0,1`，断言通过。没有向任何显示或设备发送事件。两次复算输出一致，`/tmp/farloom-wheel-first.SGK2dHSf/replay.json` 的 SHA-256 为 `b78486f8503a92a354e424b1524d2b87791d68837f38023b22a2267a8f365bdd`。

## 最小实机判别条件（本轮未执行）

交给独占实机的执行者，在下一次已授权的新连接使用 [G4 轴入口](../../../farloom-session-baseline/physical/office_g/entry.py) 的 `G4_AXIS=1`、`office-g4 --wheel-only` 和上述候选摘要。只需[现有动作](../../../farloom-session-baseline/physical/office_g/axis_trial.py)的前两次同点独立向下单格，第三次移动后单格可作对照。按原有焦点与回收检查执行。轴入口本身没有 GTK 增量，需在专用副本中接入下列观察模块。

[wheel-first-gtk.c](wheel-first-gtk.c) 只观察独立 gedit 活动窗口中正文和滚动容器的 `scroll-event` 信号，保留原处理结果。开发机已在无 DISPLAY、无 WAYLAND_DISPLAY 下编译并通过动态加载与注册检查，模拟程序名 gedit，返回 `init,934538,3.24.33,1`。未启动真实编辑器，尚未验证模块在目标机的加载与事件回调。现有 `/tmp/farloom-wheel-first.SGK2dHSf/wheel-first-gtk.so` 的 SHA-256 为 `d77a7533467cda6b96d944da0dc92911a1b1fdaf755c0872787381af30c1337b`。开发机可用以下命令在新目录复建。

~~~bash
H=$PWD/farloom-dev411-pairing/deps/sysroot/usr/include
T=$(mktemp -d /tmp/farloom-wheel-module.XXXXXXXX)
TMPDIR="$T" nice -n 18 gcc -O1 -Wall -Wextra -Werror -fPIC -shared -Wl,-z,defs   -I"$H/gtk-3.0" -I"$H/gdk-pixbuf-2.0" -I"$H/pango-1.0" -I"$H/cairo"   -I"$H/harfbuzz" -I"$H/atk-1.0" -I/usr/include/freetype2 $(pkg-config --cflags gobject-2.0)   farloom-office-preview/host/native/wheel-first-gtk.c -l:libgtk-3.so.0 -l:libgdk-3.so.0   $(pkg-config --libs gobject-2.0) -o "$T/wheel-first-gtk.so"
~~~

在被控本轮私有目录内放入已核对模块，仅给 [axis_host.py](../../../farloom-session-baseline/physical/office_g/axis_host.py) 的独立 gedit 子进程环境增加 `FARLOOM_WHEEL_OBSERVE='1'`，并把 `GTK_MODULES` 设为 `'gail:atk-bridge:'+str(pathlib.Path('wheel-first-gtk.so').resolve())`。清理前取回该目录新建的 `wheel-gtk.csv`。检查 init 的 PID 和非零钩子编号。scroll 行按 PID、窗口 XID、X 时间毫秒、源、阶段、方向、smooth、dx、dy、stop 排列。按窗口、源和 X 时间与 XI2 对齐，同一滚动可经过 text 和 scroller 两层，不能按行数计格。缺行只说明信号未观测到，不能记为零。

用垂直轴号在 `numbers` 中的索引取 `values`，核实前后同源、同轴、increment 非零，第一格前已有可信且与事件同尺度的累计基准 V0。相对模式查询若只返回固定零或起点未知，首格增量留空。分别计算 (V1−V0)/increment 与 (V2−V1)/increment，结合滚动条位置判别。

| 对齐结果 | 最小结论 |
|---|---|
| XI2 约 +1、+1，GTK 平滑 dy 为 0、+1，首格 dx=0 且 stop=1，位置只变一次 | 支持 GDK 建基准吞首格。进一步区分新建、进入或设备变化需相应事件 |
| XI2 首格已为零，第二格约 +1，基准确实可比 | 优先核查被控输入到 Xorg 的首格，保留当前 GTK 假设为待证 |
| GTK 两格都有有效向下增量，只有第二格位移 | 核查正文到滚动容器的传播、滚动范围及应用处理 |
| 缺轴起点、信号缺失、源不一致或离散方向事件 | 分项保留未测，离散事件按方向判读，不能从空 dy 推断停止 |

本轮没有双机、GPU、配对、测试网络或产品验收。主机首格修复、双端返画和正常输入回归仍未验。
