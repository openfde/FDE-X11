package com.fde.x11;

import android.os.SystemClock;

import java.util.ArrayDeque;
import java.util.Deque;
import java.util.Iterator;

/**
 * 预热宿主池：记录"已经创建好、正等着被分配给 X 窗口"的 MainActivity 所在任务。
 *
 * <p>背景：每来一个 X 窗口就 {@code startActivity} 一次，AMS 要建 Task、建
 * ActivityRecord、跑 onCreate/measure/layout，再等 SurfaceView 的 surface 起来，
 * 前后 100~300ms。预热宿主是反过来做：空闲时就先把宿主 Activity 建好（1x1、透明、
 * 不可聚焦、不进任务栏），连 surface 一起准备好；X 窗口出现时只需要把它认领掉，
 * 省掉冷启动那一段。
 *
 * <p>这里只存 taskId，不存 Activity 对象：宿主跑在 app 进程，本类属于 xserver 进程
 * （XWindowService），拿不到对方的对象引用。
 *
 * <p><b>为什么要有 TTL + 心跳</b>：宿主 Activity 可能在池子不知情的情况下消失
 * （app 进程被杀、任务被系统回收、finish 没来得及发广播）。拿着这种死 taskId 去
 * {@code setLaunchTaskId()} 会让 launch 静默失败——表现就是"新开窗口不显示"。
 * 所以每个宿主每 3 秒发一次心跳续期，超过 {@link #HOST_TTL_MS} 没心跳的记录在
 * 领取时直接丢弃。
 */
public class WarmHostPool {

    /** 带标题栏的宿主（对应 {@link MainActivity.MainActivity1}）。 */
    public static final int KIND_DECOR = 0;
    /** 无装饰宿主（对应 {@link MainActivity.MainActivity11}）。 */
    public static final int KIND_NO_DECOR = 1;

    /** 每种类型各预热几个。1 个够用：X 窗口是串行创建的，多留会白白占内存。 */
    private static final int DEFAULT_CAPACITY_PER_KIND = 1;

    /** 超过这个时间没收到心跳就认为宿主已经死了。心跳间隔 3s，留 3 倍余量。 */
    private static final long HOST_TTL_MS = 10_000;

    private static final class Entry {
        final int taskId;
        long lastSeenMs;

        Entry(int taskId, long lastSeenMs) {
            this.taskId = taskId;
            this.lastSeenMs = lastSeenMs;
        }
    }

    private final int capacityPerKind;
    private final Deque<Entry>[] ready = newArrayOfDeques();
    /** 已经发起预热、还没收到"我就绪了"广播的数量，避免重复发起。 */
    private final int[] inFlight = new int[2];

    public WarmHostPool() {
        this(DEFAULT_CAPACITY_PER_KIND);
    }

    public WarmHostPool(int capacityPerKind) {
        this.capacityPerKind = Math.max(1, capacityPerKind);
    }

    @SuppressWarnings("unchecked")
    private static Deque<Entry>[] newArrayOfDeques() {
        Deque<Entry>[] deques = new Deque[2];
        deques[KIND_DECOR] = new ArrayDeque<>();
        deques[KIND_NO_DECOR] = new ArrayDeque<>();
        return deques;
    }

    /** 这一类宿主还差几个。 */
    public synchronized boolean needsMore(int kind) {
        return ready[kind].size() + inFlight[kind] < capacityPerKind;
    }

    /** 发起预热前先登记，防止同一个类型并发起两个。 */
    public synchronized void markInFlight(int kind) {
        inFlight[kind]++;
    }

    /** 宿主 Activity 报告"我准备好了"，带上它所在的任务 id。 */
    public synchronized void onHostReady(int kind, int taskId) {
        if (inFlight[kind] > 0) {
            inFlight[kind]--;
        }
        if (taskId <= 0) {
            return;
        }
        for (Entry entry : ready[kind]) {
            if (entry.taskId == taskId) {
                entry.lastSeenMs = SystemClock.uptimeMillis();
                return;
            }
        }
        ready[kind].addLast(new Entry(taskId, SystemClock.uptimeMillis()));
    }

    /** 宿主心跳：续期，避免被 TTL 丢掉。 */
    public synchronized void onHostPing(int taskId) {
        if (taskId <= 0) {
            return;
        }
        final long now = SystemClock.uptimeMillis();
        for (Deque<Entry> deque : ready) {
            for (Entry entry : deque) {
                if (entry.taskId == taskId) {
                    entry.lastSeenMs = now;
                    return;
                }
            }
        }
    }

    /** 取一个可用的宿主任务；没有（或都过期了）返回 -1。取走即视为已消耗。 */
    public synchronized int take(int kind) {
        final long now = SystemClock.uptimeMillis();
        final Iterator<Entry> it = ready[kind].iterator();
        while (it.hasNext()) {
            final Entry entry = it.next();
            it.remove();
            if (now - entry.lastSeenMs <= HOST_TTL_MS) {
                return entry.taskId;
            }
        }
        return -1;
    }

    /** 宿主被系统回收 / 任务消失时调用，避免以后再领到一个死任务。 */
    public synchronized void onHostLost(int taskId) {
        removeFromAll(taskId);
    }

    /** 某个任务已经被领取使用（例如作为普通窗口启动后），从池里剔除。 */
    public synchronized void forget(int taskId) {
        removeFromAll(taskId);
    }

    public synchronized int readyCount(int kind) {
        return ready[kind].size();
    }

    private void removeFromAll(int taskId) {
        for (Deque<Entry> deque : ready) {
            deque.removeIf(entry -> entry.taskId == taskId);
        }
    }
}
