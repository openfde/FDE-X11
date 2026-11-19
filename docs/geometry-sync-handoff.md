# 几何同步（A+B）交接文档

> 会话时间：2026-11-04 ~ 11-05。基线提交：`a35cb07`（工作、可用的状态）。
> 目标：把"三条几何通路 + 时间补偿"改成"两条带回执的通路"。

## 1. 环境事实

| 项 | 值 |
|---|---|
| 设备 | `10.31.62.247:5555`（Pixel Tablet / tangorpro / Android 17） |
| X 侧 | `ssh huyang@10.31.62.247`，`DISPLAY=:1001`；ssh 需要工作区里的 `.dsh_askpass.exe`（配合 `SSH_ASKPASS` + `SSH_ASKPASS_REQUIRE=force`） |
| framework 源码 | `D:\android17\base`（AOSP 17，可改） |
| app | `D:\android17\FDE-X11`，分支 `fde_17_window_role` |
| 编译期 framework | `app/libs/versionc/framework.jar`（已替换为打过补丁的版本，未入库） |
| 运行时 framework | 需要重编镜像或 push `/system/framework/framework.jar` 并清 `oat` |
| 构建 | `.\gradlew.bat assembleVersioncDebug`（`JAVA_HOME=C:\Users\huyan\.jdks\jdk-21.0.7+6`） |

## 2. 已实现（framework，`D:\android17\base`）

| 文件 | 内容 |
|---|---|
| `core/java/android/app/Activity.java` | `onBoundsChanged(Rect bounds, Rect appBounds, int source, long geometryToken)` + `BOUNDS_CHANGE_SOURCE_*` + `@BoundsChangeSource`；补 `import android.graphics.Rect` |
| `core/java/android/app/WindowConfiguration.java` | `mGeometryToken` / `mGeometrySource` 字段、访问器、parcel 往返；`setTo()` / `updateFrom()` 复制 tag（`updateFrom` 不进 changed 掩码） |
| `core/java/android/app/ActivityTaskManager.java` | `resizeTask(int, @NonNull Rect, long)`（`@hide`，不带 `@RequiresPermission` 也在） |
| `services/.../ActivityTaskManagerService.java` | `resizeTask(taskId, bounds, mode, token, source)` + `resizeTaskWithToken` binder 入口；在 resize 前把 tag 写进 task 的 `WindowConfiguration` |
| `core/java/android/app/IActivityTaskManager.aidl` | 新增 `resizeTaskWithToken(...)`（不动原签名） |
| `core/java/android/app/ActivityThread.java` | `performActivityConfigurationChanged` 里、`handleWindowingModeChangeIfNeeded` 之后，bounds 真变化时调 `activity.onBoundsChanged(...)`，数据取自 `newConfig.windowConfiguration` |
| `core/java/android/content/res/Configuration.java` | **未改**；注意 `WindowConfiguration` 是公有字段 `windowConfiguration`，没有 `getWindowConfiguration()` |
| `docs/fde-geometry-sync-plan.md` | 设计/进度记录 |

metalava 注意点：新方法必须 `@hide`（否则 `UnflaggedApi`），参数要有 `@NonNull`（否则 `MissingNullability`）；两参数 `resizeTask` 原有的 javadoc + `@RequiresPermission` **不能挪走**，否则 `checkapi` 报签名差异。

## 3. 已实现（app，`D:\android17\FDE-X11`）

