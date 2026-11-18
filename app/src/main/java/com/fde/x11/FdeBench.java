package com.fde.x11;

import android.util.Log;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * 窗口启动耗时打点（预热 vs 冷启动对比）。
 *
 * <p>用同一个 XID 串起"请求启动 → Activity 就绪 → surface 绑定完成（可渲染）"三个点，
 * 每条日志统一带 {@code BENCH} 前缀，方便过滤统计：
 *
 * <pre>
 *   adb logcat -c; adb logcat -v time | grep BENCH
 * </pre>
 *
 * <p>开关：{@code persist.fde.warm.enable}（1=用预热；0=冷启动）。改完立即生效，
 * 不需要重编，两个模式各开若干个窗口即可对比 {@code total=...ms}。
 */
public final class FdeBench {

    /** Intent extra：启动时刻（ms，跨进程传递，静态 Map 不跨进程）。 */
    public static final String EXTRA_START_MS = "fde.bench_start_ms";
    /** Intent extra：启动路径（warm/cold）。 */
    public static final String EXTRA_PATH = "fde.bench_path";

    /** 应用列表里点击图标的时刻（全局一个值，一次测量用完即清零）。 */
    private static volatile long CLICK_MS;

    /** AppListActivity 点击图标时调用：标记本次测量的起点。 */
    public static void markClick() {
        CLICK_MS = System.currentTimeMillis();
        Log.d(TAG, "click");
    }

    /** 取出并清零点击时刻；未标记时返回 0。 */
    public static long consumeClick() {
        long t = CLICK_MS;
        CLICK_MS = 0;
        return t;
    }

    private static final String TAG = "FdeBench";
    private static final Map<Long, Long> START_MS = new ConcurrentHashMap<>();
    private static final Map<Long, String> PATH = new ConcurrentHashMap<>();

    private FdeBench() {
    }

    /** 收到"新窗口启动"请求（XWindowService.startActLikeWindow* 入口）。 */
    public static void start(long xid, String path) {
        START_MS.put(xid, System.currentTimeMillis());
        PATH.put(xid, path);
        Log.d(TAG, "start xid=" + Long.toHexString(xid) + " path=" + path);
    }

    /** Activity 侧就绪（冷启动 onCreate / 预热认领 onNewIntent）。 */
    public static void activityReady(long xid, String path) {
        Long t0 = START_MS.get(xid);
        if (t0 == null) {
            Log.d(TAG, "activity xid=" + Long.toHexString(xid) + " path=" + path + " (no start)");
            return;
        }
        Log.d(TAG, "activity xid=" + Long.toHexString(xid) + " path=" + path
                + " dt=" + (System.currentTimeMillis() - t0) + "ms");
    }

    /** surface 绑定完成，从这一刻起窗口可以真正渲染。 */
    public static void surfaceBound(long xid) {
        Long t0 = START_MS.remove(xid);
        String path = PATH.remove(xid);
        if (t0 == null) {
            Log.d(TAG, "bound xid=" + Long.toHexString(xid) + " (no start)");
            return;
        }
        Log.d(TAG, "bound xid=" + Long.toHexString(xid) + " path=" + path
                + " total=" + (System.currentTimeMillis() - t0) + "ms");
    }
}
