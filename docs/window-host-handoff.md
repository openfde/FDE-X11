# 窗口宿主判定 / 闪烁问题 交接（2026-11-13 18:15，18:55 更新）

压缩上下文后从这里继续，不要重新推导。

> **本次（18:55）状态**：第二节的"闪一下"根因已定位并改完代码，**编译通过、没有装机验证**
> （用户明确说这一步不需要装）。装包命令和验收日志见 2.3。
> **19:02 追加**：装机后 xserver 在启动 3 秒时 SIGSEGV（null deref），已定位并修掉，
> 见第七节；APK 已重新产出（`19:02`）。

## 一、已修好并有日志证据的

### 1. icon 不显示（任务栏/窗口图标）
- 根因：`MainActivity.onCreate` 先 `initXParams()`（设 `TaskDescription(label+icon)`），
  后 `applyInitialTaskDescription()`（设 `TaskDescription(label)`，icon=null）→ 把图标清空。
- 修复：`applyInitialTaskDescription()` 里 `mProperty.getIcon() != null` 时一起带上图标。
- 文件：`app/src/main/java/com/fde/x11/MainActivity.java`（`applyInitialTaskDescription`）。
- 状态：**已修，未复验**。

### 2. kylin-software-center 的 UTILITY 面板被判成 Activity
- 现象：320x416 的"软件商店"窗口闪一下就没，坐标不对。
- 影子日志：`policy=OVERLAY/IN_PARENT/...(ewmh:auxiliary-type=276+skip-taskbar+transient)`
  但 `actual=ACTIVITY_NODECOR | IDENTITY_DIFF`。
- 根因（两层）：
  1. `android_redirect_window()` 处理 `android_frame` 分支时**写死** `ANDROID_COMPONENT_ACTIVITY`，
     根本没走 `window_is_popup_like()`；该检查只在另一条 `redirect_view` 分支里。
  2. 即使走到，判定对象是 frame（`pWin`），而 `_NET_WM_WINDOW_TYPE` / `_NET_WM_STATE` /
     `WM_TRANSIENT_FOR` 都在**客户端子窗口**上。
- 修复：`android_frame` 分支改用客户端子窗口判定：
  ```c
  if (window_is_popup_like(p)) attr->android_component = ANDROID_COMPONENT_VIEW;
  else                          attr->android_component = ANDROID_COMPONENT_ACTIVITY;
  ```
  并且 `window_is_popup_like()` 增加了
  `utility && skipTaskbar && (window_has_transient(pWin) || !window_hints_input_explicit_true(pWin))`。
  影子侧 `WindowRolePolicy` 镜像同一条规则（reason `ewmh:auxiliary-type=276+skip-taskbar+transient`）。
- 验证日志（已确认生效）：
  ```
  [window_is_popup_like] popup_like hit window:400031 transient:1
  [android_redirect_window] android_frame 20001a: client 400031 popup-like -> VIEW
  activity_float_200027 / CONFIGURE_WIDGET_FROM_X ... w:320 h:416
  ```

## 二、"闪一下"：已定位、已改（未装机验证）

### 2.1 旧结论只对了一半：宿主种类根本没传到 Java

原以为是"先建宿主、再被 unmap 拆掉"。18:20 在装了 18:05 那个包的设备上复现后，
日志显示更硬的问题：**native 判成 VIEW，Java 侧照样按 Activity 启动**。

```
18:06:38.097 [window_is_popup_like] popup_like hit window:400055 transient:1
18:06:38.097 [android_redirect_window] android_frame 200027: client 400055 popup-like -> VIEW
18:06:38.099 [winrole] xid=0x200027 class=kylin-software-center type=276[...] 
            | policy=OVERLAY/IN_PARENT/NONE/nodock(ewmh:auxiliary-type=276+skip-taskbar+transient)
            | actual=ACTIVITY_NODECOR | IDENTITY_DIFF
18:06:38.099 key_process startActLikeWindowWithDecorHeight ... type=X_START_ACTIVITY_MAIN_WINDOW
18:06:38.132 ActivityTaskManager: START ... MainActivity11        ← 真的开了一个任务（task 1397）
```

根因：`android_create_or_map_window()` 里 `isActivity` 参数**写死 `true`**。
`attr->android_component = VIEW` 只影响 native 的销毁分支（`unmap view window:200027`
→ `closeOrDestroyWindow(... action:3)`），Java 那边仍然 `startActivity`。
建一个任务要 100~200ms（AMS 调度 + Surface 创建），这段时间里 X 窗口早就 unmap 了
→ 肉眼"闪一下"；而且宿主是按 Activity 建的、销毁时按 VIEW 收，任务没人收尾，
又留下一个空任务。18:20:22 杀掉软件商店时，200027 / 20000f / 20001a 三个面板
全都处在这个分裂状态。

