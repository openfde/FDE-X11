# X11 系统托盘（systray）现状评审与方案建议（2026-11-16）

> 目的：把"托盘图标现在是怎么显示的 / 顶栏那套为什么没放开 / 有没有更好的做法"讲清楚，
> 供决定下一步走哪条路。文中 `文件:行号` 都是当前工作区的实际位置。

## 0. 一句话结论

现在同时存在 **3 套托盘逻辑**，只有"每个图标一个系统悬浮窗"那套是活的；顶栏（systemuiplugin）
那套代码写了一半、入口全被注释，而且**即使把入口打开也收不到图标**——dock 时没有任何 Java 通知，
`updateSystemTrayIcon()` 只在 undock 时被调用（icon 恒为 null）。

## 1. 现状数据流

### A. 活的那条：图标 = 一个 Android 系统悬浮窗

```
X client（托盘应用）建一个 KDE 托盘窗口
   └─ WM: client.c:1834  checkKdeSystrayWindow() 命中 → 跳过托管
        └─ app: android.c:852-865  _NET_WM_WINDOW_TYPE 第一个 atom 的数值 >= 1000 → 判成 SYSTRAY
             └─ Java: Xserver.java:289  X_START_SYSTRAY
                  └─ XWindowService.java:553  updateSystrayAndTip(attr, TYPE_TRAY)
                       └─ 每个图标：WindowManager.addView(TYPE_SYSTEM_ALERT=2024 + FLAG_NOT_FOCUSABLE)
                          + LorieView 渲染该 X 窗口 + TouchInputHandler 转发输入
```

- 渲染/输入：`XWindowService.java:733-800`（`createLayoutParams` 在 `:844-867`）
- 图标增多时由 `rearrangeWindowAttributes()`（`:703-719`）按 30px 步长横向摆

### B. WM 自己的 XEMBED 托盘（半启用）

```
screen.c:117-121     WM 抢注 _NET_SYSTEM_TRAY_S0，owner = screen_info->xfwm4_win
client.c:1837-1841   发现 KDE 托盘窗口 → sendSystrayReqDock(..., screen_info->systray)
                     （也就是 WM 给自己发 DOCK）
window_manager.cpp:1564-1604  处理 _NET_SYSTEM_TRAY_OPCODE
window_manager.cpp:1608-1649  HandleSystemTrayClientMessage：DOCK/UNDOCK
window_manager.cpp:1672-1739  ReparentDockWindow：建 per-icon tray 窗口，把图标 reparent 进去
```

- 托盘条本身（`system_tray` 窗口）被 `window_manager.h:84` 的 `#define SYSTEM_TRAY_ENABLE 0` 关掉，
  所以只有"每个图标一个小 tray 窗口"，没有整条托盘。
- **dock 之后没有任何 Java 回调**：`updateSystemTrayIcon()` 的 3 个调用点
  （`window_manager.cpp:492 / 579 / 1636`）全是 UNDOCK 且 `bitmap=null`。
- WM 里本来有从 `_NET_WM_ICON` 抠图标的代码，整段注释掉了（`window_manager.cpp:1741-1860`）。

### C. 顶栏那套（全注释，从没跑过）

```
SystemUIOverlay.kt:462-473   ACTION_X_UPDATE_SYSTEMTRAY_ICON / START_SYSTRAY_FROM_X 的 receiver 被注释
SystemUIOverlay.kt:527-549   绑定 XWindowService、设置 xserverEventInputer / xserverWindowInjector、startSystray() 全被注释
TopBarLayout.kt:125,225      systemTray LinearLayout（layout_topbar.xml 的 @+id/system_tray）
TopBarLayout.kt:954-1038     updateSystemTrayIcon()：DOCK 加 30dp ImageView，UNDOCK 移除
TopBarLayout.kt:1040-1067    startSystray()：在 systemTray 里放 SurfaceView + windowChanged(surface,...)
X11SystrayLayout.kt          空类（class X11SystrayLayout {}）
```

## 2. 问题清单

