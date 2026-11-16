package com.fde.x11;

import static com.fde.x11.utils.AppUtils.CONTENT_HEIGHT;
import static com.fde.x11.utils.AppUtils.GLOBAL_SCREEN_WIDTH;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.SharedPreferences;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.graphics.Point;
import android.graphics.Rect;
import android.graphics.drawable.ColorDrawable;
import android.opengl.GLES10;
import android.opengl.GLES20;
import android.opengl.GLES30;
import android.os.Build;
import android.preference.PreferenceManager;
import android.util.AttributeSet;
import android.util.Log;
import android.view.KeyEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

import androidx.annotation.NonNull;

import com.fde.fusionwindowmanager.WindowAttribute;
import com.fde.x11.input.InputStub;

import java.util.regex.PatternSyntaxException;

@SuppressLint("WrongConstant")
@SuppressWarnings("deprecation")
public class LorieView extends SurfaceView implements InputStub {

    private static final String TAG = "LorieView";

    public WindowAttribute getAttribute() {
        return mCoordinate;
    }

    private WindowAttribute mCoordinate;

    /**
     * 浮层（菜单、提示、工具条）模式。
     *
     * <p>浮层的大小必须严格等于它对应的 X 窗口大小：它没有"主显示区"的概念，
     * 也不能按全局分辨率做等比裁剪。否则 onMeasure 会把视图量成另一个尺寸
     * （439x305 的弹窗被量成 376x241），Surface 和窗口对不上，宿主边上就会
     * 露出没被覆盖的黑边。
     */
    private boolean mFloatingPopup;

    public void setFloatingPopup(boolean floatingPopup) {
        this.mFloatingPopup = floatingPopup;
    }

    public void updateCoordinate(WindowAttribute coordinate) {
        this.mCoordinate = coordinate;
    }

    interface Callback {
        void changed(Surface sfc, int surfaceWidth, int surfaceHeight, int screenWidth, int screenHeight);

        void realSizeChanged(Surface sfc, int width, int height);

        void onSurfaceDestroy(Surface sfc);

    }

//    interface PixelFormat {
//        int BGRA_8888 = 5; // Stands for HAL_PIXEL_FORMAT_BGRA_8888
//    }

    private Callback mCallback;
    private final Point p = new Point();
    private final SurfaceHolder.Callback mSurfaceCallback = new SurfaceHolder.Callback() {
        @Override public void surfaceCreated(@NonNull SurfaceHolder holder) {
            holder.setFormat(PixelFormat.TRANSLUCENT);
//            Log.d(TAG, "surfaceCreated: holder:" + holder + "" + this);
            String version = GLES10.glGetString(GLES10.GL_VERSION);
//            Log.d(TAG, "egl version: " + version);

        }

        @Override public void surfaceChanged(@NonNull SurfaceHolder holder, int f, int width, int height) {
            width = getMeasuredWidth();
            height = getMeasuredHeight();

//            Log.d(TAG, "surfaceChanged: holder:" +
//                    holder + ", f:" + f + ", width:" +
//                    width + ", height:" + height + "" + this);

            if (mCallback == null || width == 0 || height == 0)
                return;

            getDimensionsFromSettings();
            if(Build.VERSION.SDK_INT >= 34){
                mCallback.realSizeChanged(holder.getSurface(), width, height);
            } else {
                mCallback.changed(holder.getSurface(), GLOBAL_SCREEN_WIDTH,
                        CONTENT_HEIGHT, GLOBAL_SCREEN_WIDTH , CONTENT_HEIGHT);
            }
        }

        @Override public void surfaceDestroyed(@NonNull SurfaceHolder holder) {
//            Log.d(TAG, "surfaceDestroyed: holder:" + holder + "" + this);
            if (mCallback != null){
                // 必须通知 native 解绑，否则 native 会继续向已销毁的 Surface 渲染
                mCallback.onSurfaceDestroy(holder.getSurface());
            }
        }
    };

    public LorieView(Context context) { super(context); init(); }
    public LorieView(Context context, AttributeSet attrs) { super(context, attrs); init(); }
    public LorieView(Context context, AttributeSet attrs, int defStyleAttr) { super(context, attrs, defStyleAttr); init(); }
    @SuppressWarnings("unused")
    public LorieView(Context context, AttributeSet attrs, int defStyleAttr, int defStyleRes) { super(context, attrs, defStyleAttr, defStyleRes); init(); }

    private void init() {
        getHolder().addCallback(mSurfaceCallback);
    }

    public void setCallback(Callback callback) {
        mCallback = callback;
        triggerCallback();
    }

    public void regenerate() {
        Callback callback = mCallback;
        mCallback = null;
        getHolder().setFormat(android.graphics.PixelFormat.TRANSLUCENT);
        mCallback = callback;

        triggerCallback();
    }