### 2.2 改了什么（3 个文件，已编译通过）

| 文件 | 改动 |
|---|---|
| `app/src/main/cpp/lorie/android.c` | ① `android_create_or_map_window()`：`isActivity` 改为 `android_component == ANDROID_COMPONENT_ACTIVITY`（**SYSTRAY 例外**：Java 要靠 `isActivity=true` 才能进 `X_START_SYSTRAY`，浮层 View 仍然是它的宿主）；② 新增待建宿主表 `pending_hosts[8]` + `pending_host_admit/find/release/discard` + `android_map_window()`；③ `android_frame` 分支不再立刻建宿主，改成登记待建，客户端已经 mapped 时立刻补建；④ "already redirect" 分支也调 `android_map_window()` 兜底；⑤ `android_unmap_window()` / `android_destroy_window()` 开头丢弃待建记录 |
| `app/src/main/cpp/lorie/android.h` | 声明 `void android_map_window(Window window);` |
| `app/src/main/cpp/xserver/dix/window.c` | `MapWindow()` 末尾调用 `android_map_window(pWin->drawable.id)`（真正的 map，不是 MapRequest） |

待建宿主表的理由（原计划三步的 1+2+3 一次做完）：`android_redirect_window()` 的调用点是
WM 收到 MapNotify 后对 frame 调 `NameWindowPixmap`，那一刻 frame 已 map，但客户端子窗口
往往刚被 reparent unmap 掉。日志时序：

```
38.094 UnmapNotify 400055      ← WM 为 reparent 自己 unmap 的
38.097 建宿主（旧行为）         ← 宿主出现在"客户端还没 map"的空档里
38.100 MapNotify 400055        ← 客户端这时才真正 map
```

所以现在：登记 → 等客户端真正 map 再建；在那之前就被 unmap/destroy 的探测窗直接丢弃
（日志 `drop pending host ... (gone before map)`）；表满（8 个）时退化成"立刻建"，
保证任何窗口都不会因为等不到 map 而永远不显示。

注意：**2.2 只能把宿主种类对齐、把创建时机挪到真实 map**，它不改变"这个面板该不该是
独立浮层"这个决策——见 2.4。

### 2.3 怎么验证（本次没执行）

```powershell
adb install -r app\build\outputs\apk\versionc\debug\fdex11-debug-arm64-v8a-1.7.2.apk
adb logcat -c
# 重新登录桌面后，起软件商店复现
# ssh 到 VM：pkill -f kylin-software-center; DISPLAY=:1001 nohup kylin-software-center &
adb logcat -v time > repro.log
```

期望：
- `adb logcat -s winrole` 里那个 320x416 面板变成 `actual=VIEW`（不再是 `ACTIVITY_NODECOR`）；
- `cc_android.c` 里能看到 `pending host frame:... client:...` →
  `android_map_window ... -> create host frame:... client:...`；
  一闪而过的探测窗则只有 `drop pending host ... (gone before map)`，没有 `create host`；
- 桌面 dock 上不再为这个面板多出任务；面板消失后不留空任务。

### 2.4 遗留（按优先级）

1. **CONTAINMENT 差**：native 对 "frame + popup-like" 一律建独立浮层（SYSTIP /
   TYPE_TIP 系统悬浮窗），而 policy 对"完全落在父窗口内的 transient 面板"期望
   `IN_PARENT`（内嵌进父窗口 Surface）。装新包后 winrole 会从 `IDENTITY_DIFF`
   变成 `CONTAINMENT_DIFF`——这是**已知且正确**的诊断，下一项工作二选一：
   - 在 `android_frame` 分支里复用 `android_redirect_widget()`，把面板内嵌进父窗口
     （`prop.transient` → 父宿主 attr，`util_check_window_bounds` 判是否在父窗内）；
   - 或者承认这类 panel 就该是独立浮层，把 policy 的 containment 改成 OVERLAY/FREE。
2. **待建表的超时清扫**：现在只有 unmap/destroy 丢弃 + 表满退化。如果某个 frame 被
   map 了但客户端永远不 map（理论上 WM 会 map，实际没见过），表项会一直占着
   （最多 8 个，不泄漏内存但会退化）。要更稳就加一个"登记时间 + 下一次任意事件时
   扫一遍超龄项"的清理。
3. 第一节第 1 项（icon）仍然"已修未复验"，这次也没装，一并等下一轮验证。