| 级别 | 问题 | 位置 | 影响 |
|---|---|---|---|
| P0 | **托盘判定看 atom 数值**：`ATOM type = ((ATOM*)pType->data)[0]; if (type >= 1000)`。atom id 是 intern 顺序，不是语义；同时只看第一个类型 | `android.c:852-865` | 自定义类型窗口（atom id 恰好 ≥1000，比如运行期新 intern 的 `_KDE_…`）会被误判成托盘并吞掉正常宿主；反过来真正的托盘窗口可能判不中 |
| P0 | **dock 没有 Java 通知**：`ReparentDockWindow()` 只在 X 侧 reparent，没有任何 `updateSystemTrayIcon(DOCK, icon)` | `window_manager.cpp:1672-1739` | 顶栏就算打开也永远收不到图标，只能收到 undock |
| P0 | **顶栏交互是死代码**：`setOnTouchListener` 的发送被注释且 `return false`；`xserverEventInputer` 永远是 null | `TopBarLayout.kt:992-1030`、`SystemUIOverlay.kt:532-539` | 图标显示出来也点不动 |
| P0 | **WM 自己既是 tray owner 又是 tray client**：`screen.c:119` 抢了选择，`client.c:1839` 又往这个 owner 发 DOCK | `screen.c:117-121`、`client.c:1834-1843` | 没有 `MANAGER` 广播、没有释放/重抢；桌面上若有别的托盘宿主（如 ukui-panel）会互相踩，行为取决于启动顺序 |
| P1 | **浮层方案每个图标一个系统窗口**：`TYPE_SYSTEM_ALERT(2024)` + 独立 Surface + 独立输入处理 | `XWindowService.java:756-798` | N 个图标 = N 个 window/layer；不随顶栏显隐、盖在全屏应用上、不参与顶栏布局 |
| P1 | **重排只挪 Android 视图、不挪 X 窗口**：`rearrangeWindowAttributes()` 改 `attr.setOffsetX` 后只 `updateSystrayAndTip`，`configureWindow` 仅在 `outOfScreen` 时调用 | `XWindowService.java:703-719`、`:736-742` | 删掉一个图标后，剩余图标画在新位置、X 窗口还在旧位置；点上去 X 会把点击派发给坐标处真正的窗口 → 点错 |
| P1 | `rightAttr` 永不清空 | `XWindowService.java:744-746` | 托盘全关后再出现新图标，仍以旧坐标为基准排布 |
| P1 | `SYSTEM_TRAY_CLICK = 4` 与 `SYSTEM_TRAY_UNDOCK_ALL = 4` 同值；app 侧 `WindowManager` 没有 `UNDOCK_ALL` | `XserverHelper.java:59-65`、`WindowManager.java:104-109` | 将来用 CLICK 会误清空全部图标 |
| P2 | 同一个 window 再次 DOCK 不会更新图标/title；`removeView(null)` 未判空；`x11TrayImageViesList` 只在 UNDOCK_ALL 清 | `TopBarLayout.kt:954-1038` | 图标变了不刷新、undock 未知窗口可能 NPE（老 ViewGroup） |
| P2 | `Xserver.updateSystemTrayIcon(bitmap, window, action, title)`（带 title 的 4 参版本）没有任何调用者，JNI 调的是 fusionwm 里 3 参的那个，广播里没有 title | `Xserver.java:498-509` | 顶栏 `tooltipText = title` 永远是 null |

## 3. 两个可选方案

### 方案 A（推荐长期）：XEMBED 托盘条 + 顶栏一个 SurfaceView

```
X client → DOCK → WM 把图标 reparent 进"一条" tray strip（打开现有 system_tray 代码）
   └─ strip 是 root 子窗口 → app android_redirect_window 识别成 TRAY
        └─ 不建悬浮窗，发 X_TRAY_STRIP(rect) 给 Java → 顶栏
             └─ systemuiplugin 在 system_tray 里放一个 SurfaceView，宽度 = strip 宽度
                （复用已有的 windowChanged(surface, …) 渲染通路）
                   └─ 点击/右键/hover：Surface 本地坐标 + strip 绝对坐标 → sendMouseEvent
```

- 优点：图标是**活的**（转圈、进度都动）；只有一个 Surface；和顶栏一起显隐；多图标排版由 WM 统一做，
  不用 app 按 30px 猜；协议标准，第三方托盘应用不用改。