    public void triggerCallback() {
//        setFocusable(true);
//        setFocusableInTouchMode(true);
//        requestFocus();

        setBackground(new ColorDrawable(Color.TRANSPARENT) {
            public boolean isStateful() {
                return true;
            }
            public boolean hasFocusStateSpecified() {
                return true;
            }
        });

        Rect r = getHolder().getSurfaceFrame();
        mSurfaceCallback.surfaceChanged(getHolder(), PixelFormat.TRANSLUCENT, r.width(), r.height());
    }

    private Activity getActivity() {
        Context context = getContext();
        while (context instanceof ContextWrapper) {
            if (context instanceof Activity) {
                return (Activity) context;
            }
            context = ((ContextWrapper) context).getBaseContext();
        }

        // service 进程的浮窗 LorieView 使用 Service context，这里返回 null 而不是抛异常
        return null;
    }

    void getDimensionsFromSettings() {
        SharedPreferences preferences = PreferenceManager.getDefaultSharedPreferences(getContext());
        int width = getMeasuredWidth();
        int height = getMeasuredHeight();
        int w = width;
        int h = height;
        switch(preferences.getString("displayResolutionMode", "native")) {
            case "scaled": {
                int scale = preferences.getInt("displayScale", 100);
                w = width * 100 / scale;
                h = height * 100 / scale;
                break;
            }
            case "exact": {
                String[] resolution = preferences.getString("displayResolutionExact", "1280x1024").split("x");
                w = Integer.parseInt(resolution[0]);
                h = Integer.parseInt(resolution[1]);
                break;
            }
            case "custom": {
                try {
                    String[] resolution = preferences.getString("displayResolutionCustom", "1280x1024").split("x");
                    w = Integer.parseInt(resolution[0]);
                    h = Integer.parseInt(resolution[1]);
                } catch (NumberFormatException | PatternSyntaxException ignored) {
                    w = 1280;
                    h = 1024;
                }
                break;
            }
        }

        if ((width < height && w > h) || (width > height && w < h))
            p.set(h, w);
        else
            p.set(w, h);
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        super.onMeasure(widthMeasureSpec, heightMeasureSpec);

        // 浮层：Surface 尺寸 = 布局尺寸 = X 窗口尺寸，不做任何等比裁剪
        if (mFloatingPopup) {
            getHolder().setSizeFromLayout();
            return;
        }

        SharedPreferences preferences = PreferenceManager.getDefaultSharedPreferences(getContext());
        if (preferences.getBoolean("displayStretch", false)
                || "native".equals(preferences.getString("displayResolutionMode", "native"))
                || "scaled".equals(preferences.getString("displayResolutionMode", "native"))) {
            getHolder().setSizeFromLayout();
            return;
        }

        getDimensionsFromSettings();

        if (p.x <= 0 || p.y <= 0)
            return;

        int width = getMeasuredWidth();
        int height = getMeasuredHeight();

        if ((width < height && p.x > p.y) || (width > height && p.x < p.y))
            //noinspection SuspiciousNameCombination
            p.set(p.y, p.x);

        if (width > height * p.x / p.y)
            width = height * p.x / p.y;
        else
            height = width * p.y / p.x;

        getHolder().setFixedSize(p.x, p.y);
        setMeasuredDimension(width, height);
    }

    @Override
    public void sendMouseWheelEvent(float deltaX, float deltaY) {
        sendMouseEvent(deltaX, deltaY, BUTTON_SCROLL, false, true, getAttribute() == null ? 0 : getAttribute().getIndex());
    }

    @Override
    public boolean dispatchKeyEventPreIme(KeyEvent event) {
//        Log.d(TAG, "dispatchKeyEventPreIme: event:" + event + "");
        Activity a = getActivity();
        return (a instanceof MainActivity) && ((MainActivity) a).handleKey(event);
    }

    // It is used in native code
    void setClipboardText(String text) {
        ClipboardManager clipboard = (ClipboardManager) getContext().getSystemService(Context.CLIPBOARD_SERVICE);
        clipboard.setPrimaryClip(ClipData.newPlainText("X11 clipboard", text));
    }

    static native void connect(int fd);
    static native void sendWindowChange(int width, int height, int framerate);
    public native void sendMouseEvent(float x, float y, int whichButton, boolean buttonDown, boolean relative, int index);
    public native void sendTouchEvent(int action, int id, int x, int y);
    public native boolean sendKeyEvent(int scanCode, int keyCode, boolean keyDown);
    public native void sendTextEvent(byte[] text);
    public native void sendUnicodeEvent(int code);

    /**
     * 指针离开宿主窗口（窗口边界 / 失焦 / 被别的 Android 窗口盖住）时调用，
     * 让 X 侧补一次真实的 leave。X 的指针是服务端状态，应用收不到窗口外的事件，
     * 不补的话 hover、tooltip、光标形状会停在离开前那一刻。
     */
    public native void notifyPointerLeave(long window);

    /** 宿主窗口失去焦点：让 X 侧把输入焦点放回 PointerRoot，客户端才会收到 FocusOut。 */
    public native void notifyFocusLost();

    static {
        System.loadLibrary("Xlorie");
    }
}
