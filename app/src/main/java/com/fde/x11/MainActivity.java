package com.fde.x11;

import static android.app.ActivityManager.MOVE_TASK_NO_USER_ACTION;
import static android.os.Build.VERSION.SDK_INT;
import static android.view.InputDevice.KEYBOARD_TYPE_ALPHABETIC;
import static android.view.KeyEvent.*;
import static android.view.WindowManager.LayoutParams.*;
import static com.fde.FrameworkImpl.DECOR_CAPTION_HEIGHT;
import static com.fde.fusionwindowmanager.WindowManager.ATTR_ABOUT_WINDOW;
import static com.fde.fusionwindowmanager.WindowManager.TASK_ID_FROM_ACTIVITY_ADD;
import static com.fde.fusionwindowmanager.WindowManager.TASK_ID_FROM_ACTIVITY_REMOVE;
import static com.fde.fusionwindowmanager.WindowManager.WINDOW_ABOUT_TASK_ID;
import static com.fde.fusionwindowmanager.WindowManager.WINDOW_ACTION_KEY_WINDOWID;
import static com.fde.fusionwindowmanager.WindowManager.WINDOW_ACTION_MAXIMIZED_ACTION;
import static com.fde.fusionwindowmanager.WindowManager.WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION;
import static com.fde.fusionwindowmanager.WindowManager.WINDOW_ACTION_MINIMIZE_ACTION;
import static com.fde.fusionwindowmanager.WindowManager.WINDOW_ACTION_FULLSCREEN_ACTION;
import static com.fde.x11.XWindowService.ACTION_X_WINDOW_ATTRIBUTE;
import static com.fde.x11.XWindowService.ACTION_X_WINDOW_PROPERTY;
import static com.fde.x11.XWindowService.CONFIGURE_ACTIVITY_FROM_X;
import static com.fde.x11.XWindowService.CONFIGURE_WIDGET_FROM_X;
import static com.fde.x11.XWindowService.DESTROY_ACTIVITY_FROM_X;
import static com.fde.x11.XWindowService.HIDE_WINDOW_FROM_X;
import static com.fde.x11.XWindowService.MODALED_ACTION_ACTIVITY_FROM_X;
import static com.fde.x11.XWindowService.SHOW_WINDOW_FROM_X;
import static com.fde.x11.XWindowService.START_ACTIVITY_FROM_X;
import static com.fde.x11.XWindowService.START_VIEW_FROM_X;
import static com.fde.x11.XWindowService.STOP_VIEW_FROM_X;
import static com.fde.x11.XWindowService.STOP_WINDOW_FROM_X;
import static com.fde.x11.XWindowService.UNMODALED_ACTION_ACTIVITY_FROM_X;
import static com.fde.x11.XWindowService.UPDATE_ACTIVITY_FROM_X;
import static com.fde.x11.XWindowService.X_WINDOW_ATTRIBUTE;
import static com.fde.x11.XWindowService.X_WINDOW_PROPERTY;
import static com.fde.x11.Xserver.ACTION_START;
import static com.fde.x11.LoriePreferences.ACTION_PREFERENCES_CHANGED;
import static com.fde.x11.Xserver.ACTION_UPDATE_ICON;
import static com.fde.x11.data.Constants.APP_TITLE_PREFIX;
import static com.fde.x11.utils.AppUtils.GLOBAL_DENSITY;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.ActivityManager;
import android.app.ActivityOptions;
import android.app.ActivityTaskManager;
import android.app.Notification;
import android.app.NotificationManager;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.ServiceConnection;
import android.content.SharedPreferences;
import android.content.pm.ConfigurationInfo;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.app.WindowConfiguration;
import android.graphics.PixelFormat;
import android.graphics.Point;
import android.graphics.Rect;
import android.net.Uri;
import android.os.Build;
import android.os.Build.VERSION_CODES;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import android.os.UserHandle;
import android.preference.PreferenceManager;
import android.text.TextUtils;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.DragEvent;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.LayoutInflater;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.window.WindowContainerTransaction;

import androidx.annotation.NonNull;
import androidx.core.math.MathUtils;
import androidx.core.view.OnApplyWindowInsetsListener;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.viewpager.widget.ViewPager;

import com.android.internal.policy.DecorView;
import com.easy.view.dialog.EasyDialog;
import com.fde.FrameworkFactory;
import com.fde.FrameworkOperations;
import com.fde.fusionwindowmanager.Property;
import com.fde.fusionwindowmanager.WindowAttribute;
import com.fde.fusionwindowmanager.eventbus.EventMessage;
import com.fde.fusionwindowmanager.eventbus.EventType;
import com.fde.x11.input.DetectEventEditText;
import com.fde.x11.input.InputEventSender;
import com.fde.x11.input.InputManager;
import com.fde.x11.input.InputStub;
import com.fde.x11.input.TouchInputHandler.RenderStub;
import com.fde.x11.input.TouchInputHandler;
import com.fde.x11.utils.AppUtils;
import com.fde.x11.utils.FLog;
import com.fde.x11.utils.TermuxX11ExtraKeys;
import com.fde.x11.utils.ThreadPoolManager;
import com.fde.x11.utils.Util;

import org.greenrobot.eventbus.EventBus;
import org.greenrobot.eventbus.Subscribe;
import org.greenrobot.eventbus.ThreadMode;