## 三、发现但未修的独立 bug

WM 打印 client 名一直是 `"huyang-pc"`，会影响 dock 标题。**精确定位**：
`fusionwindowmanager/src/main/cpp/client.c:193`，`clientCreateTitleName()` 里
真正的逻辑被注释掉了，函数直接 `return hostname;`（`WM_CLIENT_MACHINE` 的值）。
`getWindowName()`（`hints.c`，取 `_NET_WM_NAME` / `WM_NAME`）其实是好的，
只是返回值被丢掉。修法（两处调用 `clientUpdateName` / `clientFrame` 都要）：

```c
if (!name || !*name) return hostname;          /* 没标题时退回主机名，保证非空 */
if (hostname && *hostname && display_info->hostname
    && g_ascii_strcasecmp (display_info->hostname, hostname) != 0)
    return g_strdup_printf ("%s (on %s)", name, hostname);
return g_strdup (name);
```

改动前先确认 `c->name` 有没有别处 `g_free`（目前 `name` 和 `hostname` 是同一个指针，
属主不清），别引入 double free。

## 四、其他在跑但与本问题无关的改动

- `lorie/android.c`：pointer leave / focus lost（`EVENT_POINTER_LEAVE` / `EVENT_FOCUS_LOST`），
  开关 `FDE_DROP_X_FOCUS`（0=失焦不动 X 焦点）。
- `lorie/android.c`：绝对坐标按键先发 Motion 再发 Button（点哪打哪）。
- `lorie/android.c`：jmethodID 缓存 `cache_static_method()`。
- launcher3（`D:\code\packages_apps_launcher3`）：绑定 xserver、桌面点击/移动转发
  （`shouldTouchXserver`，按下+抬起一次发完）。
- 影子日志可在设备上 `adb logcat -s winrole` 查看。

## 五、构建

```
cd D:\android17\FDE-X11
$env:JAVA_HOME='C:\Users\huyan\.jdks\jdk-21.0.7+6'
.\gradlew.bat assembleVersioncDebug --console=plain
```
产物：`app/build/outputs/apk/versionc/debug/fdex11-debug-arm64-v8a-1.7.2.apk`

坑：Gradle wrapper 要写 `D:\huyang\.gradle`（工作区外），文件沙箱是 workspace-write 时
会报 `gradle-8.7-all.zip.lck 拒绝访问`，直接 `BUILD FAILED`。要么把会话切到
danger-full-access，要么设 `GRADLE_USER_HOME` 到工作区内（会重新下载依赖）。

## 六、现场与环境（这次摸清的，省得下次再查）

| 项 | 值 |
|---|---|
| 设备 | `10.31.62.247:5555`（Pixel Tablet / tangorpro / Android 17） |
| app 进程 | `com.fde.x11`（UI）+ `com.fde.x11.xserver`（X server，**同一个 APK，装包两个都死**） |
| Linux 桌面 | VM 里的 Kylin V10 SP1，`lightdm --session-child` → `ukui-session`，客户端 `DISPLAY=:1001` |
| ssh | `ssh huyang@10.31.62.247`，需要工作区 `.dsh_askpass.exe`（`SSH_ASKPASS` + `SSH_ASKPASS_REQUIRE=force`） |

Windows 侧 ssh 的两个坑：
1. `~/.ssh/known_hosts` 在工作区外，沙箱会拒写 → 加 `-o UserKnownHostsFile=NUL -o StrictHostKeyChecking=no`；
2. PowerShell 会把远端命令里的引号/括号吃掉（`|| echo "(x)"` 到对面会语法错误）→
   远端命令别用引号，复杂脚本先写到 VM 上的文件再执行。

复现软件商店面板（不需要点桌面）：

```bash
# VM 上
export DISPLAY=:1001
pkill -f kylin-software-center; sleep 1
nohup kylin-software-center >/tmp/ksc.log 2>&1 &
xwininfo -root -tree | head -40      # 能看到 320x416 的 android_frame 与客户端
```

抓日志（X server 的日志 tag 是 `cc_android.c` / `cc_window_manager.cpp` / `cc_client.c`，
Java 侧是 `winrole` / `XWindowService`）：`adb logcat -c; adb logcat -v time > repro.log`。
注意 logcat 缓冲只有 256 KiB，操作前先 `-c`，抓完立刻 `-d` / 落文件。

## 七、19:00 的 xserver 崩溃（已修）

现象：装新包重启后，进程起来 3 秒时 `com.fde.x11.xserver` SIGSEGV。