| 文件 | 内容 |
|---|---|
| `MainActivity.java` | 基类里覆写 `onBoundsChanged(...)`，存 `mCallbackBounds/mCallbackSource/mCallbackToken` 并打日志；`checkConfigBeforeExec` 用 `configuration.windowConfiguration.getBounds()/getAppBounds()` 取代 `Configuration.toString()` 正则 |
| `XWindowService.java` | 两处 `resizeTask` 带自增 token；`GeometryToken` 日志（`msg RESIZE_TASK/MOVE_TASK isMoving=…`、`send task=… rect=… token=…`） |
| `GeometryTransaction.java` | 纯 Java 的几何事务（`begin/match/commit`，1px 容差）+ 5 个单测（当前未被生产代码使用） |
| `GeometryTokenBridge.java` | 反射调 token 版 `resizeTask`（SDK 未集成时用；现已可直接调用，可删） |
| `fusionwindowmanager/client.c` | `HAVE_XSYNC` 下的：`clientGetXSyncCounter`、`clientCreateXSyncAlarm`、`clientSendXSyncRequest`、`clientStart/StopXSyncTimeout`、`clientHandleXSyncAlarm`；`clientMoveResizeWindow` 末尾发请求 |
| `fusionwindowmanager/window_manager.cpp/.h` | `XSyncAlarmNotify` → `OnXSyncAlarmNotify` → `clientHandleXSyncAlarm`；`OnConfigureNotify` 打几何；`syncConfigureRequest` 打 `emit` 日志 |
| `fusionwindowmanager/display.c` | `have_xsync` 初始化（`#ifdef HAVE_XSYNC` 内，宏外给 `FALSE`） |
| `fusionwindowmanager/CMakeLists.txt` | 末尾注释形式的启用开关（`-DHAVE_XSYNC` + `Xext`） |

## 4. 已验证的结论（重要，别再重复试）

1. **坐标系**：`attr.getRect()` 是内容区坐标；Android task bounds = 内容 + 标题栏 44（`MainActivity1` 宿主）。
   - `shouldMoveActivity/shouldResizeActivity` 里的 `attr.getRect().top - captionHeight` **是正确的**，去掉会让每次还原缩 44，直到最小高度（已踩过一次，已回退）。
   - 判断宿主有没有标题栏，看 Activity 是 `MainActivity1`（有装饰）还是 `MainActivity11`（无装饰）。
2. **去抖判据**：按"上一次推给 X 的值"去重会**漏推**——X 侧被别处改成 777 后我们以为已推过 763，不再推，窗口就停在错位状态，需要手动动一下才刷新。该逻辑已移除。
3. **token 的覆盖范围很窄**：只有 `isMoving == 2`（X 侧发起的移动）才调 `resizeTask` 带 token；用户拖拽走的是 Android 侧，`source=0 token=0` 是正常的。
4. **framework 会丢 tag**：`setTo/updateFrom` 补上后仍会丢——因为 `Task` 的配置是从 bounds **重新计算**一份 `WindowConfiguration`，不是复制我们打标记的那份。日志证据：`send … token=3` 之后紧跟 `bounds=… token=0`。
5. **XSync 从未启用过**：`HAVE_XSYNC` 未定义、`have_xsync` 原本也没有初始化点，所以历史上几何链路没有任何 X 侧回执。

## 5. 偶现错位（已修，待复验）

现象：全屏 → 还原后偶发内容错位/需要刷新。

最近一次关键日志：

```
MOVE_TASK rect=(269,175)-(1651,938)          h=763
send task=847 rect=(269,131)-(1651,938)      Android 侧 807（含标题栏）
OnConfigureNotify 200004 x:269 y:175 h:763   三方一致
bounds=Rect(269,131 - 1651,938)              一致
OnConfigureNotify 200004 x:269 y:175 h:777   ★ X 自己变成 777
OnConfigureNotify 600007      x:0 y:0 h:777
```

`syncConfigureRequest: emit` 日志只有 `763 / 729 / 1035`，**没有 777**。

结论：777 这次变化**没有经过 `OnConfigureRequest`**，所以既没有 `emit`，也没有回传 Android → 偶现错位。也就是说 `OnConfigureRequest` 不是几何变化的唯一入口（`clientConfigure` / 最大化 / 边框重算 都可能直接改 frame）。

### 已落地（2026-11-05，第二次会话）

把"同步给 Android"从 `OnConfigureRequest` 移到了**唯一出口** `clientConfigure()`：

1. `client.c` 的 `clientConfigure()` 末尾（`clientSendConfigureNotify` 之后）调用
   `wmClientGeometryApplied(c)`，只在本次调用真的动了 frame 时触发
   （`mask & (CWX|CWY|CWWidth|CWHeight)`）；
