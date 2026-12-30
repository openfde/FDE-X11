package com.fde.x11.utils;

import android.os.Build;
import android.util.Log;

import com.fde.x11.BuildConfig;

public class FLog {

    public static final int VERBOSE = 2;

    /**
     * Priority constant for the println method; use Log.d.
     */
    public static final int DEBUG = 3;

    /**
     * Priority constant for the println method; use Log.i.
     */
    public static final int INFO = 4;

    /**
     * Priority constant for the println method; use Log.w.
     */
    public static final int WARN = 5;

    /**
     * Priority constant for the println method; use Log.e.
     */
    public static final int ERROR = 6;

    /**
     * Priority constant for the println method.
     */
    public static final int ASSERT = 7;

    private static final boolean LogEnable = BuildConfig.DEBUG;
    /** 关键流程诊断日志：release 默认关闭，可用 persist.sys.fde.verbose=1 临时打开。 */
    private static boolean readVerboseProp() {
        try {
            Class<?> sp = Class.forName("android.os.SystemProperties");
            Object v = sp.getMethod("getBoolean", String.class, boolean.class)
                    .invoke(null, "persist.sys.fde.verbose", false);
            return v instanceof Boolean && (Boolean) v;
        } catch (Throwable t) {
            return false;
        }
    }
    private static final boolean LogKeyEnable = LogEnable || readVerboseProp();
    private static final boolean LogAppListEnable = LogEnable && false;
    private static final boolean LogEventEnable = LogEnable && false;
    private static final boolean LogMainEnable = LogEnable && true;
    private static final boolean LogServerEnable = LogEnable && true;
    private static final boolean LogFileEnable = LogEnable && false;

    public static final boolean LogXserverNativeEnable = LogEnable && true;

    public static final boolean SHOW_DEBUG_TITLE = false ;//BuildConfig.DEBUG;

    //for activity
    public static void a(String tagsuffix, long window, String content, int level){
        if(!LogMainEnable){
            return;
        }
        String hexString = Long.toHexString(window);
        String TAG = "activity" + "_" + tagsuffix + "_"+ hexString;
        normal(TAG, content, level);
    }

    public static void a(String tagsuffix, long window, String content){
        if(!LogMainEnable){
            return;
        }
        String hexString = Long.toHexString(window);
        String TAG = "activity" + "_" + tagsuffix + "_"+ hexString;
        normal(TAG, content, DEBUG);
    }

    //for xserver java
    public static void s(String tag, long window, String content , int level){
        if(!LogServerEnable){
            return;
        }
        String hexString = Long.toHexString(window);
        String TAG = tag + "_" + hexString;
        normal(TAG, content, level);
    }

    public static void s(String tag, String content , int level){
        if(!LogServerEnable){
            return;
        }
        normal(tag, content, level);
    }

    public static void s(String tag, String content){
        if(!LogServerEnable){
            return;
        }
        normal(tag, content, DEBUG);
    }

    public static void s(String tag, long window, String content){
        if(!LogServerEnable){
            return;
        }
        String hexString = Long.toHexString(window);
        String TAG = tag + "_" + hexString;
        normal(TAG, content, DEBUG);
    }

    //for app list
    public static void l(String tag, String content){
        if(LogAppListEnable){
            normal(tag, content, DEBUG);
        }
    }

    public static void normal(String tag, String content, int level){
        if(!LogEnable && level < ERROR){
            return;
        }
        switch (level){
            case DEBUG:
                Log.d(tag, content);
                break;
            case WARN:
                Log.w(tag, content);
                break;
            case ERROR:
                Log.e(tag, content);
                break;
            default:
                break;
        }
    }


    public static void f(String tag, String content) {
        if(LogFileEnable){
            normal(tag, content, DEBUG);
        }
    }

    public static void a(String tag, String string) {
        normal(tag, string, DEBUG);
    }

    public static void e(String tag, String string) {
        normal(tag, string, ERROR);
    }

    /** release 默认静默的调试日志（等价于 Log.d 但受 LogEnable 控制）。 */
    public static void d(String tag, String content) {
        normal(tag, content, DEBUG);
    }

    public static void event(String tag, String s) {
        if(!LogEventEnable){
            return;
        }
        normal("==event==", tag+ ":" + s, DEBUG);
    }

    //for key node tracking with elapsed time
    public static void k(String tag, long id, String method, String content) {
        if (!LogKeyEnable) {
            return;
        }
        String hexString = Long.toHexString(id);
        String TAG = tag + "_" + hexString;
        normal(TAG, "key_process method:" + method + " content:" + content, ERROR);
    }

    public static void k(String tag, long id, String s) {
        if (!LogKeyEnable) {
            return;
        }
        String hexString = Long.toHexString(id);
        String TAG = tag + "_" + hexString;
        normal(TAG, "key_process " + s , ERROR);
    }

    public static void k(String tag, String s) {
        if (!LogKeyEnable) {
            return;
        }
        normal(tag, "key_process " + s , ERROR);
    }



}