```
Fatal signal 11 (SIGSEGV), code 1 (SEGV_MAPERR), fault addr 0x44 (read)
#00 libXlorie.so (GetPointerEvents+144)
#01 libXlorie.so (QueuePointerEvents+48)
#02 libXlorie.so (Java_com_fde_x11_Xserver_sendMouseEvent+708)
#09 com.fde.x11.XWindowService$1.sendMouseEvent   ← Binder 线程 binder:2236_4
```

定位（对着本地 `libXlorie.so` 反汇编 `GetPointerEvents`）：

```
280950:  ldr  w8, [x20, #0x44]     ← if (!pDev->enabled) 里的 pDev->enabled
```

`fault addr 0x44` + `x20 == 0` → **`pDev` 是 NULL**，即 `QueuePointerEvents(lorieMouse, ...)`
里的 `lorieMouse` 还没建出来。

根因：`lorieMouse` / `lorieMouseRelative` 在 `InitInput()`（`lorie/InitInput.c:231`）里才赋值，
而 `Xserver.sendMouseEvent` 是 **Binder 线程直接调 JNI**、直接 `QueuePointerEvents`。
`dix_main` 的顺序是 `InitEvents → InitOutput（screen/EGL 初始化）→ InitCoreDevices →
InitInput`（`dix/main.c:185/190/245/246`），设备要到启动末尾才建；而 Android 侧的窗口
（能点出触摸事件的 Surface）跟这个顺序无关，早就有了。装完包/桌面重连那几秒点一下
→ `QueuePointerEvents(NULL, ...)` → 空指针。这是老问题，不是这次改宿主引入的，
只是这次重启把它撞出来了。

修法（`lorie/android.c`）：

- 新增 `loriePointerDeviceReady()`（`lorieMouse && lorieMouseRelative`）；
- `Java_com_fde_x11_Xserver_sendMouseEvent()` 入口先判，没就绪就丢这次输入，
  前 5 次打 `sendMouseEvent before InitInput (mouse:... relative:...), drop ...`；
- `loriePointerLeaveWindow()`（也会 `QueuePointerEvents(lorieMouse)`）同样加判。

**还没解决的同类隐患**：Binder 线程和 X server 主线程会并发写同一个静态
`InputEventList`（`QueuePointerEvents` 内部用的就是它）。设备就绪后不会崩，但理论上会
串事件。彻底的做法是把 Binder 这条路也改成写 `conn_fd`（和 `LorieView.sendMouseEvent`
一样，由 server 线程在 `handleLorieEvents` 里消费），两边逻辑现在基本一致，改动不大，
但要装包验证，先记在这里。

## 八、开机 ANR：xserver 崩溃的连锁反应（2026-11-16 09:15 bugreport）

现象：开机过程中 launcher3 ANR：

```
ANR in com.android.launcher3 (.uioverrides.QuickstepLauncher)
Reason: Input dispatching timed out (... is not responding. Waited 5000ms for MotionEvent).
```

ANR trace 里 launcher3 主线程（native，卡在 Binder）：

```
Launcher.dispatchGenericMotionEvent
  → Launcher.shouldTouchXserver
    → com.fde.x11.ICmdEntryInterface$Stub$Proxy.sendMouseEvent
      → BinderProxy.transact → IPCThreadState::transact → ioctl        ← 卡在这里不动
```

也就是说：**桌面上的鼠标移动/hover 会在 launcher 的 UI 线程上同步 Binder 调用 X server**，
对方一慢/一崩，UI 线程就陪着一起等，5 秒就是 input dispatch 超时。

同一份 bugreport 的 CriticalEventLog 里，这个连锁出现了四次（前三次的 timestamp 是开机后
100~253 秒，也就是真正的"开机过程"；最后一次是这台机器连续运行 2.6 天时 app 重启触发的）：

```
timestamp_ms: 100185   native_crash  com.fde.x11.xserver (pid 1402)
timestamp_ms: 102865   anr           com.android.launcher3  Waited 5000ms for MotionEvent
timestamp_ms: 111116   native_crash  com.fde.x11.xserver (pid 2236)
timestamp_ms: 112209   anr           com.android.launcher3  Waited 5001ms
timestamp_ms: 249059   native_crash  com.fde.x11.xserver (pid 3370)
timestamp_ms: 252809   anr           com.android.launcher3  Waited 5007ms
timestamp_ms: 224191548 native_crash com.fde.x11.xserver (pid 1401)   ← 本次
```

而且崩溃点就是第七节那个空指针（同一份 tombstone 特征）：