import java.lang.ref.WeakReference;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * This is an Activity that behaves like a window in XServer. It receives user
 * events and forwards them to the XServer, and it also receives images from the XServer
 * and displays them using a SurfaceView. Some pop-up windows are displayed on top of
 * it using floating views. There are some windows that do not require titles,
 * and the clipboard content is synchronized with the XServer's clipboard.
 * <p>
 * For more detail:
 * <p>
 * The Activity functions similarly to a window within an X Server environment.
 * User interactions are captured by this Activity and relayed to the X Server for processing.
 * Graphics or visual output from the X Server are received by the Activity and presented via a SurfaceView component.
 * Floating views are utilized to display certain popup windows over this Activity.
 * Specific windows can be displayed without a title bar if not required.
 * The Activity ensures that the device's clipboard is kept in sync with the clipboard of the connected X Server.
 * <p>
 * begin at {@link #onCreate} all initialization
 * begin at {@link #onStart} lifecycle
 * begin at {@link #getClipText} about X window manager
 * begin at {@link #addFloatView} about X floatview
 * begin at {@link #initStylusAuxButtons} about event
 * begin at {@link #hideDecorCaptionView} other activity
 */

@SuppressLint("ApplySharedPref")
@SuppressWarnings({"deprecation", "unused"})
public class MainActivity extends Activity {
    static final String ACTION_STOP = "com.fde.x11.ACTION_STOP";
    static final String REQUEST_LAUNCH_EXTERNAL_DISPLAY = "request_launch_external_display";
    public  Handler handler = new Handler();
    FrameLayout frm;
    int mTaskID = -1;
    public DetectEventEditText detectEventEditText;
    private TouchInputHandler mInputHandler;
    public ICmdEntryInterface service;
    public TermuxX11ExtraKeys mExtraKeys;
    private Notification mNotification;
    private final int mNotificationId = 7892;
    NotificationManager mNotificationManager;
    private boolean mClientConnected = false;
    private View.OnKeyListener mLorieKeyListener;
    private static final int KEY_BACK = 158;
    private EasyDialog easyDialog;
    private final String TAG = "lifecycle ";
    private boolean correctMarked = false;
    protected long WindowCode = 0;
    protected int mIndex = 0;
    public WindowAttribute mAttribute;
    public Property mProperty;
    protected Rect mWindowRect = new Rect();
    ActivityManager am;
    private String title;
    private Configuration mConfiguration;
    private boolean isFullscreen = false;
    private int mTaskState = 0;
    private int mSystemInsetTop = DECOR_CAPTION_HEIGHT;

    public int mDecorCaptionViewHeight = DECOR_CAPTION_HEIGHT;

    // Used to set the contents of the clipboard.
    private android.content.ClipboardManager.OnPrimaryClipChangedListener mOnPrimaryClipChangedListener;
    private android.content.ClipboardManager mClipboardManager;
    private String mClipText = null;
    //flaot view for some window outside of activity
    private final Map<Long, View> mFloatViews = new HashMap<>();
    private final Map<Long, Surface> mSurfaces = new HashMap<>();
    private final Object mFloatViewSync = new Object();
    private WindowManager floatWindow;
    private final ServiceConnection connection = new Connection();
    private InputEventSender mWindowInputEventSender;
    private XserviceInterfaceWrapper mXserviceWrapper;
    protected boolean captionShowing;
    private boolean needSurface;
    private boolean isTaskMoving;
    private int density = 160;
    private long lastHoverExitTime;

    private int mWindowingMode = 5;
    private boolean mSystemBarVisible = true;
    private String mWmStateAction = "";

    protected long getWindowId() {
        return WindowCode;
    }
    private boolean killSelf;
    // 窗口类型/装饰变化触发的重启：销毁时保留 X 窗口
    private boolean mRestartingForTypeChange;
    // 窗口被隐藏/最小化时，我们主动把 X frame/client 窗口 unmap 掉，
    // 阻止 X 客户端继续渲染；onStart 恢复可见时再 map 回来。
    private boolean mXWindowUnmapped;
    private Rect mConfigureRect;
    // 本窗口是否已经做过一次"解除 X 侧最大化"。见 checkConfigBeforeExec 里的说明。
    private boolean mXMaximizeCleared;
    //    @SuppressLint("StaticFieldLeak")
//    private static MainActivity instance;
//    public MainActivity() {
//        instance = this;
//    }
    private final BroadcastReceiver receiver = new XserverActionReceiver();

    //    public static MainActivity getInstance() {
//        return instance;
//    }
    protected int getLayoutID(){
        return R.layout.main_activity;
    }
    FrameworkOperations mFrameworkOperations;
    /**
     * ============================================ oncreate ==================================================
     * @param savedInstanceState If the activity is being re-initialized after
     *     previously being shut down then this Bundle contains the data it most
     *     recently supplied in {@link #onSaveInstanceState}.  <b><i>Note: Otherwise it is null.</i></b>
     *
     */
    /* ------------------------------------------------------------------
     * 预热宿主（warm host）
     *
     * XWindowService 空闲时先把这个 Activity 拉起来（1x1、透明、不可聚焦、
     * 不进任务栏），连 LorieView 的 surface 一起准备好；真正的 X 窗口到来时
     * 只需要 onNewIntent 里接上新的 WindowAttribute，并把缓存好的 surface
     * 绑到新 XID 上，省掉 Activity 冷启动那 100~300ms。
     * ------------------------------------------------------------------ */
    public static final String EXTRA_WARM_HOST = "fde.warm_host";
    public static final String EXTRA_WARM_CLAIM = "fde.warm_claim";
    public static final String EXTRA_WARM_DECOR = "fde.warm_decor";
    public static final String ACTION_WARM_HOST_READY = "com.fde.x11.WARM_HOST_READY";
    public static final String ACTION_WARM_HOST_LOST = "com.fde.x11.WARM_HOST_LOST";
    /** 心跳：证明这个 task 还活着，池子里过期的 taskId 会被丢弃。 */
    public static final String ACTION_WARM_HOST_PING = "com.fde.x11.WARM_HOST_PING";
    public static final String EXTRA_WARM_TASK_ID = "warm_task_id";
    public static final String EXTRA_WARM_KIND = "warm_kind";
    /** 排查开关：认领时不显示窗口（保持 alpha 0），见 XWindowService.WARM_CLAIM_DEBUG_SKIP_SHOW。 */
    public static final String EXTRA_WARM_DEBUG_SKIP_SHOW = "fde.warm_debug_skip_show";
    /** 认领时带上的目标任务几何（Rect），framework 用它更新任务边界和 last-non-fullscreen。 */
    public static final String EXTRA_WARM_CLAIM_BOUNDS = "fde.warm_claim_bounds";

    private static final long WARM_HOST_PING_INTERVAL_MS = 3000;
    private final Runnable warmHostPing = new Runnable() {
        @Override
        public void run() {
            if (!warmHost || !warmReadyReported || isFinishing() || isDestroyed()) {
                return;
            }
            Intent intent = new Intent(ACTION_WARM_HOST_PING);
            intent.setPackage(getPackageName());
            intent.putExtra(EXTRA_WARM_TASK_ID, getTaskId());
            sendBroadcastAsUser(intent, UserHandle.ALL);
            handler.postDelayed(this, WARM_HOST_PING_INTERVAL_MS);
        }
    };

    private boolean warmHost;
    /** 预热阶段 surface 已就绪但还没有 XID 可绑，先存这里，领取后立刻用上。 */
    private Surface warmSurface;
    private boolean warmReadyReported;

    /** 这个宿主是不是还没有绑定任何 X 窗口。 */
    private boolean isWarmPlaceholder() {
        return warmHost || (mAttribute != null && mAttribute.getXID() == 0);
    }

    private static WindowAttribute newWarmPlaceholder() {
        WindowAttribute warm = new WindowAttribute();
        warm.setXID(0);
        warm.setIndex(-1);
        warm.setWidth(1);
        warm.setHeight(1);
        return warm;
    }

    private boolean isWarmHostIntent() {
        return getIntent() != null && getIntent().getBooleanExtra(EXTRA_WARM_HOST, false);
    }

    private int warmHostKind() {
        return this instanceof MainActivity1 ? WarmHostPool.KIND_DECOR : WarmHostPool.KIND_NO_DECOR;
    }

    private void applyWarmHostWindowFlags() {
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                | WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL);
        // freeform 任务有最小尺寸（实测 220dp），1x1 的请求会被 AMS 撑大，
        // 所以不能指望"够小就看不见"——直接把窗口 alpha 设成 0，
        // SurfaceView 的 surface 照常创建，但用户完全看不到这块占位窗口。
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.alpha = 0f;
        getWindow().setAttributes(lp);
        FLog.a("warm", getWindowId(), "warm host ready, task=" + getTaskId() + " kind=" + warmHostKind());
    }

    /** 告诉 XWindowService "这个 task 可以用来接 X 窗口了"。 */
    private void notifyWarmHostReady() {
        if (!warmHost || warmReadyReported) {
            return;
        }
        warmReadyReported = true;
        Intent intent = new Intent(ACTION_WARM_HOST_READY);
        intent.setPackage(getPackageName());
        intent.putExtra(EXTRA_WARM_TASK_ID, getTaskId());
        intent.putExtra(EXTRA_WARM_KIND, warmHostKind());
        sendBroadcastAsUser(intent, UserHandle.ALL);
        FLog.a("warm", getWindowId(), "notify ready task=" + getTaskId());
        // 心跳续期：进程被杀/任务被系统回收后 XWindowService 能通过 TTL 把这条
        // 记录丢掉，避免下次拿着一个已经死掉的 taskId 去 setLaunchTaskId（那样
        // 启动会静默失败，窗口就"点开却不显示"）。
        handler.removeCallbacks(warmHostPing);
        handler.postDelayed(warmHostPing, WARM_HOST_PING_INTERVAL_MS);
    }

    private void notifyWarmHostLost() {
        // 宿主销毁后必须停掉心跳，否则 Handler 里排队的心跳会一直自我续期，
        // 每次销毁的预热宿主都留下一个永久的 3s 广播定时器（实测泄漏过 3 个）。
        handler.removeCallbacks(warmHostPing);
        warmHost = false;
        if (!warmReadyReported) {
            return;
        }
        Intent intent = new Intent(ACTION_WARM_HOST_LOST);
        intent.setPackage(getPackageName());
        intent.putExtra(EXTRA_WARM_TASK_ID, getTaskId());
        intent.putExtra(EXTRA_WARM_KIND, warmHostKind());
        sendBroadcastAsUser(intent, UserHandle.ALL);
        FLog.a("warm", getWindowId(), "notify lost task=" + getTaskId());
    }

    /**
     * 领取预热宿主：把 onNewIntent 带进来的真实窗口属性接上。
     *
     * <p>顺序很重要：先把属性/标题/surface 都准备好，再清掉窗口的
     * NOT_FOCUSABLE/NOT_TOUCHABLE —— X server 拿到 surface 后立刻就能渲染首帧，
     * 用户看到的第一次显示就是窗口内容，而不是一块空白。
     */
    private void claimWarmHost(Intent intent) {
        WindowAttribute attr = intent.getParcelableExtra(X_WINDOW_ATTRIBUTE);
        if (attr == null) {
            return;
        }
        FLog.a("warm", getWindowId(), "claim xid=" + Long.toHexString(attr.getXID()) + " task=" + getTaskId());
        setIntent(intent);
        warmHost = false;
        mAttribute = attr;
        benchStartMs = intent.getLongExtra(FdeBench.EXTRA_START_MS, 0);
        benchPath = intent.getStringExtra(FdeBench.EXTRA_PATH) != null
                ? intent.getStringExtra(FdeBench.EXTRA_PATH) : "warm";
        mProperty = intent.getParcelableExtra(X_WINDOW_PROPERTY);
        mIndex = attr.getIndex();
        WindowCode = attr.getXID();
        mWindowRect.set(attr.getRect());
        App.getApp().windowAttrMap.put(attr.getXID(), attr);
        attr.setCaptionHeight(mDecorCaptionViewHeight);
        attr.setTaskId(getTaskId());
        mXserviceWrapper.mAttribute = attr;
        mXserviceWrapper.updateCoordinate(attr);
        // 预热阶段没有 Property，标题/图标/任务描述都是空的；认领后补一次，
        // 否则 caption 和 dock 里的标题会停在预热时的空值。
        applyPropertyToWindow();
        applyInitialTaskDescription();
        // 冷启动路径在 onCreate 末尾会按 captionShowing 决定是否隐藏标题栏，
        // 认领路径同样要做，否则无装饰宿主认领后会多出一条 caption。
        if (!captionShowing && mFrameworkOperations != null) {
            mFrameworkOperations.hideDecorCaptionView(this);
        }
        LorieView lorieView = getLorieView();
        if (lorieView != null) {
            lorieView.setTag(R.id.WINDOW_ARRTRIBUTE, attr);
            lorieView.updateCoordinate(attr);
            // B 方案：预热阶段 LorieView 是 GONE（不建 surface）；认领时任务/窗口已是
            // 最终尺寸，这时再 VISIBLE，SurfaceView 会按最终尺寸首次创建，无需替换。
            lorieView.setVisibility(View.VISIBLE);
        }
        broadcastTaskId(true);
        // 清掉预热期间的"不可见/不可交互"标志，窗口从这一刻起参与正常焦点调度
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE);
        // 恢复 alpha：预热期间是 0（完全透明），claim 后要真正显示内容。
        // 排查开关 SKIP_SHOW 打开时保持 0（窗口不显示），用于定位闪烁是否来自"显示"。
        boolean skipShow = intent.getBooleanExtra(EXTRA_WARM_DEBUG_SKIP_SHOW, false);
        WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.alpha = skipShow ? 0f : 1f;
        getWindow().setAttributes(lp);
        if (skipShow) {
            FLog.a("warm", getWindowId(), "DEBUG skip show: keep alpha 0");
        }
        Surface surface = warmSurface != null
                ? warmSurface
                : (lorieView != null ? lorieView.getHolder().getSurface() : null);
        warmSurface = null;
        if (surface != null && surface.isValid()) {
            serviceWindowChange(surface, attr.getOffsetX(), attr.getOffsetY(),
                    attr.getWidth(), attr.getHeight(), attr.getIndex(),
                    attr.getWindowPtr(), attr.getXID());
            if (benchStartMs > 0) {
                FLog.d("FdeBench", "bound xid=" + Long.toHexString(attr.getXID())
                        + " path=" + benchPath + " total=" + (System.currentTimeMillis() - benchStartMs) + "ms");
                benchStartMs = 0;
            }
        } else {
            // B 方案：预热阶段 LorieView 是 GONE，surface 不存在；认领时才 VISIBLE，
            // SurfaceView 的 surface 是异步创建的。这里**不能**同步绑定（会绑到空
            // surface，表现为白屏 + 点击无响应，必须移动/改尺寸触发 relayout 才恢复）。
            // 挂起绑定，等 onSurfaceRealSizeChanged 回调；再主动 requestLayout 一次，
            // 并在 200ms 后兜底重试一次。
            needSurface = true;
            if (lorieView != null) {
                lorieView.requestLayout();
            }
            handler.postDelayed(() -> {
                if (!needSurface || mAttribute == null || mXserviceWrapper == null) {
                    return;
                }
                LorieView view = getLorieView();
                Surface retry = view != null ? view.getHolder().getSurface() : null;
                if (retry != null && retry.isValid()) {
                    serviceWindowChange(retry, mAttribute.getOffsetX(), mAttribute.getOffsetY(),
                            mAttribute.getWidth(), mAttribute.getHeight(), mAttribute.getIndex(),
                            mAttribute.getWindowPtr(), mAttribute.getXID());
                    needSurface = false;
                    FLog.a("warm", getWindowId(), "claim: surface bound on retry");
                } else {
                    FLog.a("warm", getWindowId(), "claim: surface still invalid after retry");
                }
            }, 200);
            FLog.a("warm", getWindowId(), "claim: surface not ready, deferred binding");
        }
        // 不再调用 am.moveTaskToFront()：
        // ActivityTaskSupervisor.moveTasksToFrontIfNeeded() 会先
        // moveHomeRootTaskToFrontIfNeeded() 把 launcher 的 home 任务提到最前，再把目标
        // 任务压回去。桌面模式下所有窗口都在 Desk 根任务里，home 被提起来的那一瞬间
        // 就是"所有窗口闪到桌面图标后面"的来源。
        // 认领本身走的是 ActivityStarter 的 reuse 路径（avoidMoveToFront()==false），
        // 那里已经把目标任务在 Desk 根任务内置顶，且 inMultiWindowMode() 下不会动 home。
        FLog.a("warm", getWindowId(), "claim done, surface=" + surface);
        scheduleClaimNudge();
    }

    /**
     * 认领后的补偿动作：把任务高度 +1px 再还原。
     *
     * <p>等价于用户"手动拖动/改一下尺寸"——会强制一次 layout，驱动 SurfaceView 创建
     * surface、onSurfaceRealSizeChanged 回调、X 侧几何/输入区域同步。用于兜住
     * "认领后白屏、点击无响应"这类 surface 建立时序问题。
     */
    /** 用当前 LorieView 的 surface 再绑一次，并把当前几何/输入区域同步给 X（补偿路径用）。 */
    private void rebindSurfaceAndGeometry() {
        if (mAttribute == null || mXserviceWrapper == null) {
            return;
        }
        LorieView view = getLorieView();
        Surface surface = view != null ? view.getHolder().getSurface() : null;
        if (surface == null || !surface.isValid()) {
            FLog.a("warm", getWindowId(), "rebind skipped: surface invalid");
            return;
        }
        serviceWindowChange(surface, mAttribute.getOffsetX(), mAttribute.getOffsetY(),
                mAttribute.getWidth(), mAttribute.getHeight(), mAttribute.getIndex(),
                mAttribute.getWindowPtr(), mAttribute.getXID());
        FLog.a("warm", getWindowId(), "rebind surface+geometry after nudge");
    }

    private void scheduleClaimNudge() {        handler.postDelayed(() -> {
            if (mAttribute == null || isFinishing()) {
                return;
            }
            final Rect cur = new Rect(mWindowRect);
            // resizeTask 要的是"任务边界"（含标题栏），mWindowRect 是内容区。
            // 之前直接把内容区当任务边界下发，每次认领都会把任务高度再减掉一个
            // caption 高度，重复打开同一个程序窗口就越来越矮。
            final int caption = captionShowing ? (int) mDecorCaptionViewHeight : 0;
            cur.top -= caption;
            if (cur.width() <= 0 || cur.height() <= 0) {
                return;
            }
            FLog.a("warm", getWindowId(), "claim nudge: " + cur);
            final ActivityTaskManager taskManager =
                    (ActivityTaskManager) getSystemService("activity_task");
            Rect bumped = new Rect(cur.left, cur.top, cur.right, cur.bottom + 1);
            taskManager.resizeTask(getTaskId(), bumped);
            handler.postDelayed(() -> {
                if (mAttribute != null) {
                    taskManager.resizeTask(getTaskId(), cur);
                    // 还原后再做一次 surface 重绑 + 几何同步：nudge 引起的 relayout 让
                    // surface 重新创建后，必须把新的 surface 和几何/输入区域告诉 X，
                    // 否则渲染和点击仍停留在旧状态。
                    handler.postDelayed(() -> rebindSurfaceAndGeometry(), 120);
                }
            }, 60);
        }, 250);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (intent != null && intent.getParcelableExtra(X_WINDOW_ATTRIBUTE) != null
                && (warmHost || isWarmPlaceholder())) {
            claimWarmHost(intent);
        }
    }

    @Override
    @SuppressLint({"AppCompatMethod", "ObsoleteSdkInt", "ClickableViewAccessibility", "WrongConstant", "UnspecifiedRegisterReceiverFlag"})
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        DisplayMetrics dm = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(dm);
        density = dm.densityDpi;
        AppUtils.updateSystemAttr(dm.widthPixels, dm.heightPixels);
        mSystemInsetTop = DECOR_CAPTION_HEIGHT;
        initXParams();
        if (mAttribute == null) {
            // 系统恢复任务/异常启动可能只带 component（Intent extras 丢失），
            // 得到既不是预热宿主、也没有 X 窗口属性的空壳 Activity。
            // 这种宿主以前会继续 initEvent() 注册广播接收器并常驻进程，
            // 等收到 action_modaled 等广播时解引用 mAttribute 直接 NPE，
            // 拖垮整个 com.fde.x11 进程、所有 X 窗口一起消失。
            // 直接结束，不注册任何监听，也不创建 Surface。
            Log.e(TAG, "onCreate: missing X_WINDOW_ATTRIBUTE, finish ghost host");
            finish();
            return;
        }
        // 窗口创建时无条件设置一次任务描述。
        // dock（taskplugin 的 DockAppsProvider）用 taskDescription.label 区分 X11 窗口：
        //   val label = info.taskDescription?.label ?: return@forEach
        // label 为空的窗口在 dock 里会被直接跳过，等于“不存在”。
        // 而 label 以前只在收到 ACTION_UPDATE_ICON（客户端设了 _NET_WM_ICON）时才被写入，
        // 所以不给图标的客户端（如 ToDesk）永远进不了 dock。
        // 这里改成创建时就设，标题取 _NET_WM_NAME / WM_NAME / WM_CLASS，最后兜底。
        applyInitialTaskDescription();
//        Util.setBaseContext(this);
//        requestWindowFeature(Window.FEATURE_NO_TITLE);
        initView();
        initEvent();
        mFrameworkOperations = FrameworkFactory.create(new WeakReference<>(this),
                !captionShowing);
        if (warmHost) {
            // 预热宿主：不可聚焦、不接收触摸，只把 surface 备好，等 claim 时再放开。
            // 不广播 taskId（xid=0 的占位不能进 dock），也不做装饰相关操作。
            applyWarmHostWindowFlags();
            // 在这里就登记：launch-behind 的任务不一定会走到 onResume，
            // 只在 onResume 登记会导致池子永远填不满。
            notifyWarmHostReady();
            mHostInitialized = true;
            return;
        }

        broadcastTaskId(true);
        if(!captionShowing){
            mFrameworkOperations.hideDecorCaptionView(this);
        }
        mHostInitialized = true;
    }

    /** onCreate 是否走完了 initView()/initEvent()；幽灵宿主提前 finish 时为 false。 */
    private boolean mHostInitialized;

    private void broadcastTaskId(boolean isAdd){
        if (mAttribute == null) {
            return;
        }
        String targetPackage = getPackageName();
        Intent intent = new Intent();
        if(isAdd){
            intent.setAction(TASK_ID_FROM_ACTIVITY_ADD);
            intent.setPackage(targetPackage);
            intent.putExtra(WINDOW_ABOUT_TASK_ID, mAttribute.getXID());
            intent.putExtra(ATTR_ABOUT_WINDOW, mAttribute);
        } else {
            intent.setAction(TASK_ID_FROM_ACTIVITY_REMOVE);
            intent.setPackage(targetPackage);
            intent.putExtra(WINDOW_ABOUT_TASK_ID, mAttribute.getXID());
            intent.putExtra(ATTR_ABOUT_WINDOW, mAttribute);
        }
        sendBroadcastAsUser(intent, UserHandle.ALL);
    }

    private void initXParams() {

//        updateWindowParams();
        if(hideDecorCaptionView()){
            mDecorCaptionViewHeight = 0;
        } else {
            mDecorCaptionViewHeight = DECOR_CAPTION_HEIGHT;
        }
        FLog.a(TAG, "initXParams mDecorCaptionViewHeight:" + mDecorCaptionViewHeight);
        am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        mAttribute = getIntent().getParcelableExtra(X_WINDOW_ATTRIBUTE);
        if (mAttribute == null && isWarmHostIntent()) {
            // 预热宿主：没有真实 X 窗口，用一个 xid=0 的占位属性把 init 流程跑完，
            // 这样 LorieView/surface/输入通道全部就绪，claim 时只换属性不重建。
            warmHost = true;
            mAttribute = newWarmPlaceholder();
        }
        if(mAttribute != null){
            mIndex = mAttribute.getIndex();
            WindowCode = mAttribute.getXID();
            mWindowRect.set(mAttribute.getRect());
            App.getApp().windowAttrMap.put(mAttribute.getXID(), mAttribute);
            mAttribute.setCaptionHeight(mDecorCaptionViewHeight);
            mAttribute.setTaskId(getTaskId());
            if (!warmHost) {
                benchStartMs = getIntent().getLongExtra(FdeBench.EXTRA_START_MS, 0);
                if (benchStartMs == 0) {
                    // 兜底：没拿到启动时刻时，至少从 Activity 创建开始计时
                    benchStartMs = System.currentTimeMillis();
                }
                String p = getIntent().getStringExtra(FdeBench.EXTRA_PATH);
                benchPath = p != null ? p : "cold";
            }
        }
        mProperty = getIntent().getParcelableExtra(X_WINDOW_PROPERTY);
        applyPropertyToWindow();
        mXserviceWrapper = new XserviceInterfaceWrapper();
        mXserviceWrapper.mAttribute = mAttribute;
        mXserviceWrapper.updateCoordinate(mAttribute);
    }

    /**
     * 把当前窗口的 Property（标题/图标）应用到窗口标题、任务描述上。
     *
     * <p>冷启动路径在 {@link #initXParams()} 里调用；认领预热宿主时也必须再调用一次——
     * 预热阶段没有 Property，caption 和任务描述都是空值，认领后不刷新就会停在旧内容上。
     */
    private void applyPropertyToWindow() {
        if (mProperty == null) {
            return;
        }
        String wmClass = mProperty.getWm_class();
        String netName = mProperty.getNet_name();
        FLog.a("lifecycle", getWindowId(), " wmclass:" + wmClass + " netName:" + netName);
        this.title = TextUtils.isEmpty(netName)
                ? (TextUtils.isEmpty(wmClass) ? APP_TITLE_PREFIX : APP_TITLE_PREFIX + ": " + wmClass)
                : APP_TITLE_PREFIX + ": " + netName;
        if (mProperty.getIcon() != null && !isHiddenFromDock()) {
            ActivityManager.TaskDescription description =
                    new ActivityManager.TaskDescription("FDE::TITLE::" + title, mProperty.getIcon(), 0);
            setTaskDescription(description);
        }
        if (FLog.SHOW_DEBUG_TITLE) {
            setTitle("FDE::TITLE::" + title + " id:0x" + Long.toHexString(getWindowId()));
        } else {
            setTitle("FDE::TITLE::" + title);
        }
        FLog.a("lifecycle", getWindowId(), title);
        if (mAttribute != null) {
            App.getApp().windowPropertyMap.put(mAttribute.getXID(), mProperty);
        }
    }

    private void updateWindowParams() {
        if(!AppUtils.paramsInited){
            AppUtils.paramsInited = true;
            Point point = new Point();
            getWindowManager().getDefaultDisplay().getRealSize(point);
            AppUtils.GLOBAL_SCREEN_WIDTH = point.x;
            AppUtils.GLOBAL_SCREEN_HEIGHT = point.y;
            FLog.a(TAG, "updateWindowParams: " + AppUtils.GLOBAL_SCREEN_WIDTH  + " x "
                    + AppUtils.GLOBAL_SCREEN_HEIGHT);
        }
    }

    /**
     * 窗口创建时设置一次任务描述，保证 dock 能识别这个 X11 窗口。
     *
     * <p>taskplugin 的 DockAppsProvider 用 {@code taskDescription.label} 作为 X11 窗口的
     * 唯一标识（key = 包名 + "#" + label），label 为空会被直接丢弃：
     * <pre>val label = info.taskDescription?.label ?: return@forEach</pre>
     *
     * <p>以前 label 只在收到 {@code ACTION_UPDATE_ICON} 时才写入，也就是客户端设置了
     * {@code _NET_WM_ICON} 才有；不设图标的客户端（例如 ToDesk）因此永远不出现在 dock 里。
     *
     * <p>标题优先级：{@code _NET_WM_NAME} → {@code WM_NAME} → {@code WM_CLASS} → 兜底常量。
     */
    private void applyInitialTaskDescription() {
        if (isWarmPlaceholder()) {
            // 预热宿主不写 label：dock（DockAppsProvider）只认 label，没有 label 就不会显示
            FLog.a(TAG, "applyInitialTaskDescription: skip (warm host)");
            return;
        }
        if (isHiddenFromDock()) {
            // SKIP_TASKBAR：不设 label，DockAppsProvider 的
            // `taskDescription?.label ?: return` 会直接跳过这个窗口。
            // 不能用空串代替：空串不是 null，反而会占一个 key。
            FLog.a(TAG, "applyInitialTaskDescription: skip (skip_taskbar)");
            return;
        }
        String label = null;
        if (mProperty != null) {
            if (!TextUtils.isEmpty(mProperty.getNet_name())) {
                label = mProperty.getNet_name();
            } else if (!TextUtils.isEmpty(mProperty.getWm_class())) {
                label = mProperty.getWm_class();
            }
        }
        if (TextUtils.isEmpty(label)) {
            label = "X11 Window";
        }
        // 注意：TaskDescription(label) 这个构造函数会把 icon 置成 null，
        // 而本方法在 initXParams() 之后调用（initXParams 里已经用 mProperty.getIcon()
        // 设过一次带图标的描述）。如果这里只传 label，就会把刚设好的窗口图标清掉——
        // 表现就是"标题正常、图标不显示"。所以有图标时必须一起带上。
        Bitmap icon = (mProperty != null) ? mProperty.getIcon() : null;
        if (icon != null) {
            setTaskDescription(new ActivityManager.TaskDescription("FDE::TITLE::" + label, icon, 0));
        } else {
            setTaskDescription(new ActivityManager.TaskDescription("FDE::TITLE::" + label));
        }
        FLog.a(TAG, "applyInitialTaskDescription: " + label + " icon:" + (icon != null));
        broadcastTaskDescriptionUpdated(icon);
    }

    /**
     * 广播"任务描述/图标已更新"给 dock（systemuiplugin 的 DockAppsProvider）。
     *
     * <p>dock 侧缓存了图标，setTaskDescription() 不会触发它刷新；这里主动通知，
     * 由 dock 更新对应条目的 icon/label（避免改 framework）。
     */
    private void broadcastTaskDescriptionUpdated(Bitmap icon) {
        try {
            Intent intent = new Intent("com.fde.x11.TASK_DESCRIPTION_UPDATED");
            intent.putExtra("taskId", getTaskId());
            intent.putExtra("title", "FDE::TITLE::" + title);
            if (icon != null) {
                intent.putExtra("icon", icon);
            }
            sendBroadcastAsUser(intent, UserHandle.ALL);
            FLog.a(TAG, "broadcast task description updated, icon=" + (icon != null));
        } catch (Throwable t) {
            FLog.a(TAG, "broadcast task description failed: " + t);
        }
    }

    /**
     * 这个 X 窗口是不是明确要求不上任务栏
     * （{@code _NET_WM_STATE_SKIP_TASKBAR} 或 {@code _KDE_NET_WM_WINDOW_TYPE_OVERRIDE}）。
     *
     * <p>dock 只认 {@code taskDescription.label}，所以"不上 dock"= 不写 label。
     * 身份仍是 Task：窗口要能拿焦点、输入法，模态对话框尤其如此。
     *
     * <p>不能用 {@code Xserver.nativeWindowFactsFlags()} 在这里现查：native 的窗口
     * 登记表在 xserver 进程里，本 Activity 在 app 进程，读到的永远是空表。
     * 所以这个值由 {@link XWindowService} 在启动时算好、随 Intent 带过来。
     */
    private boolean isHiddenFromDock() {
        return getIntent().getBooleanExtra(XWindowService.X_WINDOW_HIDE_FROM_DOCK, false);
    }

    private void initView() {
        SharedPreferences preferences = PreferenceManager.getDefaultSharedPreferences(this);
        int modeValue = Integer.parseInt(preferences.getString("touchMode", "1")) - 1;
        if (modeValue > 2) {
            SharedPreferences.Editor e = Objects.requireNonNull(preferences).edit();
            e.putString("touchMode", "1");
            e.apply();
        }
        setContentView(getLayoutID());
        detectEventEditText = findViewById(R.id.inputlayout);
        frm = findViewById(R.id.frame);
        findViewById(R.id.preferences_button).setOnClickListener((l) -> startActivity(new Intent(this, LoriePreferences.class) {{ setAction(Intent.ACTION_MAIN); }}));
        findViewById(R.id.help_button).setOnClickListener((l) -> startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse("https://github.com/termux/termux-x11/blob/master/README.md#running-graphical-applications"))));
        LorieView lorieView = findViewById(R.id.lorieView);
        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        ConfigurationInfo ci = am.getDeviceConfigurationInfo();
        FLog.a("lifecycle", getWindowId(), "glversion: " + ci.reqGlEsVersion);
        lorieView.setZOrderOnTop(false);
        lorieView.updateCoordinate(mAttribute);
        // B 方案：预热宿主不创建 surface。LorieView 先 GONE，认领时再 VISIBLE，
        // 让 SurfaceView/BufferQueue 按最终窗口尺寸一次性创建，避免"1x1 表面 -> 真实尺寸"
        // 的替换（白屏/拉伸的根源）。Activity 实例、窗口、输入通道仍然在预热阶段就绪。
        if (warmHost) {
            lorieView.setVisibility(View.GONE);
        }
        View lorieParent = (View) lorieView.getParent();
        lorieView.setTag(R.id.WINDOW_ARRTRIBUTE, mAttribute);
        mWindowInputEventSender = new InputEventSender(lorieView);
        mWindowInputEventSender.setEventInterface(mXserviceWrapper);
        mInputHandler = new TouchInputHandler(this, new RenderStub.NullStub() {
            @Override
            public void swipeDown() {
                toggleExtraKeys();
            }
        }, mWindowInputEventSender);
        mLorieKeyListener = (v, k, e) -> {
            if (k == KEYCODE_VOLUME_DOWN && preferences.getBoolean("hideEKOnVolDown", false)) {
                if (e.getAction() == ACTION_UP)
                    toggleExtraKeys();
                return true;
            }
            if (k == KEYCODE_BACK) {
                if (e.isFromSource(InputDevice.SOURCE_MOUSE) || e.isFromSource(InputDevice.SOURCE_MOUSE_RELATIVE)) {
                    if (e.getRepeatCount() != 0) // ignore auto-repeat
                        return true;
                    if (e.getAction() == KeyEvent.ACTION_UP || e.getAction() == KeyEvent.ACTION_DOWN)
                        lorieView.sendMouseEvent(-1, -1, InputStub.BUTTON_RIGHT, e.getAction() == KeyEvent.ACTION_DOWN, true, mIndex);
                    return true;
                }

                if (e.getScanCode() == KEY_BACK && e.getDevice().getKeyboardType() != KEYBOARD_TYPE_ALPHABETIC || e.getScanCode() == 0) {
                    if (e.getAction() == ACTION_UP)
                        toggleKeyboardVisibility(MainActivity.this);

                    return true;
                }
            }
            return mInputHandler.sendKeyEvent(v, e);
        };
//        lorieParent.setOnTouchListener((v, e) -> mInputHandler.handleTouchEvent(lorieParent, lorieView, e));
        lorieParent.setOnTouchListener((v, event) -> {
            lastHoverExitTime = 0;
            return mInputHandler.handleTouchEvent(lorieParent, lorieView, event);
        });
        lorieParent.setOnHoverListener((v, event) -> {
            long currentTimeMillis = System.currentTimeMillis();
            if(event.getAction() == MotionEvent.ACTION_HOVER_EXIT ){
                lastHoverExitTime = System.currentTimeMillis();
                MainActivity.this.handler.postDelayed(() -> {
                    if(lastHoverExitTime != 0){
                        // 精确地把 X 指针挪到本窗口外侧，让 X 自己算 LeaveNotify。
                        // 原来发 (-5,-5) 会被 X 夹到 (0,0)：如果 (0,0) 仍落在本窗口里就不算离开。
                        FLog.a("input", getWindowId(), "hoverExit -> notifyPointerLeave");
                        LorieView view = getLorieView();
                        if (view != null) {
                            view.notifyPointerLeave(getWindowId());
                        }
                    }
                    lastHoverExitTime = 0;
                }, 5);
            } else {
                lastHoverExitTime = 0;
            }
            return mInputHandler.handleTouchEvent(lorieParent, lorieView, event);
        });
//        lorieParent.setOnHoverListener((v, e) -> mInputHandler.handleTouchEvent(lorieParent, lorieView, e));
        lorieParent.setOnGenericMotionListener((v, e) -> mInputHandler.handleTouchEvent(lorieParent, lorieView, e));
        lorieView.setOnCapturedPointerListener((v, e) -> mInputHandler.handleTouchEvent(lorieView, lorieView, e));
        lorieParent.setOnCapturedPointerListener((v, e) -> mInputHandler.handleTouchEvent(lorieView, lorieView, e));
        lorieView.setOnKeyListener(mLorieKeyListener);
        lorieView.setCallback(new LorieView.Callback() {
            @Override
            public void changed(Surface sfc, int surfaceWidth, int surfaceHeight, int screenWidth, int screenHeight) {
                int framerate = (int) ((lorieView.getDisplay() != null) ? lorieView.getDisplay().getRefreshRate() : 30);
                mInputHandler.handleHostSizeChanged(surfaceWidth, surfaceHeight);
                mInputHandler.handleClientSizeChanged(screenWidth, screenHeight);
                LorieView.sendWindowChange(AppUtils.GLOBAL_SCREEN_WIDTH, AppUtils.GLOBAL_SCREEN_HEIGHT, framerate);
                WindowAttribute attribute = (WindowAttribute) lorieView.getTag(R.id.WINDOW_ARRTRIBUTE);
                if (!killSelf) {
                    try {
                        if(attribute == null){
                            serviceWindowChange(sfc, 0, 0, AppUtils.GLOBAL_SCREEN_WIDTH, AppUtils.GLOBAL_SCREEN_HEIGHT,
                                    0, 1000, 1000);
                        } else {
                            if (surfaceWidth == 0 || surfaceHeight == 0) {
                                serviceWindowChange(sfc, 0, 0,0, 0, attribute.getIndex(),attribute.getWindowPtr(), attribute.getXID());
                            } else {
                                serviceWindowChange(sfc, attribute.getOffsetX(), attribute.getOffsetY(),
                                        attribute.getWidth(), attribute.getHeight(), attribute.getIndex(),
                                        attribute.getWindowPtr(), attribute.getXID());
                            }
                        }
                    } catch (Exception e) {
                        Log.e(TAG, "serviceWindowChange Exception: " + e);
                    }
                    // 隐藏恢复时如果 onStart 时 Surface 还没就绪，这里绑定完成后补 map X 窗口
                    if (mXWindowUnmapped) {
                        mapXWindow();
                    }
                }
            }

            @Override
            public void realSizeChanged(Surface sfc, int width, int height) {
                int framerate = (int) ((lorieView.getDisplay() != null) ? lorieView.getDisplay().getRefreshRate() : 30);
                mInputHandler.handleHostSizeChanged(width, height);
                mInputHandler.handleClientSizeChanged(width, height);
                LorieView.sendWindowChange(AppUtils.GLOBAL_SCREEN_WIDTH, AppUtils.GLOBAL_SCREEN_HEIGHT, framerate);
                FLog.a(TAG, "realSizeChanged() called with: isFullscreen = [" + isFullscreen + "], width = [" + width + "], height = [" + height + "]");
                WindowAttribute attribute = (WindowAttribute) lorieView.getTag(R.id.WINDOW_ARRTRIBUTE);
                if(attribute != null && width != 0 && height !=0 ){
                    if(mWindowingMode == 1){
                        onSurfaceRealSizeChanged(sfc, width, height);
                    } else {
                        try {
                            if(attribute == null){
                                serviceWindowChange(sfc, 0, 0, AppUtils.GLOBAL_SCREEN_WIDTH, AppUtils.GLOBAL_SCREEN_HEIGHT,
                                        0, 1000, 1000);
                            } else {
                                if (width == 0 || width == 0) {
                                    serviceWindowChange(sfc, 0, 0,0, 0, attribute.getIndex(),attribute.getWindowPtr(), attribute.getXID());
                                } else {
                                    serviceWindowChange(sfc, attribute.getOffsetX(), attribute.getOffsetY(),
                                            attribute.getWidth(), attribute.getHeight(), attribute.getIndex(),
                                            attribute.getWindowPtr(), attribute.getXID());
                                }
                            }
                        } catch (Exception e) {
                            Log.e(TAG, "serviceWindowChange Exception: " + e);
                        }
                        if (mXWindowUnmapped) {
                            mapXWindow();
                        }
                    }
                }
            }

            @Override
            public void onSurfaceDestroy(Surface sfc) {
                FLog.a("window", getWindowId(), "onSurfaceDestroy");
                if (mAttribute != null && mXserviceWrapper != null && !mRestartingForTypeChange) {
                    // Surface 已销毁，通知 native 解绑并停止渲染
                    serviceWindowChange(null, 0, 0, -1, -1,
                            mAttribute.getIndex(), mAttribute.getWindowPtr(), mAttribute.getXID());
                }
            }
        });
//        getLorieView().setPointerIcon(PointerIcon.getSystemIcon(this, PointerIcon.TYPE_NULL));
        detectEventEditText.setOnKeyListener(mLorieKeyListener);
        detectEventEditText.setInputHandler(mInputHandler);
        EasyDialog.Builder builder = new EasyDialog.Builder(this);
        initStylusAuxButtons();

//        ViewCompat.setOnApplyWindowInsetsListener(getWindow().getDecorView(), new OnApplyWindowInsetsListener() {
//            @NonNull
//            @Override
//            public WindowInsetsCompat onApplyWindowInsets(@NonNull View v, @NonNull WindowInsetsCompat insets) {
////                androidx.core.graphics.Insets statusInsets = insets.getInsets(WindowInsetsCompat.Type.statusBars());
////                androidx.core.graphics.Insets naviInsets = insets.getInsets(WindowInsetsCompat.Type.navigationBars());
//                androidx.core.graphics.Insets systemInsets = insets.getInsets(WindowInsetsCompat.Type.systemBars());
////                androidx.core.graphics.Insets captionInsets = insets.getInsets(WindowInsetsCompat.Type.captionBar());
//                mSystemInsetTop = systemInsets.top;
//                return insets;
//            }
//        });
    }


    private void initEvent() {
        registerReceiver(receiver, new IntentFilter(ACTION_START) {{
            addAction(ACTION_PREFERENCES_CHANGED);
            addAction(ACTION_STOP);
            addAction(DESTROY_ACTIVITY_FROM_X);
            addAction(START_ACTIVITY_FROM_X);
            addAction(STOP_WINDOW_FROM_X);
            addAction(HIDE_WINDOW_FROM_X);
            addAction(SHOW_WINDOW_FROM_X);
            addAction(MODALED_ACTION_ACTIVITY_FROM_X);
            addAction(UNMODALED_ACTION_ACTIVITY_FROM_X);
            addAction(UPDATE_ACTIVITY_FROM_X);
            addAction(ACTION_UPDATE_ICON);
            addAction(CONFIGURE_ACTIVITY_FROM_X);
            addAction(CONFIGURE_WIDGET_FROM_X);
            addAction(START_VIEW_FROM_X);
            addAction(STOP_VIEW_FROM_X);
            addAction(WINDOW_ACTION_MAXIMIZED_ACTION);
            addAction(WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION);
            addAction(WINDOW_ACTION_MINIMIZE_ACTION);
            addAction(WINDOW_ACTION_FULLSCREEN_ACTION);
        }},  0x4);
        EventBus.getDefault().register(this);
        Xserver.requestConnection();
        bindService(new Intent(this, XWindowService.class), connection, Context.BIND_AUTO_CREATE);
        mClipboardManager = (android.content.ClipboardManager) getApplication().getSystemService(Context.CLIPBOARD_SERVICE);
    }


    /**
     *============================================ lifecycle ==================================================
     */
    @Override
    protected void onStart() {
        super.onStart();
        FLog.a("lifecycle", getWindowId(), "onstart");
        // 从最小化/后台/不可见状态恢复：先重绑 FDE Surface 清掉 discard，
        // 再 map X 窗口；这样客户端收到 MapNotify 后的首帧会被接收并渲染，
        // 不会因为 attr 还处于 discard 状态被丢掉导致恢复后白屏/空白。
        if (mXWindowUnmapped && mAttribute != null && !mRestartingForTypeChange && !isWarmPlaceholder()) {
            restoreHiddenWindowIfNeeded();
        }
    }

    @Override
    protected void onRestart() {
        super.onRestart();
        FLog.a("lifecycle", getWindowId(), "onRestart");
    }

    @Override
    public void onUserInteraction() {
        super.onUserInteraction();
//        FLog.a("lifecycle", getWindowId(), "onUserInteraction");
    }

    @Override
    public void onResume() {
        super.onResume();
        needSurface = true;
        FLog.a("lifecycle", getWindowId(), "onResume");
//        mapXWindow();
        detectViewRequestFocus();
        if (warmHost) {
            // 任务已经在前台、窗口可见，surface 也就绪了，可以交给 XWindowService 了。
            // 其他"藏起来"的事情（不进任务栏/最近任务/不拿焦点）由 framework 里的
            // warm host 标记负责，这里不做任何生命周期操作。
            notifyWarmHostReady();
        }
    }

    @Override
    public void onConfigurationChanged(@NonNull Configuration newConfig) {
        super.onConfigurationChanged(newConfig);

        if(density != newConfig.densityDpi){
            finish();
        }
        this.density = newConfig.densityDpi;
        FLog.k(TAG, getWindowId(), "onConfigurationChanged", "newConfig:" +newConfig);
        if(mXserviceWrapper == null){
            return;
        }
//        getWindow().getDecorView().postDelayed(()->{
        checkConfigBeforeExec(newConfig, true);
//        },0);
        if(isFullscreen){
            mTaskState = 2;
            mWindowingMode = 1;
            if(mXserviceWrapper != null){
                mXserviceWrapper.setWindowingMode(mAttribute.getXID(), mAttribute.getWindow(), 1);
            }
            return;
        }
        if(mFrameworkOperations != null){
            handler.postDelayed(()->{
                mTaskState = mFrameworkOperations.getTaskState();
                FLog.d(TAG, "onConfigurationChanged() called with: mTaskState = [" + mTaskState + "]");
                if(mTaskState == 0 || mTaskState == 1){
                    mWindowingMode = 5;
                    if(mXserviceWrapper != null){
                        mXserviceWrapper.setWindowingMode(mAttribute.getXID(), mAttribute.getWindow(), mTaskState);
                    }
                }
            }, 100);
        }
    }

    @SuppressLint("WrongConstant")
    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        FLog.a("lifecycle", getWindowId(), "onWindowFocusChanged hasFocus:" + hasFocus);
        Util.set("fde.click_as_touch", hasFocus ? "false" : "true");
        if (hasFocus) {
            setDecorCaptionViewFocuseable(true);
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE|
                    FLAG_NOT_TOUCHABLE);
            showFloatView();
            getLorieView().regenerate();
            execInWindowManager();
            getLorieView().requestFocus();
            detectViewRequestFocus();
            ThreadPoolManager.getInstance().execute(this::getClipText);
        } else {
//             mouse click to hide floating window
            if(mInputHandler != null){
//                mInputHandler.mouseClick();
            }
            // 失焦：X 侧不知道这个窗口已经不在了，补一次 leave + FocusOut。
            // 不补的话 hover/tooltip 卡住、插入符继续闪、模态框不收尾、incremental selection 不结束。
            FLog.a("lifecycle", getWindowId(), "focus lost -> leave + FocusOut");
            LorieView view = getLorieView();
            if (view != null) {
                view.notifyPointerLeave(getWindowId());
                view.notifyFocusLost();
            }
        }
    }

    private boolean isWindowMaximized() {
        return !mSystemBarVisible;
//        return (isFullscreen && mSystemInsetTop == 0 )
//                || mFrameworkOperations.isWindowMaximized();
    }

    private void configureWindowDelayWithOffsetY(int y, long delay){
        handler.postDelayed(new Runnable() {
            @Override
            public void run() {
                if(mXserviceWrapper == null /* &&  isTaskMoving*/){
                    return;
                }
                mXserviceWrapper.configureWindow(mAttribute.getWindowPtr(), mAttribute.getXID(),
                        (int) mAttribute.getOffsetX(), (int) mAttribute.getOffsetY(),
                        mWindowRect.right - mWindowRect.left + y, mWindowRect.bottom - mWindowRect.top);
            }
        }, delay);
    }

    @Override
    public void onAttachedToWindow() {
        super.onAttachedToWindow();
        FLog.a("lifecycle", getWindowId(), "onAttachedToWindow");
    }

    @Override
    public void onPause() {
        super.onPause();
        FLog.a("lifecycle", getWindowId(), "onPause");
        // 窗口被切到后台：Android 不会再给这个窗口任何指针/焦点事件，
        // 主动补一次 leave + FocusOut，避免 X 侧状态停在"还在前台"。
        FLog.a("lifecycle", getWindowId(), "pause -> leave + FocusOut");
        LorieView view = getLorieView();
        if (view != null) {
            view.notifyPointerLeave(getWindowId());
            view.notifyFocusLost();
        }
    }

    @Override
    protected void onStop() {
        super.onStop();
        FLog.a("lifecycle", getWindowId(), "onStop");
        // 类型切换重启期间不解绑：新宿主的绑定不能被旧宿主的事件打掉
        // 预热宿主（xid=0）没有 X 窗口可解绑，而且它在后台是常态——不能当成"窗口被隐藏"
        if (mAttribute != null && !mRestartingForTypeChange && !isWarmPlaceholder()) {
            serviceWindowChange(getLorieView().getHolder().getSurface(),
                    0, 0,-1, -1,
                    mAttribute.getIndex(),mAttribute.getWindowPtr(), mAttribute.getXID());
            // 仅解绑 FDE Surface 只能停掉 FDE 渲染，X 客户端（如 ZCode/Electron）
            // 仍会继续提交帧、跑 GPU；把 X 窗口 unmap 掉才能让客户端真正停下来。
            unmapXWindowForHost();
        }
    }

    @Override
    public void onDetachedFromWindow() {
        super.onDetachedFromWindow();
        FLog.a("lifecycle", getWindowId(), "onDetachedFromWindow");
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        // 清理所有 post 到主线程的延时任务（预热心跳、认领 nudge、surface 重试等），
        // 否则已销毁的 Activity 仍会被 Handler 持有并继续回调。
        handler.removeCallbacksAndMessages(null);
        if (!mHostInitialized) {
            FLog.k(TAG, "onDestroy: ghost host (onCreate finished early)");
            return;
        }
        // 预热宿主的 mAttribute 是 xid=0 的占位，走 closeXWindow 会误关窗口 0，
        // 也不该广播 task 移除（它从来没进过 dock）
        final boolean wasWarm = isWarmPlaceholder();
        if (wasWarm) {
            notifyWarmHostLost();
        }
        if (mRestartingForTypeChange) {
            // 因窗口类型变化重启：保留 X 窗口，等待 service 以新的宿主类型重建
            FLog.a("window", getWindowId(), "onDestroy: restarting for type change, keep X window alive");
        } else if (!wasWarm) {
            closeXWindow();
        }
        unregisterReceiver(receiver);
        unbindService(connection);
//        stopFloatViews();
        if(mAttribute != null && !wasWarm){
            mXserviceWrapper.unregisterActivityCallback(mAttribute.getXID(), iActivityCallback);
        }
        mXserviceWrapper.disableService();
        if(mClipboardManager != null){
            mClipboardManager.removePrimaryClipChangedListener(mOnPrimaryClipChangedListener);
        }
        mClipboardManager = null;
        mOnPrimaryClipChangedListener = null;
        EventBus.getDefault().unregister(this);
        if (!mRestartingForTypeChange && !wasWarm) {
            broadcastTaskId(false);
        }
        FLog.k(TAG, getWindowId(), "onDestroy");
    }

    public void onWindowDismissed(boolean finishTask, boolean suppressWindowTransition) {
        String hexString = Long.toHexString(getWindowId());
        if(mXserviceWrapper != null && mProperty != null && mProperty.getSupportDeleteWindow() == 1){
            FLog.a("lifecycle", getWindowId(), "onWindowDismissed");
            closeXWindow();
        } else {
            FLog.a("lifecycle", getWindowId(), "onWindowDismissed finish");
            finish();
            App.getApp().stopingActivityWindow.add(mAttribute.getXID());
        }
    }

    @Override
    public void onWindowAttributesChanged(WindowManager.LayoutParams params) {
        super.onWindowAttributesChanged(params);
        FLog.a("lifecycle", getWindowId(), "onWindowAttributesChanged");
    }

    /**
     *============================================ about X Window ==================================================
     * window manager methods
     */
    private void getClipText() {
        FLog.a("window", getWindowId(), "getClipText ");
        String filePath = com.fde.fusionwindowmanager.Util.getClipFilePath(mClipboardManager, this);
        String clipText = com.fde.fusionwindowmanager.Util.getClipText(mClipboardManager, this);
        if(!TextUtils.isEmpty(filePath)){
            String replace = filePath.replace(" ", "%20");
            FLog.a(TAG, "getClipText: " + replace);
            mXserviceWrapper.sendClipFile(replace);
        } else if(!TextUtils.isEmpty(clipText)){
            mClipText = clipText;
            mXserviceWrapper.sendClipText(mClipText);
        } else {
            mXserviceWrapper.sendClipText(" ");
        }
        FLog.a("window", getWindowId(), "getClipText end");
    }

    protected void execInWindowManager()  {
        FLog.a("window", getWindowId(), "execInWindowManager");
        List<ActivityManager.RunningTaskInfo> runningTasks = am.getRunningTasks(50);
        for (ActivityManager.RunningTaskInfo info: runningTasks){
            if(TextUtils.equals(info.topActivity.getClassName(), getClass().getName())){
                mTaskID = info.id;
                Configuration configuration = info.configuration;
                checkConfigBeforeExec(configuration, false);
                return;
            }
        }
    }

    /** 最近一次由 framework 主动告知的 bounds 变化（带来源与请求方 token）。 */
    private Rect mCallbackBounds;
    /** 上一次推给 X 的几何，用于去抖（避免拖拽时重复 configure）。 */
    private int[] mLastPushedGeometry;
    /** 打点：本次窗口的启动时刻与路径（由 XWindowService 通过 Intent 传入）。 */
    private long benchStartMs;
    private String benchPath = "cold";
    private Rect mCallbackAppBounds;
    private int mCallbackSource = BOUNDS_SOURCE_UNKNOWN;
    private long mCallbackToken;

    private static final int BOUNDS_SOURCE_UNKNOWN = 0;
    private static final int BOUNDS_SOURCE_USER_DRAG = 1;
    private static final int BOUNDS_SOURCE_REQUESTER = 2;
    private static final int BOUNDS_SOURCE_DISPLAY = 3;

    /**
     * framework 在 bounds 变化时、完整配置变更之前回调这里。
     *
     * <p>它<b>不替代</b> {@link #onConfigurationChanged(Configuration)}：资源、布局、标题栏那些
     * 仍然走配置变更。它替代的是原来"靠 {@code isMoving} + {@code postDelayed} 猜这次变化是
     * 不是自己引起的"那套做法——这里能拿到 source 和请求方 token，回声判定变成确定性的。
     */
    @Override
    public void onBoundsChanged(Rect bounds, Rect appBounds, int source, long geometryToken) {
        super.onBoundsChanged(bounds, appBounds, source, geometryToken);
        mCallbackBounds = bounds;
        mCallbackAppBounds = appBounds;
        mCallbackSource = source;
        mCallbackToken = geometryToken;
        FLog.d("GeometryToken", "task=" + getTaskId()
                + " bounds=" + bounds + " app=" + appBounds
                + " source=" + source + " token=" + geometryToken);
    }

    private void checkConfigBeforeExec(Configuration configuration, boolean newConfig){
        if(configuration == null || mXserviceWrapper == null || mAttribute == null){
            return;
        }
        //configuration:{1.0 ?mcc?mnc [zh_CN_#Hans] ldltr sw1080dp w1920dp h1031dp 160dpi xlrg long land finger qwerty/v/v -nav/h winConfig={ mBounds=Rect(0, 0 - 1920, 1080) mAppBounds=Rect(0, 0 - 1920, 1032) mWindowingMode=fullscreen mDisplayWindowingMode=fullscreen mActivityType=standard mAlwaysOnTop=undefined mRotation=ROTATION_0} s.3}, newConfig:true
        FLog.a("window", getWindowId(), "start checkConfigBeforeExec newConfig:" + newConfig);
        this.mConfiguration = configuration;
//        DeviceConfiguration displayConfig = DeviceConfiguration.parse(configuration.toString());
//        FLog.a("window", getWindowId(), "displayConfig:" + displayConfig);
        FLog.a("window", getWindowId(), "checkConfigBeforeExec: configuration:" + configuration);
        Pattern pattern = Pattern.compile("mWindowingMode=([a-zA-Z0-9_]+)");
        Matcher matcher = pattern.matcher(configuration.toString());
        if (matcher.find()) {
            String windowingMode = matcher.group(1);
            boolean wasFullscreen = isFullscreen;
            isFullscreen = TextUtils.equals(windowingMode, "fullscreen");
            if (wasFullscreen != isFullscreen) {
                // 全屏/还原切换时窗口外框语义会变（标题栏有无、可用高度差 44px），
                // 去抖记录必须清掉：否则"恢复后的几何"可能和更早的普通窗口几何相同，
                // 被误判为重复推送而跳过，表现为恢复后内容不刷新（mate-terminal 的现象）。
                mLastPushedGeometry = null;
                FLog.d("GeometryToken", "fullscreen changed -> reset push cache, fullscreen="
                        + isFullscreen);
            }
            boolean isFreeform = TextUtils.equals(windowingMode, "freeform");
            FLog.a("window", getWindowId(), "windowingMode:" + windowingMode
                    + " isCaptionShowing:" + isCaptionShowing());
        }
        //Android 14
        if (Build.VERSION.SDK_INT == 34 && isFullscreen) {
            return;
        }
        //no reason, when hide View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR must get from ""
        // 直接读 WindowConfiguration（集成打过补丁的 framework.jar 后可用），
        // 不再用 Configuration.toString() 的正则去抠 mBounds / mAppBounds。
        WindowConfiguration windowConfiguration = configuration.windowConfiguration;
        Rect geometry = null;
        if (windowConfiguration != null) {
            geometry = (isFullscreen && !isCaptionShowing())
                    ? windowConfiguration.getBounds()
                    : (windowConfiguration.getAppBounds() != null
                            ? windowConfiguration.getAppBounds()
                            : windowConfiguration.getBounds());
        }
        if (geometry != null) {
            int left = geometry.left;
            int top = geometry.top;
            int right = geometry.right;
            int bottom = geometry.bottom;

            float topMargin = isCaptionShowing() ? mDecorCaptionViewHeight : 0;
//            FLog.a(TAG, "topMargin: " + topMargin);
            Rect rect = new Rect(left, (int) (top + topMargin), right, bottom);
            FLog.a("window", getWindowId(), "checkConfigBeforeExec configure:" + rect +
                    " mDecorCaptionViewHeight:" + mDecorCaptionViewHeight +
                    " GLOBAL_DENSITY:" + GLOBAL_DENSITY);
            boolean samePosition = atSamePosition(rect);
            boolean sameSize = atSameSize(rect);
            // 这次 bounds 变化是不是"我们自己的 X→Android 同步"的回声：
            // 回声/宽限期方案已验证失败（mate-terminal 反而被改坏），先全部撤回，
            // 恢复"Android 几何总是推回 X"的原行为，再另找方案。
            if( (newConfig ||  !samePosition || !sameSize) /* &&  !isTaskMoving*/ ){
                // 上一轮把窗口最大化后关闭时，Android 的 task 和 X 侧窗口都会被恢复成最大化。
                // 此时 xfwm（fusionwindowmanager 的窗口管理内核）会把自己的最大化几何重新套用，
                // 我们下发的 rect 因此不生效，表现为「重开后尺寸对、位置差一个系统栏高度」。
                // 处理办法：本窗口第一次同步几何时，先显式取消 X 侧最大化，再下发几何。
                // 两件事分成两次调用（中间隔一帧），避免在 xfwm 的 configure 流程内部翻转状态机。
                if (!mXMaximizeCleared) {
                    mXMaximizeCleared = true;
                    mXserviceWrapper.setWindowingMode(mAttribute.getXID(), mAttribute.getWindow(), 0);
                    // 注意用 rect（本轮算出来的内容区）而不是 mAttribute 的旧值：
                    // mAttribute 里存的是上一次同步的结果，最大化重开时它比真实内容区高一个标题栏。
                    final int fixX = rect.left;
                    final int fixY = rect.top;
                    final int fixW = rect.right - rect.left;
                    final int fixH = rect.bottom - rect.top;
                    handler.postDelayed(() -> {
                        if (mXserviceWrapper != null) {
                            mXserviceWrapper.configureWindow(mAttribute.getWindowPtr(), mAttribute.getXID(),
                                    fixX, fixY, fixW, fixH);
                        }
                    }, 50);
                }
                updateAttribueOnly(rect);
                mXserviceWrapper.configureWindow(mAttribute.getWindowPtr(), mAttribute.getXID(),
                        (int) mAttribute.getOffsetX(), (int) mAttribute.getOffsetY(),
                        rect.right - rect.left, rect.bottom - rect.top);
            }
        }
//        if(!isTaskMoving){
        mXserviceWrapper.raiseWindow(mAttribute.getXID());
//        }
        InputManager.getInstance().setFocusView(getLorieView());

        if (isFullscreen) {
            handler.postDelayed(() -> {
                if(mXserviceWrapper == null /*|| isTaskMoving*/){
                    return;
                }
                mXserviceWrapper.configureWindow(mAttribute.getWindowPtr(), mAttribute.getXID(),
                        (int) mAttribute.getOffsetX(), (int) mAttribute.getOffsetY(),
                        mWindowRect.right - mWindowRect.left, mWindowRect.bottom - mWindowRect.top);
            },200);

        }

    }

    private void updateAttribueOnly(Rect rect) {
        FLog.a("window", getWindowId(), "updateAttribueOnly rect:" + rect);
        if (mAttribute == null) {
            return;
        }
        mWindowRect.set(rect);
        mAttribute.setRect(rect);
        getLorieView().setTag(R.id.WINDOW_ARRTRIBUTE, mAttribute);
    }

    /**
     * X 窗口类型/标题等属性变化的原地更新（宿主类型不变时）
     */
    private void applyWindowAttributeUpdate(WindowAttribute attr, Property prop) {
        FLog.a("window", getWindowId(), "applyWindowAttributeUpdate attr:" + attr + ", prop:" + prop);
        if (prop != null) {
            mProperty = prop;
            mAttribute.setProperty(prop);
            mAttribute.setSupportMotif(prop.getSupportMotif());
            String wmClass = prop.getWm_class();
            String netName = prop.getNet_name();
            this.title = TextUtils.isEmpty(netName)
                    ? (TextUtils.isEmpty(wmClass) ? APP_TITLE_PREFIX : APP_TITLE_PREFIX + ": " + wmClass)
                    : APP_TITLE_PREFIX + ": " + netName;
            if (prop.getIcon() != null && !isHiddenFromDock()) {
                ActivityManager.TaskDescription description = new ActivityManager.TaskDescription("FDE::TITLE::"+ title, prop.getIcon(), 0);
                setTaskDescription(description);
                broadcastTaskDescriptionUpdated(prop.getIcon());
            }
            setTitle("FDE::TITLE::"+ title);
        }
        if (attr != null) {
            mWindowRect.set(attr.getRect());
            mAttribute.setRect(attr.getRect());
            getLorieView().setTag(R.id.WINDOW_ARRTRIBUTE, mAttribute);
        }
    }

    private boolean atSameSize(Rect rect) {
        Rect r = mWindowRect;
        return ( r.right - r.left ) == ( rect.right - rect.left )
                && ( r.bottom - r.top ) == ( rect.bottom - rect.top );
    }

    private boolean atSamePosition(Rect rect) {
        Rect r = mWindowRect;
        return r.left == rect.left && r.top == rect.top ;
    }

    private boolean isCaptionShowing() {
        return captionShowing;
    }


    private void unmapXWindow() {
        FLog.a("window", getWindowId(), "unmapXWindow");
        if(mXserviceWrapper != null && mAttribute != null && !mXWindowUnmapped){
            WindowAttribute a = mAttribute;
            mXserviceWrapper.windowChanged(null, a.getOffsetX(),
                    a.getOffsetY(), a.getWidth(), a.getHeight(), a.getIndex(),
                    a.getWindowPtr(), a.getXID());
            unmapXWindowForHost();
        }
    }

    /** unmap X 客户端窗口（以及它所在的 frame），让 X 客户端停止提交帧。 */
    private void unmapXWindowForHost() {
        if (mXserviceWrapper == null || mAttribute == null || mXWindowUnmapped) {
            return;
        }
        WindowAttribute a = mAttribute;
        long frame = a.getXID();
        long client = a.getWindow();
        // XID 是 android_frame；window/child 是真正绘制内容的客户端窗口。
        // 两个都要 unmap：只 unmap frame 时客户端可能仍保持自己的 map 状态继续渲染。
        if (client != 0 && client != frame) {
            mXserviceWrapper.unmapWindow(a.getIndex(), a.getWindowPtr(), client);
        }
        if (frame != 0) {
            mXserviceWrapper.unmapWindow(a.getIndex(), a.getWindowPtr(), frame);
        }
        mXWindowUnmapped = true;
        FLog.a("window", getWindowId(), "unmapXWindowForHost frame:" + Long.toHexString(frame)
                + " client:" + Long.toHexString(client));
    }

    private void mapXWindow() {
        FLog.a("window", getWindowId(), "mapXWindow");
        if(mXserviceWrapper != null && mAttribute != null && mXWindowUnmapped){
            WindowAttribute a = mAttribute;
            long frame = a.getXID();
            long client = a.getWindow();
            if (frame != 0) {
                mXserviceWrapper.mapWindow(a.getIndex(), a.getWindowPtr(), frame);
            }
            if (client != 0 && client != frame) {
                mXserviceWrapper.mapWindow(a.getIndex(), a.getWindowPtr(), client);
            }
            mXWindowUnmapped = false;
        }
    }

    /**
     * 恢复可见：先重绑 FDE Surface（清 discard），再 map X frame/client。
     * 如果 Surface 还没就绪就先保持 X 窗口 unmapped，等 surfaceChanged 重绑后再 map。
     */
    private void restoreHiddenWindowIfNeeded() {
        if (!mXWindowUnmapped || mAttribute == null || mXserviceWrapper == null
                || mRestartingForTypeChange || isWarmPlaceholder()) {
            return;
        }
        if (!rebindSurfaceForVisible()) {
            return;
        }
        mapXWindow();
    }

    /** 恢复可见时主动按当前几何重绑 FDE Surface；复用已有 layer tree，不会重建层。 */
    private boolean rebindSurfaceForVisible() {
        LorieView view = getLorieView();
        if (mAttribute == null || mXserviceWrapper == null || mRestartingForTypeChange
                || isWarmPlaceholder() || view == null) {
            return false;
        }
        Surface surface = view.getHolder().getSurface();
        if (surface == null || !surface.isValid()) {
            return false;
        }
        serviceWindowChange(surface, mAttribute.getOffsetX(), mAttribute.getOffsetY(),
                mAttribute.getWidth(), mAttribute.getHeight(),
                mAttribute.getIndex(), mAttribute.getWindowPtr(), mAttribute.getXID());
        return true;
    }

    private void closeXWindow() {
        FLog.a("window", getWindowId(), "closeXWindow");
        if (mAttribute == null) {
            return;
        }
        serviceWindowChange(getLorieView().getHolder().getSurface(),
                0, 0,-1, -1,
                mAttribute.getIndex(),mAttribute.getWindowPtr(), mAttribute.getXID());
        if(mXserviceWrapper != null){
            WindowAttribute a = mAttribute;
            mXserviceWrapper.windowChanged(null, a.getOffsetX(),
                    a.getOffsetY(), a.getWidth(), a.getHeight(), a.getIndex(),
                    a.getWindowPtr(), a.getXID());
            mXserviceWrapper.closeWindow(a.getIndex(), a.getWindowPtr(), a.getXID());
        }
    }

    private void setDecorCaptionViewFocuseable(boolean focusable) {
        FLog.a("window", getWindowId(), "setDecorCaptionViewFocuseable:" + focusable);
        if(mFrameworkOperations != null) {
            mFrameworkOperations.setDecorCaptionViewFocuseable(this, focusable);
        }

    }

    /**
     * Surface 尺寸变化：只把 Surface 交给 native 渲染，**不**在这里推 X 窗口几何。
     *
     * <p>X 窗口几何统一由 {@link #checkConfigBeforeExec} 按 Configuration 计算下发。
     * 原来这里会拿 LorieView 的屏幕位置 + Surface 尺寸再推一次 configureWindow，但退出
     * 全屏时这个回调先于标题栏重排触发：那一刻 LorieView 还铺满整个 task（位置=任务顶、
     * 高度=任务高），拿它推 X 窗口会把窗口顶到 Android 恢复位置上方 44px（现场：
     * 14:42:19 的 configureWindow(269,131,1382x777)），随后 WM 回传几何又触发一次
     * resizeTask(269,87)，窗口就在恢复后 ~200ms 往上"跳"44px。
     *
     * <p>mate-terminal 原来还有一条 300ms 延迟重推，它把"执行时才读的 attribute offset"
     * 和"入队时捕获的 Surface 尺寸"拼在一起，落地的矩形从未存在过（777 vs 763），
     * 一并去掉。
     */
    private void onSurfaceRealSizeChanged(Surface sfc, int width, int height) {
        FLog.a("window", getWindowId(), "onSurfaceRealSizeChanged "
                + "sfc = [" + sfc + "], width = [" + width + "], height = [" + height + "]");
        if (mAttribute == null || mXserviceWrapper == null) {
            return;
        }
        // 内容尺寸对账（reconcileTaskSizeWithSurface）随预热方案一起停用：
        // 对冷启动窗口没有收益，反而可能引入额外 resize。
        // 只负责渲染用的 Surface 绑定；几何正常由 checkConfigBeforeExec 决定。
        mXserviceWrapper.raiseWindow(mAttribute.getXID());
        InputManager.getInstance().setFocusView(getLorieView());
        serviceWindowChange(
                sfc,
                mAttribute.getOffsetX(),
                mAttribute.getOffsetY(),
                mAttribute.getWidth(),
                mAttribute.getHeight(),
                mAttribute.getIndex(),
                mAttribute.getWindowPtr(),
                mAttribute.getXID()
        );
        FdeBench.surfaceBound(mAttribute.getXID());
        if (benchStartMs > 0) {
            FLog.d("FdeBench", "bound xid=" + Long.toHexString(mAttribute.getXID())
                    + " path=" + benchPath + " total=" + (System.currentTimeMillis() - benchStartMs) + "ms");
            benchStartMs = 0;
        }
        needSurface = false;
    }

    /**
     * 内容尺寸对账：surface 的真实宽高和任务内容区差超过阈值时，用 resizeTask 修正任务。
     *
     * <p>只处理"任务比内容小/大很多"的情况，避免和正常的双向同步打架；位置保持任务当前位置。
     */
    private void reconcileTaskSizeWithSurface(int width, int height) {
        if (width <= 0 || height <= 0) {
            return;
        }
        final int contentW = mWindowRect.width();
        final int contentH = mWindowRect.height();
        if (Math.abs(contentW - width) <= 4 && Math.abs(contentH - height) <= 4) {
            return;
        }
        Rect rect = new Rect(mWindowRect.left, mWindowRect.top,
                mWindowRect.left + width, mWindowRect.top + height);
        FLog.a("window", getWindowId(), "reconcileTaskSize surface=" + width + "x" + height
                + " content=" + contentW + "x" + contentH + " -> resizeTask " + rect);
        try {
            ActivityTaskManager taskManager =
                    (ActivityTaskManager) getSystemService("activity_task");
            taskManager.resizeTask(getTaskId(), rect);
            updateAttribueOnly(rect);
        } catch (Throwable t) {
            FLog.a("window", getWindowId(), "reconcileTaskSize failed: " + t);
        }
    }

    private void serviceWindowChange(Surface sfc, float x, float y, float w, float h, int index, long pWin, long window) {
        if (mXserviceWrapper == null) {
            return;
        }
        if (window == 0) {
            // 预热宿主还没有 XID 可绑：先把 surface 存下来，claim 时立刻用上，
            // 避免把 surface 绑到一个不存在的窗口 0 上。
            if (sfc != null && sfc.isValid()) {
                warmSurface = sfc;
            }
            return;
        }
        if(sfc != null && (w !=-1 && h != -1)){
            mSurfaces.put(window, sfc);
        }

        if(sfc == null && w ==-1 && h == -1 && mSurfaces.get(window) == null){
            return;
        }

        FLog.k("window", getWindowId(), "serviceWindowChange() called with: sfc = [" + sfc + "], x = [" + x + "], y = [" + y + "], w = [" + w + "], h = [" + h + "], index = [" + index + "], mTaskState = [" + mTaskState + "], window = [" + Long.toHexString(window) + "]");
        if (window != 0 && sfc != null && sfc.isValid() && w > 0 && h > 0 && benchStartMs > 0) {
            final long clickTs = FdeBench.consumeClick();
            FLog.d("FdeBench", "bound xid=" + Long.toHexString(window)
                    + " path=" + benchPath + " total=" + (System.currentTimeMillis() - benchStartMs) + "ms"
                    + (clickTs > 0 ? " clickTotal=" + (System.currentTimeMillis() - clickTs) + "ms" : ""));
            benchStartMs = 0;
        }
        mXserviceWrapper.windowChanged(sfc, x, y, w, h, index, pWin, window);
    }

    @Subscribe(threadMode = ThreadMode.MAIN,priority = 1)
    public void onReceiveMsg(EventMessage message){
        if(mAttribute == null || message == null || message.getProperty() == null){
            return;
        }
        if(mAttribute.getXID() != message.getProperty().getTransientfor()){
            return;
        }
        if (Objects.requireNonNull(message.getType()) == EventType.X_UNMODAL_ACTIVITY) {
            FLog.a("window", getWindowId(), "onReceiveMsg:" + message.getType().usefor);
            getWindow().clearFlags(FLAG_NOT_FOCUSABLE |
                    FLAG_NOT_TOUCHABLE);
        }
    }

    public void configureFromXIfNeed() {
        //todo check
        configureFromX();
    }

    public synchronized void configureFromX() {
        FLog.a("window", getWindowId(), "configureFromX mConfigureRect:" + mConfigureRect);
        if(mConfigureRect != null /*&& !isTaskMoving*/){
            if(mAttribute == null || mXserviceWrapper == null){
                return;
            }
            mAttribute.setRect(mConfigureRect);
            mWindowRect = mConfigureRect;
            Rect rect = mConfigureRect;
            if(isCaptionShowing()){
                rect.top = mConfigureRect.top - mDecorCaptionViewHeight;
            }
            @SuppressLint("WrongConstant")
            ActivityTaskManager taskManager = (ActivityTaskManager)getSystemService("activity_task");
            taskManager.resizeTask(getTaskId(), rect);
            mXserviceWrapper.raiseWindow(mAttribute.getXID());
            InputManager.getInstance().setFocusView(getLorieView());
            mConfigureRect = null;
        }
    }

    /**
     *============================================ about X floatview ==================================================
     */
    private void addFloatView(WindowAttribute attr) {
//        synchronized (mFloatViewSync) {
        FLog.a("float", getWindowId(), "addFloatView attr:" + attr);
        View floatView = LayoutInflater.from(this).inflate(R.layout.widget_floating_view,null,false);
        WindowManager.LayoutParams floatParams = createLayoutParams();
        floatWindow = createWindow( (int)attr.getOffsetX(),(int)attr.getOffsetY(),
                (int)attr.getWidth(),
                (int) attr.getHeight(),
                floatView, floatParams);
        floatWindow.updateViewLayout(floatView,floatParams);
        LorieView widgetView = floatView.findViewById(R.id.widget_view);
        // 浮层：Surface 尺寸必须等于 X 窗口尺寸，不做全局分辨率的等比裁剪
        widgetView.setFloatingPopup(true);
        widgetView.updateCoordinate(attr);
        widgetView.setCallback(new LorieView.Callback() {
            @Override
            public void changed(Surface sfc, int surfaceWidth, int surfaceHeight, int screenWidth, int screenHeight) {
                try {
                    // 这里必须用 X 侧最新的几何（widgetView 里保存的 coordinate），
                    // 不能用创建时的 attr：那个 attr 是冻结的，会把已经缩小的窗口
                    // 又顶回旧尺寸，和客户端形成 439 <-> 376 的拉锯。
                    WindowAttribute current = widgetView.getAttribute();
                    serviceWindowChange(sfc, current.getOffsetX(), current.getOffsetY(),
                            current.getWidth(), current.getHeight(),
                            current.getIndex(), current.getWindowPtr(), current.getXID());
                } catch (Exception e) {
                    Log.e(TAG, "serviceWindowChange Exception:" + e);
                }
            }

            @Override
            public void realSizeChanged(Surface sfc, int width, int height) {
                // 只把 Surface 的尺寸告诉 native，不要反过来改 X 窗口的几何：
                // 视图尺寸是布局结果，窗口尺寸是客户端的决定，两边互相写会死循环。
                WindowAttribute current = widgetView.getAttribute();
                try {
                    serviceWindowChange(sfc, current.getOffsetX(), current.getOffsetY(),
                            current.getWidth(), current.getHeight(),
                            current.getIndex(), current.getWindowPtr(), current.getXID());
                } catch (Exception e) {
                    Log.e(TAG, "serviceWindowChange Exception:" + e);
                }
            }

            @Override
            public void onSurfaceDestroy(Surface sfc) {
                try {
                    serviceWindowChange(null, 0, 0, -1, -1, attr.getIndex(), attr.getWindowPtr(), attr.getXID());
                } catch (Exception e) {
                    Log.e(TAG, "serviceWindowChange Exception:" + e);
                }
            }
        });
        InputEventSender inputEventSender = new InputEventSender(widgetView);
        inputEventSender.setEventInterface(mXserviceWrapper);
        TouchInputHandler inputHandler = new TouchInputHandler(this, new RenderStub.NullStub() {
            @Override
            public void swipeDown() {
                toggleExtraKeys();
            }
        }, inputEventSender);
        floatView.setOnTouchListener((v, e) -> inputHandler.handleTouchEvent(floatView, widgetView, e));
        floatView.setOnHoverListener((v, e) -> inputHandler.handleTouchEvent(floatView, widgetView, e));
        floatView.setOnGenericMotionListener((v, e) -> inputHandler.handleTouchEvent(floatView, widgetView, e));
        widgetView.setOnCapturedPointerListener((v, e) -> inputHandler.handleTouchEvent(widgetView, widgetView, e));
        floatView.setOnCapturedPointerListener((v, e) -> inputHandler.handleTouchEvent(widgetView, widgetView, e));
        widgetView.setOnKeyListener(mLorieKeyListener);
        mFloatViews.put(attr.getXID(), floatView);
//        }
    }

    public WindowManager createWindow(int x, int y, int width, int height, View view,
                                      WindowManager.LayoutParams params){
        WindowManager windowManager = (WindowManager) this.getSystemService(WINDOW_SERVICE);
        DisplayMetrics displayMetrics = new DisplayMetrics();
        windowManager.getDefaultDisplay().getMetrics(displayMetrics);
        params.width = width;
        params.height = height;
        params.x = x;
        params.y = y;
        params.gravity = Gravity.TOP | Gravity.START;
        windowManager.addView(view,params);
        return windowManager;
    }

    public WindowManager.LayoutParams createLayoutParams() {
        WindowManager.LayoutParams params = new WindowManager.LayoutParams();
        params.flags = WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL
                | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_SCALED
                | WindowManager.LayoutParams.FLAG_LAYOUT_INSET_DECOR
                | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN;
//        if (Build.VERSION.SDK_INT >= 26) {
        params.type = 2024; //WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY;
//        } else {
//            params.type = WindowManager.LayoutParams.TYPE_SYSTEM_ALERT;
//        }
        if (SDK_INT >= VERSION_CODES.R) {
            params.setFitInsetsTypes(0);
        }
        params.format = PixelFormat.RGBA_8888;
        return params;
    }


    private void stopFloatView(WindowAttribute attr) {
//        synchronized (mFloatViewSync){
        FLog.a("float", getWindowId(), "stopFloatView attr:" + attr);
        if(attr == null || mFloatViews.isEmpty()){
            return;
        }
        View floatView = mFloatViews.get(attr.getXID());
        if(floatWindow != null && floatView != null && floatView.isAttachedToWindow()){
            floatWindow.removeView(floatView);
        }
        mFloatViews.remove(attr.getXID());
//        }
    }

    private void updateFloatView(WindowAttribute attr, View floatView) {
//        synchronized (mFloatViewSync){
        if(floatWindow != null && floatView != null && floatView.isAttachedToWindow()){
            WindowManager.LayoutParams params = createLayoutParams();
            params.width = (int) attr.getWidth();
            params.height = (int) attr.getHeight();
            params.x = (int) attr.getOffsetX();
            params.y = (int) attr.getOffsetY();
            params.gravity = Gravity.TOP | Gravity.START;
            LorieView widgetView = floatView.findViewById(R.id.widget_view);
            widgetView.updateCoordinate(attr);
            floatWindow.updateViewLayout(floatView, params);
            // 不要在这里把几何写回 X 窗口：ConfigureNotify 广播是异步、带延迟的，
            // 队列里可能同时排着 439x305 和 376x241 两条旧消息，每条都 configureWindow
            // 一次就会和客户端形成"我改回去、它改回来"的拉锯（日志里那个 439<->376）。
            // X 窗口的几何以客户端为准，浮层只负责跟随。
        }
//        }
    }

    private void stopFloatViews() {
//        synchronized (mFloatViewSync){
        FLog.a("float", getWindowId(), "stopFloatViews");
        for(Map.Entry set: mFloatViews.entrySet()){
            View floatView = (View) set.getValue();
            if(floatView.isAttachedToWindow()){
                if(floatWindow != null){
                    floatWindow.removeView(floatView);
                }
                mFloatViews.remove(set.getKey());
            }
        }
//        }
    }


    private void showFloatView() {
        FLog.a("float", getWindowId(), "showFloatView");
        for(Map.Entry set: mFloatViews.entrySet()){
            View view = (View) set.getValue();
            if(view.isAttachedToWindow()){
                view.setVisibility(View.VISIBLE);
            }
        }
    }

    /**
     *============================================ about event  ==================================================
     */
    @SuppressLint("ClickableViewAccessibility")
    private void initStylusAuxButtons() {
        SharedPreferences p = PreferenceManager.getDefaultSharedPreferences(this);
        boolean stylusMenuEnabled = p.getBoolean("showStylusClickOverride", false);
        final float menuUnselectedTrasparency = 0.66f;
        final float menuSelectedTrasparency = 1.0f;
        Button left = findViewById(R.id.button_left_click);
        Button right = findViewById(R.id.button_right_click);
        Button middle = findViewById(R.id.button_middle_click);
        Button visibility = findViewById(R.id.button_visibility);
        LinearLayout overlay = findViewById(R.id.mouse_helper_visibility);
        LinearLayout buttons = findViewById(R.id.mouse_helper_secondary_layer);
        overlay.setOnTouchListener((v, e) -> true);
        overlay.setOnHoverListener((v, e) -> true);
        overlay.setOnGenericMotionListener((v, e) -> true);
        overlay.setOnCapturedPointerListener((v, e) -> true);
        overlay.setVisibility(stylusMenuEnabled ? View.VISIBLE : View.GONE);
        View.OnClickListener listener = view -> {
            TouchInputHandler.STYLUS_INPUT_HELPER_MODE = (view.equals(left) ? 1 : (view.equals(middle) ? 2 : (view.equals(right) ? 3 : 0)));
            left.setAlpha((TouchInputHandler.STYLUS_INPUT_HELPER_MODE == 1) ? menuSelectedTrasparency : menuUnselectedTrasparency);
            middle.setAlpha((TouchInputHandler.STYLUS_INPUT_HELPER_MODE == 2) ? menuSelectedTrasparency : menuUnselectedTrasparency);
            right.setAlpha((TouchInputHandler.STYLUS_INPUT_HELPER_MODE == 3) ? menuSelectedTrasparency : menuUnselectedTrasparency);
            visibility.setAlpha(menuUnselectedTrasparency);
        };

        left.setOnClickListener(listener);
        middle.setOnClickListener(listener);
        right.setOnClickListener(listener);

        visibility.setOnClickListener(view -> {
            if (buttons.getVisibility() == View.VISIBLE) {
                buttons.setVisibility(View.GONE);
                visibility.setAlpha(menuUnselectedTrasparency);
                int m = TouchInputHandler.STYLUS_INPUT_HELPER_MODE;
                visibility.setText(m == 1 ? "L" : (m == 2 ? "M" : (m == 3 ? "R" : "U")));
            } else {
                buttons.setVisibility(View.VISIBLE);
                visibility.setAlpha(menuUnselectedTrasparency);
                visibility.setText("X");

                //Calculate screen border making sure btn is fully inside the view
                float maxX = frm.getWidth() - 4 * left.getWidth();
                float maxY = frm.getHeight() - 4 * left.getHeight();

                //Make sure the Stylus menu is fully inside the screen
                overlay.setX(MathUtils.clamp(overlay.getX(), 0, maxX));
                overlay.setY(MathUtils.clamp(overlay.getY(), 0, maxY));

                int m = TouchInputHandler.STYLUS_INPUT_HELPER_MODE;
                listener.onClick(m == 1 ? left : (m == 2 ? middle : (m == 3 ? right : left)));
            }
        });
        //Simulated mouse click 1 = left , 2 = middle , 3 = right
        TouchInputHandler.STYLUS_INPUT_HELPER_MODE = 1;
        listener.onClick(left);

        visibility.setOnLongClickListener(v -> {
            v.startDragAndDrop(ClipData.newPlainText("", ""), new View.DragShadowBuilder(visibility) {
                public void onDrawShadow(Canvas canvas) {}
            }, null, View.DRAG_FLAG_GLOBAL);

            frm.setOnDragListener((v2, event) -> {
                //Calculate screen border making sure btn is fully inside the view
                float maxX = frm.getWidth() - visibility.getWidth();
                float maxY = frm.getHeight() - visibility.getHeight();

                switch (event.getAction()) {
                    case DragEvent.ACTION_DRAG_LOCATION:
                        //Center touch location with btn icon
                        float dX = event.getX() - visibility.getWidth() / 2.0f;
                        float dY = event.getY() - visibility.getHeight() / 2.0f;

                        //Make sure the dragged btn is inside the view with clamp
                        overlay.setX(MathUtils.clamp(dX, 0, maxX));
                        overlay.setY(MathUtils.clamp(dY, 0, maxY));
                        break;
                    case DragEvent.ACTION_DRAG_ENDED:
                        //Make sure the dragged btn is inside the view
                        overlay.setX(MathUtils.clamp(overlay.getX(), 0, maxX));
                        overlay.setY(MathUtils.clamp(overlay.getY(), 0, maxY));
                        break;
                }
                return true;
            });

            return true;
        });
    }

    void onReceiveConnection() {
        try {
            if (mXserviceWrapper.isAviable()) {
                FLog.a("event", getWindowId(), "Extracting logcat fd.");
                tryConnect();
            }
        } catch (Exception e) {
            Log.e(TAG, "Something went wrong while we were establishing connection", e);
        }
    }

    void tryConnect() {
        if (mClientConnected)
            return;
        try {
            FLog.a("event", getWindowId(), "tryConnect");
            ParcelFileDescriptor fd = mXserviceWrapper == null ? null : mXserviceWrapper.getXConnection();
            if (fd != null) {
                FLog.a("event", getWindowId(), "tryConnect ok fd:" + fd);
                LorieView.connect(fd.detachFd());
            }
        } catch (Exception e) {
            Log.e(TAG, "Something went wrong while we were establishing connection", e);
            mXserviceWrapper.disableService();
            // We should reset the View for the case if we have sent it's surface to the client.
            getLorieView().regenerate();
        }
    }

    private void detectViewRequestFocus() {
        detectEventEditText.setFocusable(true);
        detectEventEditText.setFocusableInTouchMode(true);
        detectEventEditText.requestFocus();
    }

    public void onTextViewClicked(View view) {
        detectEventEditText.requestFocus();
        detectEventEditText.setFocusableInTouchMode(true);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if (event != null && event.getActionMasked() == MotionEvent.ACTION_SCROLL && mInputHandler != null) {
            LorieView lorieView = getLorieView();
            if (lorieView != null && lorieView.getParent() instanceof View) {
                return mInputHandler.handleTouchEvent((View) lorieView.getParent(), lorieView, event);
            }
        }
        return super.dispatchGenericMotionEvent(event);
    }

    public LorieView getLorieView() {
        return findViewById(R.id.lorieView);
    }

    public ViewPager getTerminalToolbarViewPager() {
        return findViewById(R.id.terminal_toolbar_view_pager);
    }

    public void toggleExtraKeys(boolean visible, boolean saveState) {
        runOnUiThread(() -> {
            SharedPreferences preferences = PreferenceManager.getDefaultSharedPreferences(this);
            boolean enabled = preferences.getBoolean("showAdditionalKbd", true);
            ViewPager pager = getTerminalToolbarViewPager();
            ViewGroup parent = (ViewGroup) pager.getParent();
            boolean show = enabled && mClientConnected && visible;

            if (show) {

            } else {
                parent.removeView(pager);
                parent.addView(pager, 0);
            }

            if (enabled && saveState) {
                SharedPreferences.Editor edit = preferences.edit();
                edit.putBoolean("additionalKbdVisible", show);
                edit.commit();
            }

            pager.setVisibility(View.GONE);

//            getLorieView().requestFocus();
        });
    }

    public void toggleExtraKeys() {
        int visibility = getTerminalToolbarViewPager().getVisibility();
        toggleExtraKeys(visibility != View.VISIBLE, true);
//        getLorieView().requestFocus();
    }

    public boolean handleKey(KeyEvent e) {
        FLog.a("event", getWindowId(), "handleKey: e:" + e);
        boolean filterOutWinKey = false;
        if (filterOutWinKey && (e.getKeyCode() == KEYCODE_META_LEFT || e.getKeyCode() == KEYCODE_META_RIGHT || e.isMetaPressed()))
            return false;
        mLorieKeyListener.onKey(getLorieView(), e.getKeyCode(), e);
        return true;
    }

    private final IActivityCallback.Stub iActivityCallback = new IActivityCallback.Stub() {
        @Override
        public boolean startDecorMovingTask(float startX, float startY, long window) throws RemoteException {
            if (mAttribute != null && mAttribute.getXID() == window) {
//                if (mFrameworkOperations.startDecorMovingTask(startX, startY)) {
                isTaskMoving = true;
                FLog.a(TAG, "startDecorMovingTask() called with: startX = [" + startX + "], startY = [" + startY + "], isTaskMoving = [" + isTaskMoving + "]");
                mInputHandler.setMoveTask(isTaskMoving);
                return true;
//                }
            }
            return false;
        }

        @Override
        public void finisDecorMovingTask(long window) throws RemoteException {
            if(mAttribute != null && mAttribute.getXID() == window){
//                mFrameworkOperations.finisDecorMovingTask();
                FLog.a(TAG, "finisDecorMovingTask: isTaskMoving:" + isTaskMoving);
                isTaskMoving = false;
                mInputHandler.setMoveTask(isTaskMoving);
            }
        }

        @Override
        public boolean finishActivity(long window) throws RemoteException {
            if(mAttribute != null && mAttribute.getXID() == window){
                FLog.a(TAG, getWindowId(),"finisActivity: window:" + Long.toHexString(window));
                // binder 线程回调，finish 必须回到主线程执行
                runOnUiThread(MainActivity.this::finish);
                return true;
            }
            return false;
        }

        @Override
        public boolean finishActivityForRestart(long window) throws RemoteException {
            if(mAttribute != null && mAttribute.getXID() == window){
                FLog.a(TAG, getWindowId(),"finishActivityForRestart: window:" + Long.toHexString(window));
                runOnUiThread(() -> {
                    mRestartingForTypeChange = true;
                    finish();
                });
                return true;
            }
            return false;
        }

        @Override
        public void configureActivity(long window, int x, int y, int width, int height) {
            if (mAttribute == null || mAttribute.getXID() != window) {
                return;
            }
            // binder 线程回调：几何处理（resizeTask / configureWindow）必须回主线程
            handler.post(() -> {
                if (mAttribute == null || mAttribute.getXID() != window) {
                    return;
                }
                FLog.a("event", getWindowId(), "configureActivity: window:" + Long.toHexString(window)
                        + " rect:(" + x + "," + y + ") " + width + "x" + height
                        + " isFullscreen:" + isFullscreen);
                mConfigureRect = new Rect(x, y, x + width, y + height);
                if (!isFullscreen) {
                    configureFromX();
                } else if (mXserviceWrapper != null) {
                    // 全屏时保持旧行为：把当前内容区重新推给 X
                    mXserviceWrapper.configureWindow(mAttribute.getWindowPtr(), mAttribute.getXID(),
                            (int) mAttribute.getOffsetX(), (int) mAttribute.getOffsetY(),
                            mWindowRect.right - mWindowRect.left, mWindowRect.bottom - mWindowRect.top);
                }
            });
        }
    };

    public  class XserverActionReceiver extends BroadcastReceiver {

        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null) {
                return;
            }
            try {
                handleXserverAction(intent);
            } catch (Throwable t) {
                // 广播发往整个 com.fde.x11 包，所有宿主都会收到；单个宿主的状态/数据
                // 异常绝不能抛到主线程把整个进程（连同全部 X 窗口宿主）一起带走。
                Log.e(TAG, "XserverActionReceiver failed action=" + intent.getAction(), t);
            }
        }

        private void handleXserverAction(Intent intent) {
            if (ACTION_START.equals(intent.getAction())
                    && mXserviceWrapper != null
                    && !mClientConnected) {
                try {
                    Objects.requireNonNull(mXserviceWrapper.service).asBinder().linkToDeath(() -> {
                        mXserviceWrapper.disableService();
                        Xserver.requestConnection();
                        FLog.a("event", getWindowId(), "disconnect");
                        runOnUiThread(() -> clientConnectedStateChanged(false)); //recreate()); //onPreferencesChanged(""));
                    }, 0);
                    onReceiveConnection();
                } catch (Exception e) {
                    FLog.e(TAG + ":" + getWindowId(), "Something went wrong while we extracted connection details from binder." + e.getMessage());
                }
            } else if (ACTION_STOP.equals(intent.getAction())) {
                finishAffinity();
            } else if (ACTION_PREFERENCES_CHANGED.equals(intent.getAction())) {
                FLog.d(TAG, "preference: " + intent.getStringExtra("key"));
            } else if (DESTROY_ACTIVITY_FROM_X.equals(intent.getAction())) {
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                FLog.a("event", "DESTROY_ACTIVITY_FROM_X: attr = [" + attr + "], mAttribute = [" + mAttribute + "]");
                if (mAttribute != null && attr != null && mAttribute.getXID() == attr.getXID() && mAttribute.getIndex() == attr.getIndex()) {
                    FLog.a("event", getWindowId(), "onReceive: " + "DESTROY_ACTIVITY_FROM_X" + " attr:" + attr + " mAttribute:" + mAttribute);
                    killSelf = true;
                    finish();
                    App.getApp().stopingActivityWindow.add(mAttribute.getXID());
                }
            } else if (START_ACTIVITY_FROM_X.equals(intent.getAction())) {
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                if (mAttribute != null && attr != null && mAttribute.getXID() == attr.getTaskTo()) {
                    ActivityOptions options = ActivityOptions.makeBasic();
                    options.setLaunchBounds(new Rect((int) attr.getOffsetX(),
                            (int) (attr.getOffsetY()),
                            (int) (attr.getWidth() + attr.getOffsetX()),
                            (int) (attr.getHeight() + attr.getOffsetY())));
                    Intent actIntent = new Intent(MainActivity.this, MainActivity.MainActivity11.class);
                    if (attr.getProperty() != null) {
                        actIntent.putExtra(X_WINDOW_PROPERTY, attr.getProperty());
                        FLog.a(TAG, "startActLikeWindowWithDecorHeight: netname:" + attr.getProperty().getNet_name());
                        FLog.a(TAG, "startActLikeWindowWithDecorHeight: wmclass:" + attr.getProperty().getWm_class());
                        actIntent.putExtra("X11_titile", attr.getProperty().getNet_name());
                    }
                    try {
                        Method method = ActivityOptions.class.getMethod("setLaunchWindowingMode", int.class);
                        method.invoke(options, 5); // change to freeform mode
                    } catch (Exception e) {
                        FLog.e(TAG, "setLaunchWindowingMode failed: " + e);
                    }
                    actIntent.putExtra(X_WINDOW_ATTRIBUTE, attr);
                    actIntent.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    startActivity(actIntent, options.toBundle());
                }
            } else if (STOP_WINDOW_FROM_X.equals(intent.getAction())) {
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                FLog.a("event", "STOP_WINDOW_FROM_X: attr = [" + attr + "], mAttribute = [" + mAttribute + "]");
                if (mAttribute != null && attr != null && mAttribute.getXID() == attr.getXID()
                        && mXserviceWrapper.isAviable() //fix some delay broadcast
//                        && mAttribute.getWindowPtr() == attr.getWindowPtr()
//                        && mProperty!=null && mProperty.getSupportDeleteWindow() == 1
//                        && App.getApp().stopingActivityWindow.contains(attr.getWindowPtr())
                ) {
                    FLog.a("event", getWindowId(), "onReceive: " +
                            "STOP_WINDOW_FROM_X" + " attr:" + attr);
                    finish();
                }
            } else if (HIDE_WINDOW_FROM_X.equals(intent.getAction())) {
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                FLog.a("event", "HIDE_WINDOW_FROM_X: attr = [" + attr + "], mAttribute = [" + mAttribute + "]");
                if (mAttribute != null && attr != null && mAttribute.getXID() == attr.getXID()
                        && mXserviceWrapper.isAviable() //fix some delay broadcast
                ) {
                    FLog.a("event", getWindowId(), "onReceive: " +
                            "HIDE_WINDOW_FROM_X" + " attr:" + attr);
                    MainActivity.this.moveTaskToBack(true);
//                    am.moveTaskToBack(true, getTaskId());
                }
            } else if(SHOW_WINDOW_FROM_X.equals(intent.getAction())){
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                FLog.a("event", "SHOW_WINDOW_FROM_X: attr = [" + attr + "], mAttribute = [" + mAttribute + "]");
                if (mAttribute != null && attr != null && mAttribute.getXID() == attr.getXID()
                        && mXserviceWrapper.isAviable() //fix some delay broadcast
                ) {
                    FLog.a("event", getWindowId(), "onReceive: " +
                            "SHOW_WINDOW_FROM_X" + " attr:" + attr);
//                    am.moveTaskToFront(MainActivity.this.getTaskId(), MOVE_TASK_NO_USER_ACTION);
//                    MainActivity.this.movef(true);
//                    am.moveTaskToBack(true, getTaskId());
                }

            }else if(MODALED_ACTION_ACTIVITY_FROM_X.equals(intent.getAction())){
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                Property property = intent.getParcelableExtra(ACTION_X_WINDOW_PROPERTY);
                if(mAttribute != null && attr != null && property != null
                        && property.getTransientfor() == mAttribute.getXID()){
                    FLog.a("event", getWindowId(), "onReceive: "  +
                            "MODALED_ACTION_ACTIVITY_FROM_X"  + " property:" + property);
                    getWindow().addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
//                            |FLAG_NOT_TOUCHABLE
                    );
                    setDecorCaptionViewFocuseable(false);
                }
            } else if(UNMODALED_ACTION_ACTIVITY_FROM_X.equals(intent.getAction())){
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                if(mAttribute != null && attr != null ){
                    FLog.a("event", getWindowId(), "onReceive: "  +
                            "UNMODALED_ACTION_ACTIVITY_FROM_X"  + " attr:" + attr);
                    getWindow().clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
//                            |FLAG_NOT_TOUCHABLE
                    );
                    setDecorCaptionViewFocuseable(true);
                }
            } else if(UPDATE_ACTIVITY_FROM_X.equals(intent.getAction())){
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                Property prop = intent.getParcelableExtra(ACTION_X_WINDOW_PROPERTY);
                FLog.a("event", getWindowId(), "onReceive: UPDATE_ACTIVITY_FROM_X attr:" + attr);
                if(mAttribute != null && attr != null && mAttribute.getXID() == attr.getXID()){
                    applyWindowAttributeUpdate(attr, prop);
                }
            } else if(ACTION_UPDATE_ICON.equals(intent.getAction())){
                long windowId = intent.getLongExtra("window_id", 0);
                FLog.a(TAG, "ACTION_UPDATE_ICON: " + getTitle() + ", windowId:" + windowId + " " + mAttribute) ;
                if(mAttribute !=  null && (windowId == mAttribute.getXID() || windowId == mAttribute.getWindow())
                        && !isHiddenFromDock()){
                    Bitmap windowIcon = intent.getParcelableExtra("window_icon");
                    ActivityManager.TaskDescription description = new ActivityManager.TaskDescription("FDE::TITLE::"+ title , windowIcon, 0);
                    MainActivity.this.setTaskDescription(description);

                }
            } else if(CONFIGURE_ACTIVITY_FROM_X.equals(intent.getAction())) {
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                FLog.a("event", getWindowId(), "onReceive: "  +
                        "CONFIGURE_ACTIVITY_FROM_X"  + " attr:" + attr);
                if (mAttribute != null && attr != null && mAttribute.getXID() == attr.getXID() && !isFullscreen)
                {
                    mConfigureRect = attr.getRect();
//                    if(!mInputHandler.isTouching()){
                    configureFromX();
//                    }
                } else if(isFullscreen && mAttribute != null && attr != null && mAttribute.getXID() == attr.getXID()
                        && mXserviceWrapper != null){
                    mXserviceWrapper.configureWindow(mAttribute.getWindowPtr(), mAttribute.getXID(),
                            (int) mAttribute.getOffsetX(), (int) mAttribute.getOffsetY(),
                            mWindowRect.right - mWindowRect.left, mWindowRect.bottom - mWindowRect.top);
                }
            }  else if(CONFIGURE_WIDGET_FROM_X.equals(intent.getAction())) {
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                FLog.a("event", getWindowId(), "onReceive: "  +
                        "CONFIGURE_WIDGET_FROM_X"  + " attr:" + attr);
                if(attr == null || !mFloatViews.containsKey(attr.getXID())){
                    return;
                }
                View view = mFloatViews.get(attr.getXID());
                if(view == null){
                    return;
                }
                LorieView floatView = view.findViewById(R.id.widget_view);
                WindowAttribute attribute = floatView.getAttribute();
                if(attribute == null || !attr.isSameCoordinate(attribute)){
                    updateFloatView(attr, view);
                }
            }  else if(START_VIEW_FROM_X.equals(intent.getAction())){
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                Property prop = intent.getParcelableExtra(ACTION_X_WINDOW_PROPERTY);
                if(mAttribute == null || attr == null || prop == null){
                    return;
                }
                long transientfor = prop.getTransientfor();
                long taskTo = attr.getTaskTo();
                FLog.a("event", getWindowId(), "onReceive: "  +
                        "START_VIEW_FROM_X"  + " attr:" + attr + " prop:" + prop);
                // WM_TRANSIENT_FOR 指向的是客户端的顶层窗口（如 ToDesk 的 0x800003），
                // 而我们托管的是 WM 给的 frame（0x200004），所以两边都要比。
                if(transientfor == mAttribute.getXID()
                        || transientfor == mAttribute.getWindow()
                        || taskTo == mAttribute.getXID()
                        || taskTo == mAttribute.getWindow()){
                    addFloatView(attr);
                }
            } else if(STOP_VIEW_FROM_X.equals(intent.getAction())){
                WindowAttribute attr = intent.getParcelableExtra(ACTION_X_WINDOW_ATTRIBUTE);
                Property prop = intent.getParcelableExtra(ACTION_X_WINDOW_PROPERTY);
                FLog.a("event", getWindowId(), "onReceive: "  +
                        "STOP_VIEW_FROM_X"  + " attr:" + attr + " prop:" + prop);
                stopFloatView(attr);
            } else if(WINDOW_ACTION_MAXIMIZED_ACTION.equals(intent.getAction())
                    || WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION.equals(intent.getAction())){
                long windowID = intent.getLongExtra(WINDOW_ACTION_KEY_WINDOWID, -1);
                FLog.a("event", getWindowId(), "onReceive: "  +
                        "WINDOW_ACTION_MAXIMIZED change"  + " windowID:" + windowID +
                        " action:" + intent.getAction() );
                if(mAttribute != null && windowID == mAttribute.getXID()){
                    FLog.d(TAG, "fullscreen_debug MAXIMIZED action:" + intent.getAction() + " match, updateWmStateInner");
                    updateWmStateInner(intent.getAction());
                } else {
                    FLog.d(TAG, "fullscreen_debug MAXIMIZED action:" + intent.getAction() + " ignored, windowID:" + Long.toHexString(windowID));
                }
            } else if(WINDOW_ACTION_MINIMIZE_ACTION.equals(intent.getAction())){
                long windowID = intent.getLongExtra(WINDOW_ACTION_KEY_WINDOWID, -1);
                FLog.a("event", getWindowId(), "onReceive: "  +
                        "WINDOW_ACTION_MINIMIZE_ACTION"  + " windowID:" + windowID );
                if(mAttribute != null && windowID == mAttribute.getXID()){
                    moveTaskToBack(true);
//                    ((ActivityManager)getSystemService(Context.ACTIVITY_SERVICE)).moveTaskToBack(true, mTaskID);
                }
            } else if(WINDOW_ACTION_FULLSCREEN_ACTION.equals(intent.getAction())){
                long windowID = intent.getLongExtra(WINDOW_ACTION_KEY_WINDOWID, -1);
                FLog.a("event", getWindowId(), "onReceive: "  +
                        "WINDOW_ACTION_FULLSCREEN change"  + " windowID:" + windowID +
                        " action:" + intent.getAction() );
                if(mAttribute != null && windowID == mAttribute.getXID()){
                    FLog.d(TAG, "fullscreen_debug FULLSCREEN match mXID:" + Long.toHexString(mAttribute.getXID()) + ", updateWmStateInner");
                    updateWmStateInner(intent.getAction());
//                    handler.postDelayed(() -> {
//                        if(mFrameworkOperations != null) {
//                            FLog.a("event", getWindowId(), "exitFullScreenWindow");
//                            mFrameworkOperations.exitFullScreenWindow(MainActivity.this);
//                        }
//                    }, 1000);
                } else {
                    FLog.d(TAG, "fullscreen_debug FULLSCREEN ignored windowID:" + Long.toHexString(windowID)
                            + " mXID:" + (mAttribute != null ? Long.toHexString(mAttribute.getXID()) : "null"));
                }
            }
        }
    }

    private void updateWmStateInner(String action) {
        FLog.d(TAG, "fullscreen_debug updateWmStateInner action:" + action
                + " mTaskState:" + mTaskState + " mWmStateAction:" + mWmStateAction);
        // op=4 是"切换"语义：方向完全取决于此刻 task 是不是最大化。
        // 用缓存的 mTaskState 判定会被中间态骗到（现场：还原动作刚落地、缓存还是 1，
        // 于是 toggle 把窗口又最大化，表现为"一直跳回最大化"）。这里先取一次即时状态。
        if (WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION.equals(action)
                || WINDOW_ACTION_MAXIMIZED_ACTION.equals(action)) {
            if (mFrameworkOperations != null) {
                int freshState = mFrameworkOperations.getTaskState();
                FLog.d(TAG, "fullscreen_debug updateWmStateInner fresh taskState:" + freshState
                        + " (cached:" + mTaskState + ")");
                mTaskState = freshState;
            }
        }
        if(WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION.equals(action) && mTaskState == 0){
            FLog.d(TAG, "fullscreen_debug updateWmStateInner skip (maximize_remove && mTaskState==0)");
            return;
        }

        if (WINDOW_ACTION_MAXIMIZED_ACTION.equals(action) && mTaskState == 1) {
            FLog.d(TAG, "fullscreen_debug updateWmStateInner skip (maximize && mTaskState==1)");
            return;
        }

        if(mFrameworkOperations != null){
            if(WINDOW_ACTION_FULLSCREEN_ACTION.equals(action)){
                // 只有真正的全屏状态变化（如 WPS PPT 放映）才走 Android 全屏切换（op=2）
                FLog.d(TAG, "fullscreen_debug updateWmStateInner FULLSCREEN call exitFullScreenWindow taskId:" + getTaskId());
                mFrameworkOperations.exitFullScreenWindow(this);
            } else {
                // 最大化/还原走 Android 最大化切换（op=4），不能触发全屏
                FLog.d(TAG, "fullscreen_debug updateWmStateInner MAXIMIZED call exitMaxmizeWindow action:" + action + " taskId:" + getTaskId());
                mFrameworkOperations.exitMaxmizeWindow(this);
            }
        } else {
            FLog.d(TAG, "fullscreen_debug updateWmStateInner mFrameworkOperations is null");
        }

//        if(mFrameworkOperations != null && WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION.equals(action)) {
//            if(!mSystemBarVisible){
//                mFrameworkOperations.exitFullScreenWindow(this);
//                mWmStateAction = WINDOW_ACTION_MAXIMIZED_ACTION;
//            } else {
//                mFrameworkOperations.exitMaxmizeWindow(this);
//                mWmStateAction = WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION;
//            }
//        }
//
//        if(mFrameworkOperations != null && WINDOW_ACTION_MAXIMIZED_ACTION.equals(action)) {
//            mFrameworkOperations.startFullScreenWindow(this);
//        }
//
//        if(mFrameworkOperations != null && WINDOW_ACTION_FULLSCREEN_ACTION.equals(action)) {
//            if(!TextUtils.equals(mWmStateAction, WINDOW_ACTION_FULLSCREEN_ACTION)){
//                mFrameworkOperations.exitFullScreenWindow(this);
//                mWmStateAction = WINDOW_ACTION_FULLSCREEN_ACTION;
//            }
//        }
    }

    public class Connection implements ServiceConnection {

        @Override
        public void onServiceConnected(ComponentName name, IBinder service) {
            FLog.k(TAG, getWindowId(), "onServiceConnected");
            if(!killSelf){
                ICmdEntryInterface s = ICmdEntryInterface.Stub.asInterface(service);
                mXserviceWrapper.enableService(s);
                tryConnect();
                try {
                    IBinder binder = Objects.requireNonNull(mXserviceWrapper.service).asBinder();
                    binder.linkToDeath(new ConnectionDeathRecipient(), 0);
                } catch (RemoteException e) {
                    FLog.e("connection", e.getMessage());
                }
                if(mAttribute != null){
                    mXserviceWrapper.registerActivityCallback(mAttribute.getXID(), iActivityCallback);
                }
                // onCreate 里 initView() 先于 bindService() 完成，LorieView 的首个
                // surfaceChanged 可能早于服务连接；wrapper 此时会把 windowChanged
                // 静默丢掉，冷启动窗口若不再发生尺寸变化就永远没有子层（白屏）。
                // 连上后按当前 surface/几何补绑一次，已被服务收到的窗口重复绑也无害。
                if (!isWarmPlaceholder()) {
                    rebindSurfaceAndGeometry();
                }
            }
        }

        @Override
        public void onServiceDisconnected(ComponentName name) {
            FLog.a("event", getWindowId(), "onServiceDisconnected");
//            showXserverCloseOnDisconnect(MainActivity.this);
            finish();
        }
    }

    public class ConnectionDeathRecipient implements IBinder.DeathRecipient {

        @Override
        public void binderDied() {
            mXserviceWrapper.disableService();
        }
    }

    private void onStatusChanged(int windowingMode, boolean isSystemBarVisible) {
        this.mWindowingMode = windowingMode;
        this.mSystemBarVisible = isSystemBarVisible;
//        this.isFullscreen = !isSystemBarVisible;
        FLog.d(TAG, "onStatusChanged() called with: windowingMode = " +
                "[" + windowingMode + "], isSystemBarVisible = [" + isSystemBarVisible + "]");
        if(TextUtils.equals(mWmStateAction, WINDOW_ACTION_MAXIMIZED_ACTION)){
            if(mWindowingMode == 1 && mSystemBarVisible){
                mWmStateAction = "";
            }
        } else if(TextUtils.equals(mWmStateAction, WINDOW_ACTION_MAXIMIZED_REMOVE_ACTION)){
            if(mWindowingMode == 5 && mSystemBarVisible){
                mWmStateAction = "";
            }
        } else if(TextUtils.equals(mWmStateAction, WINDOW_ACTION_FULLSCREEN_ACTION)){
            if(mWindowingMode == 1 && !mSystemBarVisible){
                mWmStateAction = "";
            }
        }
    }

    /**
     *============================================ other activity  ==================================================
     */
    protected boolean hideDecorCaptionView() {
        this.captionShowing = true;
        return false;
    }



    public static class MainActivity1 extends MainActivity {
    }

    public static class MainActivity11 extends MainActivity {

        protected int getLayoutID() {
            return R.layout.main_activity;
        }

        protected boolean hideDecorCaptionView() {
            if(FLog.SHOW_DEBUG_TITLE){
                return false;
            }
            captionShowing = false;
            FLog.a("TAG", "hideDecorCaptionView mFrameworkOperations:"  + mFrameworkOperations);
            return true;
        }
    }

    public static void toggleKeyboardVisibility(Context context) {
        InputMethodManager inputMethodManager = (InputMethodManager) context.getSystemService(Context.INPUT_METHOD_SERVICE);
//        Log.v(TAG, "Toggling keyboard visibility");
        if(inputMethodManager != null)
            inputMethodManager.toggleSoftInput(InputMethodManager.SHOW_FORCED, 0);
    }

    @SuppressWarnings("SameParameterValue")
    void clientConnectedStateChanged(boolean connected) {
        runOnUiThread(()-> {
            SharedPreferences p = PreferenceManager.getDefaultSharedPreferences(this);
            mClientConnected = connected;
            toggleExtraKeys(connected && p.getBoolean("additionalKbdVisible", true), true);
            findViewById(R.id.mouse_buttons).setVisibility(p.getBoolean("showMouseHelper", false) && "1".equals(p.getString("touchMode", "1")) && mClientConnected ? View.VISIBLE : View.GONE);
            findViewById(R.id.stub).setVisibility(connected?View.INVISIBLE:View.VISIBLE);
            getLorieView().setVisibility(connected?View.VISIBLE:View.INVISIBLE);
            getLorieView().regenerate();

            // We should recover connection in the case if file descriptor for some reason was broken...
            if (!connected)
                tryConnect();
        });
    }
}
