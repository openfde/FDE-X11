package com.fde.x11;

import android.os.IBinder;
import android.os.Parcel;
import android.os.ServiceManager;
import android.util.Log;

/**
 * 通过 binder 直接调用宿主机的 Linux 程序启动服务，替代 HTTP -> fde_ctrl 路径。
 *
 * <p>服务端：hardware_openfde/interfaces/launcher（AIDL vendor.openfde.launcher，
 * vendor.openfde.launcher-service）。
 *
 * <p>这里用原始 Parcel 事务而不是生成的 Stub 类，避免 FDE-X11 的构建脚本依赖
 * vendor AIDL 的 java 后端；接口只有 1 个方法（transaction code = 1）。
 */
public final class BinderLauncher {

    private static final String TAG = "BinderLauncher";
    private static final String SERVICE =
            "vendor.openfde.launcher.IOpenfdeLauncher/default";
    private static final String DESCRIPTOR = "vendor.openfde.launcher.IOpenfdeLauncher";
    private static final int TRANSACTION_LAUNCH_LINUX_APP = 1;

    private BinderLauncher() {
    }

    private static String safeDescriptor(IBinder binder) {
        try {
            return binder.getInterfaceDescriptor();
        } catch (Throwable t) {
            return "<" + t + ">";
        }
    }

    /**
     * @return 启动的 pid（>0 成功），-1 表示服务不可用或调用失败
     */
    public static int launch(String app, String path, String display,
                             String workingPath, boolean withOutTheme) {
        IBinder binder = ServiceManager.getService(SERVICE);
        if (binder == null) {
            Log.e(TAG, "launcher service not found: " + SERVICE);
            return -1;
        }
        Log.d(TAG, "service=" + SERVICE + " binder=" + binder + " descriptor="
                + safeDescriptor(binder));
        Parcel data = Parcel.obtain();
        Parcel reply = Parcel.obtain();
        try {
            data.writeInterfaceToken(DESCRIPTOR);
            data.writeString(app);
            data.writeString(path);
            data.writeString(display != null ? display : "");
            data.writeString(workingPath != null ? workingPath : "");
            data.writeBoolean(withOutTheme);
            if (!binder.transact(TRANSACTION_LAUNCH_LINUX_APP, data, reply, 0)) {
                Log.e(TAG, "transact returned false");
                return -1;
            }
            reply.readException();
            int pid = reply.readInt();
            Log.d(TAG, "launch app=" + app + " pid=" + pid);
            return pid;
        } catch (Throwable t) {
            Log.e(TAG, "launch failed: " + t, t);
            return -1;
        } finally {
            data.recycle();
            reply.recycle();
        }
    }
}