```
11-16 09:14:22.094  F libc: Fatal signal 11 ... fault addr 0x44 in tid 1425 (binder:1401_3)
#00 libXlorie.so (GetPointerEvents+144)
#02 libXlorie.so (Java_com_fde_x11_Xserver_sendMouseEvent+708)
#09 com.fde.x11.XWindowService$1.sendMouseEvent
BuildId: 15164b94df998b5bcdad97c9d41dff68bb1586cb
```

**这一版装的是没有 guard 的包**：设备上 `com.fde.x11` 的 `lastUpdateTime = 2026-11-13 19:01:56`，
第七节的 guard 是 19:02:54 才构建完的（BuildId 应该是 `a78e4f43...`），所以 19:01 装进去的
还是旧包 → 开机照崩 → launcher 卡在同步 Binder 上 → ANR。

### 修法（两条，缺一不可）

1. **装带 guard 的包**（第七节）：崩溃没了，launcher 那次同步调用就能很快返回。
   `app/build/outputs/apk/versionc/debug/fdex11-debug-arm64-v8a-1.7.2.apk`（2026-11-16 10:54 构建，
   已确认打进去的 `libXlorie.so` 里同时有 guard、pending host、android_map_window 三处改动）。
2. **`sendMouseEvent` 改 oneway**（两份 AIDL 都要改，launcher 侧也要重编）：
   - `app/src/main/aidl/com/fde/x11/ICmdEntryInterface.aidl`
   - `packages_apps_launcher3/src/com/fde/x11/ICmdEntryInterface.aidl`

   ```aidl
   oneway void sendMouseEvent(float x, float y, int whichButton, boolean buttonDown, boolean relative, int index);
   ```

   指针事件不需要回执，oneway 在同一个 binder 节点内仍然保序（按下/抬起不会乱序）。
   这才是根治：**只要 xserver 慢一点（冷启动、缩放大窗口、GC），同步 Binder 就会再拖住
   launcher 的 UI 线程**，和有没有崩溃无关。

   launcher 侧的那份 AIDL 必须跟着重编 Launcher3QuickStep 并重装，否则它编出来的
   proxy 还是同步的（`oneway` 是调用方 proxy 的行为，服务端不用改）。

### 追加（11-16 10:50）：launcher 只在"点击"时转发

oneway 只解决了"卡住"，hover/move 每秒几十次跨进程调用本身还是浪费；而且这些转发
原本只是为了"让 X 知道指针位置"。改成只发点击：

| 文件 | 改动 |
|---|---|
| `Launcher.shouldTouchXserver()` | 只处理 `ACTION_DOWN`：注入"按下 + 抬起"一次点击；UP / MOVE / HOVER 直接 return。删掉移动分支和 `mXLastSentX/Y` 去抖字段 |
| `Launcher.dispatchGenericMotionEvent()` | 不再调用 `shouldTouchXserver()`，只留限频诊断日志（`dispatchGenericMotion ...`） |
| `WorkspaceTouchListener.onTouch()` | 注释更新；调用点保留（函数内部已过滤） |

代价：指针在桌面背景上移动时，X 侧指针不再跟随。**点击不受影响**——X 侧
`sendMouseEvent` 对绝对坐标按键会先把指针挪到该坐标再派发按键（11-13 改的那条），
"在桌面上点一下 = 在 X 的该坐标点一下"仍然成立。

launcher APK（含 click-only + oneway proxy，用 `gradle-modules` 里的 rom 签名）：

```
D:\code\packages_apps_launcher3\gradle-modules\app\build\outputs\apk\debug\app-debug.apk
```

重编命令：

```
cd D:\code\packages_apps_launcher3
$env:JAVA_HOME='C:\Users\huyan\.jdks\jdk-21.0.7+6'
.\gradlew.bat :app:assembleDebug --console=plain
```

验证点：logcat 里 `shouldTouchXserver click x=... y=...` 只在按下时出现；
拖动/悬停时不再有 `XWindowService: sendMouseEvent() called with ... whichButton = [0]`。

### 还没做的

- 第七节末尾说的"Binder 线程直接 `QueuePointerEvents`"仍然存在：现在靠 guard 防崩，
  但和 input 线程并发写 `InputEventList` 的结构性问题还在。彻底做法还是
  `Java_com_fde_x11_Xserver_sendMouseEvent` 改成往 `conn_fd` 写 `lorieEvent`，
  由 input 线程消费（`handleLorieEvents` 里同样的绝对坐标逻辑已经写好了）。
- `shouldTouchXserver` 里 `mXservice.asBinder().isBinderAlive()` 只是"调用前还在"，挡不住
  "调用中崩掉"，所以别指望它防 ANR；oneway 才是。