- 代价：三个仓库都要动；要处理 strip 窗口"不进桌面合成"的问题；点击坐标要做 Surface→X 的换算。

### 方案 B（先跑通）：图标 Bitmap + 顶栏 ImageView

- app 在 `updateSystrayAndTip(TYPE_TRAY)` 时把 X 图标窗口当前内容抓成 Bitmap（离屏 Surface + `glReadPixels`，
  或直接读纹理），走现有 `com.fde.x11.update_systemtray_icon` 广播（补上 DOCK + icon + title）。
- systemuiplugin 打开 `SystemUIOverlay` 的 receiver，用现成的 `TopBarLayout.updateSystemTrayIcon()` 显示；
  点击广播回 app，app 按记录的 XID + 绝对矩形注入 `sendMouseEvent(iconX+localX, iconY+localY, 1, …)`。
- 优点：只动 2 个仓库，顶栏 UI 已有 80% 代码；交互用普通 Android View，hover/tooltip/长按菜单都好做。
- 代价：图标不是实时的，需要按需/定时刷新；要处理 DPI 缩放；右键菜单要额外传按键。

| 维度 | A | B |
|---|---|---|
| 改动面 | 3 个仓库（WM + app + systemui） | 2 个仓库（app + systemui） |
| 图标实时性 | 原生（GPU 直出） | 快照，需要刷新策略 |
| 顶栏布局/显隐 | 天然跟随 | 天然跟随 |
| 风险 | 中高（协议 + 合成 + 坐标换算） | 中（抓图 + 广播协议 + 点击回传） |

**建议**：先按 B 把顶栏跑通（先"放开显示"），把广播协议定成"托盘项状态"（xid/图标/标题/绝对矩形/动作），
将来切 A 时 SystemUI 只换渲染层，协议不用变。

## 4. 建议的落地顺序

**Step 0（无论走 A 还是 B 都要做，1~2 小时，风险低）**

1. 托盘判定换成语义判断：`_KDE_NET_WM_SYSTEM_TRAY_WINDOW_FOR`（WM 已在用）或
   `_NET_WM_WINDOW_TYPE == _NET_WM_WINDOW_TYPE_TRAY/_DOCK`，并遍历全部类型 atom，
   删掉 `atom >= 1000` 那个数值判断（`android.c:852-865`）。
2. dock 时补一条 Java 通知：`ReparentDockWindow()` 成功后调
   `updateSystemTrayIcon(icon, tray_window, SYSTEM_TRAY_REQUEST_DOCK)`，icon 用
   `CreateBitmapFromNetWmIcon`（把注释掉的那段恢复）；undock 时带同一个 tray_window 发 UNDOCK，
   保证两边 XID 对得上。
3. 修常量冲突：`SYSTEM_TRAY_CLICK` 改成别和 `UNDOCK_ALL` 撞（或删掉）。
4. 修 `TopBarLayout.updateSystemTrayIcon()` 的更新/NPE/清理，并把 title 一起广播过去。

**Step 1（方案 B，1~2 天）**：app 抓图 + 顶栏显示 + 点击回传 + 右键（长按）菜单。

**Step 2（方案 A，3~5 天）**：WM 托盘条 + 顶栏 SurfaceView，B 退化成 fallback（老版本 systemui 用）。

## 5. 需要现场确认的点（评审时没有设备状态可依据）

1. 现在到底谁持有 `_NET_SYSTEM_TRAY_S0`：WM 在 `screen.c:119` 抢注，但 ukui-panel 之类的桌面组件
   如果后启动会覆盖 owner，`screen_info->systray` 是启动时缓存的，可能已经过期。
2. 当前有没有应用真的在走托盘：`adb logcat` 里只有一条 `[checkKdeSystrayWindow] window 0x400007`，
   没有 `redirect_view ... for systemtray`，也没有 `updateSystrayAndTip`。
3. `_NET_WM_WINDOW_TYPE_TRAY` 的 tray 窗口现在被 redirect 成什么宿主
   （`adb logcat -s winrole` 看 `actual=`，或 `xprop -id <tray> _NET_WM_WINDOW_TYPE`）。

