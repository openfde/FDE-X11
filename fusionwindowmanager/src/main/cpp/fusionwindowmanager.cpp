#include <jni.h>
#include <string>
#include "include/xcb/xcb.h"
#include "include/X11/Xlib.h"
#include "include/window_manager.h"
WindowManager *window_manager;
extern JavaVM *jniVM;
extern JNIEnv *GlobalEnv;
extern jobject bitmap;
extern jclass staticClass;


JNIEXPORT void JNICALL createXWindow(JNIEnv * env, jobject obj)
{
    setenv("DISPLAY", ":0", 1);
    Display *display;
    Window root, window;
    XEvent event;
    int screen;

    // 连接到 X 服务器
    display = XOpenDisplay(NULL);
    if (display == NULL) {
        logd("Cannot open display\n");
        exit(1);
    }

    // 获取默认屏幕和根窗口
    screen = DefaultScreen(display);
    root = RootWindow(display, screen);

    // 创建窗口
    window = XCreateSimpleWindow(display, root, 200, 200, 640, 480, 1,
                                 BlackPixel(display, screen),
                                 WhitePixel(display, screen));
    // 设置窗口标题
    XStoreName(display, window, "Simple Window Manager");
    // 显示窗口
    XMapWindow(display, window);

    // 处理窗口事件
    while (1) {
        XNextEvent(display, &event);
        switch (event.type) {
            case ClientMessage:
                // 窗口关闭事件，退出程序
                // if (event.xclient.data.l[0] == WM_DELETE_WINDOW) {
                //     XCloseDisplay(display);
                //     return 0;
                // }
                break;
            default:
                break;
        }
    }
}

JNIEXPORT jint JNICALL connect2Server(JNIEnv * env, jobject obj, jstring display, jstring cliptext,
    jstring filepath, jint width, jint height, jint dpi){
    jboolean isCopy = false;
    char* export_display = const_cast<char *>(env->GetStringUTFChars(display, &isCopy));
    jclass js  = static_cast<jclass>(env->NewGlobalRef(obj));
    setenv("DISPLAY", export_display, 1);
    window_manager = WindowManager::create(export_display, env, js, width, height, dpi);
    jsize length = 0;
    if(cliptext != NULL){
        length = env->GetStringLength(cliptext);
    }
    if (length != 0) {
        char* text = const_cast<char *>(env->GetStringUTFChars(cliptext, &isCopy));
        window_manager->sendClipText(text);
    }
    length = 0;
    if(filepath != NULL){
        length = env->GetStringLength(filepath);
    }
    if (length != 0) {
        char* file = const_cast<char *>(env->GetStringUTFChars(filepath, &isCopy));
        window_manager->sendClipFile(file);
    }
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    window_manager->Run();
    return True;
}

JNIEXPORT jint JNICALL moveWindow(JNIEnv * env, jobject obj, jlong ptr, jint x, jint y){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->moveWindow(ptr, x, y);
}

JNIEXPORT jint JNICALL configureWindow(JNIEnv * env, jobject obj, jlong wid, jint x, jint y, jint w, jint h){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->configureWindow(wid, x, y, w, h);
}

JNIEXPORT jint JNICALL setWindowingMode(JNIEnv * env, jobject obj, jlong frame, jlong window, int mode){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->setWindowingMode(frame, window, mode);
}

JNIEXPORT jint JNICALL resizeWindow(JNIEnv * env, jobject obj, jlong ptr, jint x, jint y){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->resizeWindow(ptr, x, y);
}

JNIEXPORT jint JNICALL closeWindow(JNIEnv * env, jobject obj, jlong xid){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->closeWindow(xid);
}

JNIEXPORT jint JNICALL unmapWindow(JNIEnv * env, jobject obj, jlong xid){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->unmapWindow(xid);
}

JNIEXPORT jint JNICALL mapWindow(JNIEnv * env, jobject obj, jlong xid){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->mapWindow(xid);
}

JNIEXPORT jint JNICALL raiseWindow(JNIEnv * env, jobject obj, jlong ptr){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->raiseWindow(ptr);
}


JNIEXPORT jint JNICALL circulaSubWindows(JNIEnv * env, jobject obj, jlong window, jboolean lowest){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    return window_manager->circulaSubWindows(window, lowest);
}

JNIEXPORT jint JNICALL sendClipText(JNIEnv * env, jobject obj, jstring string){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    jboolean isCopy = false;
    const char* cliptext = env->GetStringUTFChars(string, &isCopy);
    return window_manager->sendClipText(cliptext);
}

JNIEXPORT jint JNICALL sendClipFile(JNIEnv * env, jobject obj, jstring string){
    if(!window_manager){
        logd("Failed to initialize window manager.");
        return False;
    }
    jboolean isCopy = false;
    const char* clipfile = env->GetStringUTFChars(string, &isCopy);
    return window_manager->sendClipFile(clipfile);
}

JNIEXPORT jint JNICALL disconnect2Server(JNIEnv * env, jobject obj){
    if(window_manager){
        logd("disconnect2Server");
        bool run_finished = window_manager->RequestStop();
        if (run_finished) {
            delete window_manager;
        } else {
            // Run() 线程尚未退出，此时 delete/XCloseDisplay 会与其并发访问同一 Display，
            // 宁可泄漏也不造成 use-after-free（进程随后通常会被销毁）
            loge("disconnect2Server: WM event loop did not exit in time, leaking WindowManager instance");
        }
        window_manager = NULL;
    }
    return True;
}

static JNINativeMethod method_table[] = {
        {"createXWindow","()V", (void *) createXWindow},
        {"connect2Server", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;III)I", (void *) connect2Server},
        {"moveWindow","(JII)I", (void *) moveWindow},
        {"configureWindow","(JIIII)I", (void *) configureWindow},
        {"setWindowingMode","(JJI)I", (void *) setWindowingMode},
        {"resizeWindow","(JII)I", (void *) resizeWindow},
        {"closeWindow","(J)I", (void *) closeWindow},
        {"unmapWindow","(J)I", (void *) unmapWindow},
        {"mapWindow","(J)I", (void *) mapWindow},
        {"raiseWindow","(J)I", (void *) raiseWindow},
        {"circulaSubWindows","(JZ)I", (void *) circulaSubWindows},
        {"sendClipText","(Ljava/lang/String;)I", (void *) sendClipText},
        {"sendClipFile","(Ljava/lang/String;)I", (void *) sendClipFile},
        {"disconnect2Server","()I", (void *) disconnect2Server},
};


JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void *reserved){
    /* Binder threads (XWindowService stubs -> moveWindow/closeWindow/...) issue
     * Xlib requests on the same Display* that the WM event loop blocks in
     * inside XNextEvent(). Without XInitThreads() Xlib's internal locks are
     * no-ops, and under rapid window create/destroy (e.g. APK install) the
     * event-queue state goes inconsistent until xcb_io.c poll_for_event()
     * aborts the process. Must run before any other Xlib call in this process. */
    if (XInitThreads() == 0)
        loge("JNI_OnLoad: XInitThreads failed, Xlib stays unlocked");
    JNIEnv *env = NULL;
    if (vm->AttachCurrentThread(&env,NULL) == JNI_OK){
        jclass clazz = env->FindClass("com/fde/fusionwindowmanager/WindowManager");
        if (clazz == NULL){
            return JNI_ERR;
        }
        if (env->RegisterNatives(clazz, method_table, sizeof(method_table)/ sizeof(method_table[0]))==JNI_OK) {
            return JNI_VERSION_1_6;
        }
    }
    return JNI_ERR;
}