2. 删除 `window_manager.cpp` 里 `OnConfigureRequest` 末尾那段同步，避免两处重复；
3. 同步实现挪到 `window_manager.cpp` 的 `extern "C" wmClientGeometryApplied()`，
   `last_synced_geometry` 也从 `WindowManager` 成员改成文件级缓存（client.c 是 C
   文件，访问不到成员）；`OnDestroyNotify` 同时清 `ev.window` 和 `c->frame` 两项；
4. **新增"Android 自己下发的几何不回声"规则**：`WindowManager::configureWindow()`
   （JNI，Android → X）作用域内会登记 `expected_geometry`，若 WM 原样应用就只更新
   去重缓存、不回传。这样拖动/Android 侧推几何不会每步多一次 `resizeTask` 回声；
   WM 一旦**修正**了这个几何（约束、最大化状态覆盖、客户端 ConfigureRequest），
   仍然照常回传——那正是 Android 需要知道的情况。

### 验证（本机已跑过一轮，供复验对照）

日志关键字（native 侧 tag 是 `cc_window_manager.cpp` / `cc_client.c`，Java 侧是
`GeometryToken`）：

```
GeometrySync frame 0x200004 x:269 y:131 w:1382 h:763      ← WM 实际应用的几何
syncConfigureRequest 269 131 1382 763 200004 2            ← 回传（isMoving=2）
send task=860 rect=Rect(269, 87 - 1651, 894) token=7 isMoving=2   ← Android 侧
task=860 bounds=Rect(269, 87 - 1651, 894) app=… source=0 token=0  ← task 跟着变
```

- 还原（全屏/最大化 → 窗口化）时确实出现"Android 推 777、WM 自己落 763"，
  现在会回传 763，Android 的 task 立刻跟到 `(269,87)-(1651,894)`（高 807），
  标题栏和内容区对齐，不再需要手动动一下；
- Android 原样下发的几何打印
  `GeometrySync frame … is the geometry Android asked for, skip`，**不回传**；
- 拖动窗口只产生一次 `configureWindow` + 一次 skip，没有 resizeTask 风暴。

复验时注意：`adb logcat` 缓冲区只有 256 KiB，会很快滚掉，建议后台
`adb logcat -v time cc_window_manager.cpp:V cc_client.c:V GeometryToken:V *:S > wmlog.txt`
流式抓，再操作窗口。

## 6. B（XSync）启用步骤（代码已就绪）

1. `CMakeLists.txt` 取消注释：`add_definitions(-DHAVE_XSYNC)`、`target_link_libraries(fusionwindowmanager Xext)`；
2. 重编装机，日志确认 `XSync initialized (major:1 minor:1)` 与 `xsync confirmed client "…" value:N`；
3. 稳定后再把 `MainActivity` 的 `postDelayed(..., 200)`（全屏）与 `postDelayed(..., 50)`（最大化首同步）换成"等回执 + 500ms 兜底"（`CLIENT_XSYNC_TIMEOUT`）；
4. 出问题只需重新注释那两行 CMake，行为立刻回到当前版本。

## 7. 踩过的坑（避免重复）

| 坑 | 现象 | 处理 |
|---|---|---|
| 去掉 caption 减法 | 每次还原缩 44，直到最小高度 | 已回退，别再去掉 |
| 按"上次推送值"去抖 | X 被改成 777 后不再推，窗口错位需手动刷新 | 已移除该逻辑 |
| 用脚本按行号改大文件 | 把 `isFullscreen` 的 `postDelayed` 括号改坏，编译失败 | 改 `MainActivity.java` 一律用 edit 工具，不要用 PowerShell 行替换 |
| PowerShell 写中文注释 | 文件编码被改成 mojibake | 中文注释只用 edit 工具写 |
| metalava | 新 API 缺 `@hide`/`@NonNull`、原方法注解被挪走 | 见第 2 节 |

## 8. 常用命令

```bash
# 看几何链路
adb logcat -d | grep -E "GeometryToken|OnConfigureNotify|syncConfigureRequest"

# X 侧几何
ssh huyang@10.31.62.247 'DISPLAY=:1001 xwininfo -root -tree'

# app 构建
cd D:\android17\FDE-X11; .\gradlew.bat assembleVersioncDebug

# base 构建（改 framework 后）
cd D:\android17\base; m framework-minus-apex services
```