## 6. 已实施（2026-11-16 14:30，方案 A + Step 0）

### 6.1 X 侧（fusionwindowmanager）

| 文件 | 改动 |
|---|---|
| `include/window_manager.h` | `SYSTEM_TRAY_ENABLE 1`；新增 `dock_order`（按 dock 先后横排）和 `ensureSystemTrayWindow/layoutSystemTray/removeDockWindow` 声明 |
| `window_manager.cpp` | 托盘条改为**单一** `system_tray` 窗口：首个图标 dock 时创建（`_NET_WM_WINDOW_TYPE_TRAY` + 无装饰 + 名字 `x11_tray`），之后所有图标 reparent 进条里按槽位横排；条宽 = 图标数 × 图标宽，右对齐状态栏；条空了就销毁。DOCK/UNDOCK opcode 维护 `dock_order`；`OnDestroyNotify` 走 `removeDockWindow`；**`OnUnmapNotify` 不再把 unmap 当 undock**（图标隐藏菜单时会 unmap 自己，而且 reparent 也可能带出 UnmapNotify）|
| 同上 | dock/undock 时调 `updateSystemTrayIcon(nullptr, strip, DOCK/UNDOCK)`（只作通知，图标由 FDE 直接渲染整条窗口，不再需要 WM 抠 `_NET_WM_ICON`）|

### 6.2 app（FDE-X11）

| 文件 | 改动 |
|---|---|
| `lorie/android.c` | 托盘判定从 `atom id >= 1000` 改成按 atom **名字**：`_NET_WM_WINDOW_TYPE_TRAY`（WM 的托盘条）或 `_KDE_NET_WM_SYSTEM_TRAY_WINDOW_FOR`（兜底），遍历全部类型 atom |
| `XWindowService.java` | 新增 `mTrayStrips`；`X_START_SYSTRAY` 不再建浮层，改成广播给 systemui；`X_CONFIGURE_WIDGET`（条变宽/变窄）重发一次；`X_DISMISS_WINDOW` 先收顶栏视图再走通用分支 |
| `sendBroadcastSystray` | 按类型选 `start_systray_from_x` / `stop_systray_from_x`，载荷仍是 rect/index/pwin/window |

### 6.3 systemuiplugin

| 文件 | 改动 |
|---|---|
| `aidl/com/fde/x11/ICmdEntryInterface.aidl` | 新增（与 app 侧逐字一致，含 `oneway sendMouseEvent`） |
| `SystemUIOverlay.kt` | 注册 `start/stop_systray_from_x` 广播；收到后按需 `bindService`，连上后把 `xserverWindowInjector`（→ `windowChanged`）和 `xserverEventInputer`（→ `sendMouseEvent`）接到 `TopBarLayout`；断线时 `stopSystray()` |
| `TopBarLayout.kt` | 删掉"每个图标一个 ImageView"的旧实现，改成 `system_tray` 容器里**一个** `SurfaceView`：`startSystray(attr)` 建/调整尺寸并把 surface 交给 `windowChanged`，`stopSystray()` 移除；`forwardSystrayPointer()` 把本地坐标 + rect 原点换算成 X 绝对坐标后回传（左键/右键/移动/取消） |
| `XserverHelper.java` | `SYSTEM_TRAY_CLICK` 从 4 改成 5（原来和 `UNDOCK_ALL` 撞值）；`XserverEventInputer.mouseEvent` 增加 `index` 参数 |

### 6.4 验证（2026-11-16 14:50，部分已在设备上验证）

设备上实测链路（用一个自写的 XEmbed 客户端 `/tmp/traytest.c`，Dock 后打印 owner、reparent）：

```
tray selection _NET_SYSTEM_TRAY_S0 owner = 0x200001 (root 0x511)     ← WM 持有选择
sent DOCK for 0x600001 to 0x200001
reparented to 0x20001a / 0x200022                                    ← WM 把它收进托盘条
```

应用侧/插件侧日志（同一次 dock）：

```
[HandleSystemTrayClientMessage] Received DOCK request ... strip: 0
[ensureSystemTrayWindow] system tray strip created: 200022
[ReparentDockWindow] window:600001 strip:200022
[layoutSystemTray] count:1 strip:200022 x:1632 w:18
[android_redirect_window] redirect_view 200022 for systemtray (strip)
XWindowService: sendBroadcastSystray ... type=X_START_SYSTRAY
SystemUIOverlay: systray broadcast ... rect=Rect(1632, 0 - 1650, 18)
TopBarLayout: systray view created rect=Rect(...)
TopBarLayout: systray surfaceChanged 18x18 ...
SystemUIOverlay: systray windowChanged: 18.0x18.0 at (1632.0,0.0)
[renderer_set_window_each] set_window_each win:200022 ... surface:0x34ce
```

**结论：X 侧 → app → 广播 → 插件 → 绑定 surface → 渲染调用 全链路是通的。**

### 6.5 两个实测发现（重要）

**1) 视图放进 `system_tray` 会被右侧控件挡住，完全看不见。**
`system_tray` 是 `root_blur` 里排在 `control_lv` 前面的 `LinearLayout`；`control_lv`
（含调试文字、IME/wifi/音量/电池/搜索/设置/通知/电源那组图标）在它之后绘制，
把 18x18 的托盘区整个盖住。实测：视图 `getLocationOnScreen` = (1632,5)、`isShown=true`，
但在同位置放一个纯红 `View` 也截不到任何红像素。
修法：托盘视图改挂到 `root_blur`（`R.id.root_blur`）上、作为**最后一个子视图**，
布局规则用 `LEFT_OF control_lv + CENTER_VERTICAL`，并保留 `setZOrderOnTop(true)`，
见 `TopBarLayout.startSystray()` / `systrayParent()` / `makeSystrayLayoutParams()`。

**2) 桌面里真正的托盘应用走的是 DBus SNI，不会 dock 进 XEmbed。**
`ps` 能看到 `sni-daemon`、`sni-xembed-proxy`、`qaxtray_5`、`UniAccessLite.Tray.exe`、
`ukui-volume-control-applet-qt`，但 `/tmp/traytest` 之前 X 窗口树里一个托盘客户端都没有：
这些 Qt 应用注册的是 `org.kde.StatusNotifierItem`，图标在 DBus 上，不创建 XEmbed 窗口。
所以"装完没看到托盘"其实是两件事叠加：①顶栏视图被挡住；②桌面上没有任何 XEmbed 托盘客户端。

要让 qax/uniaccess/音量这些**真实**图标进顶栏，下一步得在插件侧实现
`org.kde.StatusNotifierWatcher`（收 SNI 的 Icon/Title/Menu，渲染到顶栏并转发点击），
那是纯 Android/DBus 的活，和 X 侧无关；XEmbed 这条对"老式"托盘程序仍然有效。

测试工具（已编译在 VM 上）：`DISPLAY=:1001 /tmp/traytest 120` —— 会注册一个 22x22 的
XEmbed 图标并打印 owner/reparent，用来验证 XEmbed 这条链路；源码在
`_bugreport/traytest.c`。

### 6.6 已知限制

1. **老 systemui 的兜底已经有了，但不是万能的**：app 在广播 `start_systray_from_x` 之后
   `SYSTRAY_FALLBACK_DELAY`（800ms）内没收到 `windowChanged`（说明顶栏没实现这条通路），
   会自动退回旧的 `updateSystrayAndTip(TYPE_TRAY)` 浮层方案。所以只升 app 不升 plugin 时，
   托盘是"条"还是"浮层"取决于 plugin 版本，不会消失。
2. 条高度固定 = `system_tray_icon_width`；顶栏高度更小时会被裁一点。
3. 没有 tooltip/标题（WM 知道图标 title，但当前协议没传）。
4. 右键菜单依赖 `ACTION_BUTTON_PRESS/RELEASE` 能到 SurfaceView，需要在设备上实测
   （某些 ROM 上 SurfaceView 收不到 generic motion 的按键事件，可能要换成 `GestureDetector` 长按）。
5. 滚轮（button 4/5）没转发；托盘图标一般用不到。


