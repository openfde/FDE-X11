#pragma clang diagnostic ignored "-Wunknown-pragmas"
#pragma clang diagnostic ignored "-Wmissing-prototypes"
#pragma ide diagnostic ignored "bugprone-reserved-identifier"
#pragma ide diagnostic ignored "OCUnusedMacroInspection"
#define __USE_GNU
#ifdef HAVE_DIX_CONFIG_H
#include <dix-config.h>
#endif

#include <jni.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/prctl.h>
#include <stdint.h>
#include <libgen.h>
#include <globals.h>
#include <mi.h>
#include <xkbsrv.h>
#include <errno.h>
#include <wchar.h>
#include <inpututils.h>
#include <randrstr.h>
#include "renderer.h"
#include "lorie.h"
#include "android.h"
#include "c_interface.h"
#include <propertyst.h>
#include <string.h>
#include <X11/Xatom.h>
#include <android/bitmap.h>
#include <signal.h>
#include <arpa/inet.h>
#include "native_log.h"
#include "damage.h"
#include "window_facts.h"

Bool LOG_ENABLE;
//Bool GL_CHECK_ERROR = FALSE;
//#define ANDROID_LOG_ENABLE 0
//#define PRINT_LOG (ANDROID_LOG_ENABLE)
//#define log(prio, ...) if(PRINT_LOG){__android_log_print(ANDROID_LOG_ ## prio, "native_android", __VA_ARGS__);}
const Atom _NET_WM_WINDOW_TYPE = 267;
const Atom _NET_WM_WINDOW_TYPE_COMBO = 268;
const Atom _NET_WM_WINDOW_TYPE_DIALOG = 269;
const Atom _NET_WM_WINDOW_TYPE_DND = 270;
const Atom _NET_WM_WINDOW_TYPE_DROPDOWN_MENU = 271;
const Atom _NET_WM_WINDOW_TYPE_MENU = 272;
const Atom _NET_WM_WINDOW_TYPE_NORMAL = 273;
const Atom _NET_WM_WINDOW_TYPE_POPUP_MENU = 274;
const Atom _NET_WM_WINDOW_TYPE_TOOLTIP = 275;
const Atom _NET_WM_WINDOW_TYPE_UTILITY = 276;
// FDE 内部补充的类型码：EWMH 里有、但老的映射表没接的
const Atom _NET_WM_WINDOW_TYPE_SPLASH = 277;

static int argc = 0;
static char **argv = NULL;
volatile int conn_fd = -1;
static pthread_mutex_t conn_fd_mutex = PTHREAD_MUTEX_INITIALIZER;
extern DeviceIntPtr lorieMouse, lorieMouseRelative, lorieTouch, lorieKeyboard;
extern ScreenPtr pScreenPtr;
char *xtrans_unix_path_x11 = NULL;
char *xtrans_unix_dir_x11 = NULL;
static jclass JavaCmdEntryPointClass;
static JavaVM *jniVM = NULL;
extern struct SurfaceManagerWrapper *sfWraper;
Window focusWindow = -1;
static int window_top_level = 0;
extern DevPrivateKeyRec FDETexturePrivateKey;
extern DevPrivateKeyRec FDEWindowTexturePrivateKey;

extern int ucs2keysym(long ucs);

extern int clientNum;

#define CHECK_WITH_PROP      if(!pWin){loge( "LOG_PROPERTIES pWin null");return;}\
                             if(!pWin->optional){loge( "LOG_PROPERTIES optional null");return;}\
                             if(!pWin->optional->userProps){loge( "LOG_PROPERTIES userProps null");return;}
#define CHECK_CHILD     pWin = pWin->firstChild; CHECK_WITH_PROP
#define STRCPY   char * atom_value = (char *)calloc(pProper->size + 1, sizeof(char));strncpy(atom_value, propData, pProper->size);
#define STRING_EQUAL(str1, str2) (strcmp((str1), (str2)) == 0 ? 1 : 0)

static inline JNIEnv *GetJavaEnv(void) {
    if (!jniVM) {
        return NULL;
    }
    JNIEnv *ret = NULL;
    (*jniVM)->GetEnv(jniVM, (void **) &ret, JNI_VERSION_1_6);
    return ret;
}

void android_update_texture(Window window) {
//    loge( "android_update_texture window:%x", window);
    WindAttribute *attr = _surface_find_window(sfWraper, window);
    if (!attr) {
        // 内嵌 widget（transient 弹层，比如 ToDesk 的二维码窗）不在 window_attrs 里，
        // 只存在于父窗口的 widgets[] 数组。以前这里直接 return，导致这类窗口在
        // 创建之后再也不更新纹理——窗口从 376x241 长到 439x305 时，画的还是旧内容，
        // 右边和下边就是黑的。
        Widget *widget = _surface_find_widget(sfWraper, window);
        if (widget) {
            android_update_widget_texture(widget);
            return;
        }
        logw( "android_update_texture not find window:%x", window);
        return;
    }
    if(!attr->pWin->viewable){
        logw("window:%lx no need update texture", window)
        return;
    }
    PixmapPtr pixmap = (PixmapPtr) (*pScreenPtr->GetWindowPixmap)(attr->pWin);
    if (!pixmap) {
        return;
    }
    // 诊断：窗口尺寸和它的 backing pixmap 尺寸不一致时，画出来就会缺一块
    // （ToDesk 弹窗 439x305 的窗口只画了 376x241 的内容，边上一条黑）。
    if (pixmap->drawable.width != attr->pWin->drawable.width
        || pixmap->drawable.height != attr->pWin->drawable.height) {
        logw("pixmap size mismatch window:%lx win:%dx%d pixmap:%dx%d attr:%.0fx%.0f",
             window, attr->pWin->drawable.width, attr->pWin->drawable.height,
             pixmap->drawable.width, pixmap->drawable.height, attr->width, attr->height);
    }
    TexturePrivRecPtr ptr = dixLookupPrivate(&attr->pWin->devPrivates, &FDEWindowTexturePrivateKey);
    GLuint texture_id = 0;
    if (ptr) {
        texture_id = ptr->texture;
//            loge( "android_update_texture texture:%x", ptr->texture);
    }

    // 依赖窗口 Damage 跟踪：内容未变化且纹理已就绪时跳过整幅纹理上传
    if (texture_id == 0 && attr->texture_id != 0 && attr->window_damage != NULL && !attr->dirty
        && attr->tex_w == pixmap->drawable.width && attr->tex_h == pixmap->drawable.height) {
        // 不上传纹理，但仍需刷新窗口几何信息
        attr->offset_x = (float) pixmap->screen_x;
        attr->offset_y = (float) pixmap->screen_y;
        attr->width = (float) pixmap->drawable.width;
        attr->height = (float) pixmap->drawable.height;
        return;
    }
    if (texture_id == 0 && (eglGetCurrentContext() == EGL_NO_CONTEXT || !pixmap->devPrivate.ptr
                            || pixmap->drawable.width == 0 || pixmap->drawable.height == 0)) {
        // 本次无法上传则保留 dirty，等下一次重绘重试
        return;
    }
    if (texture_id == 0) {
        attr->dirty = 0;
    }

    renderer_update_texture(pixmap->screen_x, pixmap->screen_y, pixmap->drawable.width,
                            pixmap->drawable.height, pixmap->devPrivate.ptr, 0, window,
                            texture_id);
}

void android_update_widget_texture(Widget *widget) {
    PixmapPtr pixmap = (PixmapPtr) (*pScreenPtr->GetWindowPixmap)(widget->pWin);
    // 诊断：窗口尺寸 vs 它 backing pixmap 的尺寸。两者不一致时，纹理里只有
    // pixmap 那一块有内容，其余是黑的——屏幕上就是"内容比窗口小一圈"。
    if (pixmap && (pixmap->drawable.width != widget->pWin->drawable.width
                   || pixmap->drawable.height != widget->pWin->drawable.height)) {
        logw("widget pixmap mismatch %lx win:%dx%d pixmap:%dx%d",
             widget->window, widget->pWin->drawable.width, widget->pWin->drawable.height,
             pixmap->drawable.width, pixmap->drawable.height);
    }
//    loge( "android_update_texture pixmap:%x", pixmap->drawable.id)
    TexturePrivRecPtr ptr = dixLookupPrivate(&widget->pWin->devPrivates, &FDEWindowTexturePrivateKey);
    GLuint texture_id = 0;
    if (ptr) {
        texture_id = ptr->texture;
//        loge( "android_update_texture texture:%x", ptr->texture);
    }
//    loge( "android_update_widget_texture window:%x pixmap:%x", widget->window, pixmap->drawable.id);
    renderer_update_widget_texture(pixmap->screen_x, pixmap->screen_y, pixmap->drawable.width,
                                   pixmap->drawable.height, pixmap->devPrivate.ptr, 1, widget,
                                   texture_id);
//    _surface_log_traversal_window(sfWraper);
}

//void android_destroy_window(Window window) {
//    logd( "android_destroy_window %x", window);
//    WindAttribute attribute = {0};
//    if (_surface_count_window_in_type(sfWraper, window, TYPE_WINDOW, &attribute)) {
//        logd( "destroy_activity type window %x", window);
//        WindAttribute *attr = _surface_find_window(sfWraper, attribute.frame);
//        attr->discard = 1;
//        android_destroy_activity(attr->index, attr->pWin, attr->window, ACTION_DESTORY,
//                                 attr->prop.support_wm_delete);
//        renderer_release_window(GetJavaEnv(), attr->window);
//        _surface_delete_window(sfWraper, attr->window);
//        glDeleteTextures(1, &attr->texture_id);
//    } else if (_surface_count_window_in_type(sfWraper, window, TYPE_ANY, &attribute)) {
//        logd( "destroy_activity type any %x", window);
//        attribute.discard = 1;
//        android_destroy_activity(attribute.index, attribute.pWin, attribute.window, ACTION_DESTORY,
//                                 attribute.prop.support_wm_delete);
//        renderer_release_window(GetJavaEnv(), attribute.window);
//        _surface_delete_window(sfWraper, attribute.window);
//        glDeleteTextures(1, &attribute.texture_id);
//    } else if (_surface_count_widget(sfWraper, window)) {
//        logd( "destroy widget");
//        Widget *widget = _surface_find_widget(sfWraper, window);
//        widget->discard = 1;
//        glDeleteTextures(1, &widget->texture_id);
//        renderer_release_window(GetJavaEnv(), window);
//        _surface_remove_widget(sfWraper, window);
//    }
//}

static void android_destroy_window_damage(WindAttribute *attr) {
    if (attr && attr->window_damage) {
        // DamageDestroy 回调会把 attr->window_damage 置空，必须在 attr 被删除前调用
        DamageDestroy((DamagePtr) attr->window_damage);
        attr->window_damage = NULL;
    }
}

/* 待建宿主表（表结构定义在文件后面，见 pending_hosts）：
 * 窗口在宿主建出来之前就被 unmap / destroy 时，把待建记录连同属性一起丢掉。 */
static void pending_host_discard(Window window);

void android_destroy_window(Window window) {
    logd( "android_destroy_window %x", window);
    _surface_log_traversal_window(sfWraper);
    pending_host_discard(window);
    WindAttribute attribute = {0};
    if(_surface_count_window_in_type(sfWraper, window, TYPE_ANY, &attribute))
    {
        logd( "destroy attribute:%0x", window);
        if(attribute.android_component == ANDROID_COMPONENT_VIEW){
            logd( "destroy view window:%x", attribute.window);
            android_destroy_view(0, attribute.pWin, attribute.prop.transient, attribute.window, ACTION_DISMISS);
            android_destroy_window_damage(&attribute);
            renderer_release_window(GetJavaEnv(), attribute.window);
            _surface_delete_window(sfWraper, attribute.window);
        } else {
            logd( "destroy activity window:%x", attribute.frame);
            android_destroy_activity(attribute.index, attribute.pWin, attribute.window,
                                     ACTION_DESTORY,
                                     attribute.prop.support_wm_delete);
//            android_destroy_window(attribute.window);
            android_destroy_window_damage(&attribute);
            renderer_release_window(GetJavaEnv(), attribute.window);
            _surface_delete_window(sfWraper, attribute.window);
        }

    }
    else if (_surface_count_widget(sfWraper, window))
    {
        logd( "unmap widget:%0x", window);
        Widget *widget = _surface_find_widget(sfWraper, window);
        if (!widget->inbounds) {
            android_destroy_view(0, widget->pWin, widget->task_to, widget->window, ACTION_DISMISS);
        }
        widget->discard = 1;
        renderer_release_window(GetJavaEnv(), widget->window);
        _surface_remove_widget(sfWraper, window);
    }
    window_facts_forget(window);
}

void android_unmap_window(Window window) {
    logd( "%x", window);
    _surface_log_traversal_window(sfWraper);
    /* 还没建宿主就被 unmap：探测窗（建出来探一下尺寸、马上丢掉）到这一步就结束，
     * 把待建记录连同它的属性一起丢掉，别留下一个永远等不到 map 的表项。 */
    pending_host_discard(window);
    WindAttribute attribute = {0};
    if(_surface_count_window_in_type(sfWraper, window, TYPE_ANY, &attribute))
    {
        logd( "unmap attribute:%0x", window);
        if(attribute.android_component == ANDROID_COMPONENT_VIEW){
            logd( "unmap view window:%x", attribute.window);
            android_destroy_view(0, attribute.pWin, attribute.prop.transient, attribute.window, ACTION_DISMISS);
            android_destroy_window_damage(&attribute);
            renderer_release_window(GetJavaEnv(), attribute.window);
            _surface_delete_window(sfWraper, attribute.window);
        } else {
            if(attribute.prop.net_wm_name && STRING_EQUAL("WPS文字", attribute.prop.net_wm_name))
            {
                logd( "unmap activity window:%x", attribute.prop.net_wm_name);
//                            android_destroy_activity(attribute.index, attribute.pWin, attribute.window,
//                                     ACTION_DESTORY,
//                                     attribute.prop.support_wm_delete);
//                android_destroy_window(attribute.window);
//                glDeleteTextures(1, &attribute.texture_id);
//                renderer_release_window(GetJavaEnv(), attribute.window);
//                _surface_delete_window(sfWraper, attribute.window);
            }
        }

    }
    else if (_surface_count_widget(sfWraper, window))
    {
        logd( "unmap widget:%0x", window);
        Widget *widget = _surface_find_widget(sfWraper, window);
        if (!widget->inbounds) {
            android_destroy_view(0, widget->pWin, widget->task_to, widget->window, ACTION_DISMISS);
        }
        widget->discard = 1;
        renderer_release_window(GetJavaEnv(), widget->window);
        _surface_remove_widget(sfWraper, window);
    }
    window_facts_forget(window);
}

//void android_redirect_window_1(WindowPtr pWin) {
//    logd( "%lx", pWin->drawable.id)
//    //fill some properties
//    int redirect = pWin->overrideRedirect;
//    bool intransient_bounds = false;
//    Window taskTo = 0;
//    // get real property (name leader transient)
//    WindProperty aProperty;
//    memset(&aProperty, 0, sizeof(WindProperty));
//
//    //got a tray window
//    property_get(pWin, &aProperty);
//    if (pWin->firstChild && !redirect && aProperty.window_type != _WM_WINDOW_TYPE_SYSTRAY) {
//        if (!pWin->firstChild->overrideRedirect) {
//            property_get(pWin->firstChild, &aProperty);
//        } else {
//            property_get(pWin->firstChild->nextSib, &aProperty);
//        }
//    } else {
//        property_get(pWin, &aProperty);
//    }
//    _surface_log_traversal_window(sfWraper);
//    Atom win_type = aProperty.window_type;
//    if (aProperty.transient != 0) {
//        WindAttribute *attr = _surface_find_window(sfWraper, aProperty.transient);
//        if (attr) {
//            taskTo = attr->window;
//            intransient_bounds = util_check_window_bounds(pWin, attr);
//        }
//    }
//
//    loge( "%x redirect:%d atom:%d transient:%x, "
//               "taskTo:%x inbounds:%d mapped:%d clientNum:%d prop.window_type %d",
//        pWin->drawable.id, redirect, win_type, aProperty.transient, taskTo,
//        intransient_bounds, pWin->mapped, clientNum, aProperty.window_type);
//    //TODO revert from steam
//
//
//    if (redirect) {
//        if (taskTo != 0) {
//            taskTo = focusWindow;
//        }
//        if (_surface_count_window(sfWraper, taskTo)) {
//            android_redirect_widget(pWin, aProperty, taskTo);
//            property_cleanup(&aProperty);
//            return;
//        } else {
//            aProperty.window_type = _WM_WINDOW_TYPE_SYSTIP;
//        }
//    }
//
//
//    if (_surface_count_window(sfWraper, pWin->drawable.id)) {
//        logd( "already redirect_window window:%lx", pWin->drawable.id)
//        WindAttribute *attr = _surface_find_window(sfWraper, pWin->drawable.id);
////        if( attr->frame) {
////            android_create_or_map_window(*attr, attr->prop, taskTo, intransient_bounds, true);
////        } else {
//        JNIEnv *JavaEnv = GetJavaEnv();
//        if (JavaEnv && JavaCmdEntryPointClass) {
//            jmethodID method = (*JavaEnv)->GetStaticMethodID(JavaEnv, JavaCmdEntryPointClass,
//                                                             "xserverMapWindow",
//                                                             "(J)V");
//            (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass,
//                                             method, (long) pWin->drawable.id);
//
////            }
//        }
//
////        property_cleanup(&prop);
//        return;
//    } else if (!redirect || aProperty.window_type == _WM_WINDOW_TYPE_SYSTIP) {
//        PixmapPtr pixmap = (*pScreenPtr->GetWindowPixmap)(pWin);
//        int x = pWin->drawable.x;
//        int y = pWin->drawable.y;
//        int w = pixmap->drawable.width;
//        int h = pixmap->drawable.height;
//        GLuint tid = renderer_gen_bind_texture(x, y, w, h, pixmap->devPrivate.ptr, 0);
//        WindAttribute windAttribute = {
//                .offset_x = x,
//                .offset_y = y,
//                .width = w,
//                .height = h,
//                .pWin = pWin,
//                .window = pWin->drawable.id,
//                .texture_id = tid,
//                .widget_size = 0,
////                .prop = prop
//        };
//        property_win_copy(&windAttribute.prop, &aProperty);  // ✅ 深拷贝
//        if (pWin->firstChild) {
//            windAttribute.child = pWin->firstChild->drawable.id;
//            windAttribute.frame = pWin->drawable.id;
//        }
//        logd("%x to redirect", pWin->drawable.id)
////        printWindAttribute(&windAttribute);
//        _surface_redirect_window(sfWraper, pWin->drawable.id, &windAttribute, win_type);
//        android_create_or_map_window(windAttribute, aProperty, taskTo, intransient_bounds, true);
//        _surface_log_traversal_window(sfWraper);
////        property_cleanup(&prop);
//        return;
//    }
//}

/**
 * // start to redirect
// 1. 检查是否已经重定向
if (already_redirected) {
    // 如果是：映射窗口
    map_window();
} else {
    // 如果否：准备创建 Android 组件
    // ready to create android component

    // 2. 选择正确的类型
    // choose the right type

    // 3. 决定类型
    // decide the type

    // 检查是否覆盖重定向
    if (override_redirect == yes) {
        // 检查窗口瞬态是否已恢复
        if (window_transient_for_is_resumed == yes) {
            // 如果是：广播到窗口 (原生/native)
            broadcast_to_window();
            // 这是 Java 层的操作
            // java
        } else {
            // 如果否：继续到创建系统视图
            // go to create a system view

            // 检查类型是否大于等于 1000
            if (type >= 1000) {
                // 如果类型 >= 1000 (帧窗口)
                // frame window
                // 创建活动 (Activity)
                create_a_activity();
            } else {
                // 如果类型 < 1000 (非帧窗口)
                // non-frame window
                // 创建系统视图 (System View)
                create_a_system_view();

                // 在 Android 视图系统中
                // in android view system

                // 决定视图类型...
                decide_view_type_...();
            }
        }
    } else {
        // 检查类型是否大于等于 1000
        if (type >= 1000) {
            // 如果类型 >= 1000 (帧窗口)
            // frame window
            // 创建活动 (Activity)
            create_a_activity();
        } else {
            // 如果类型 < 1000 (非帧窗口)
            // non-frame window
            // 创建系统视图 (System View)
            create_a_system_view();

            // 在 Android 视图系统中
            // in android view system

            // 决定视图类型...
            decide_view_type_...();
        }
    }
}
 */
// 窗口内容脏时只打标记，渲染阶段据此跳过未变化窗口的纹理上传
static void lorie_window_damage_report(DamagePtr pDamage, RegionPtr pRegion, void *closure) {
    WindAttribute *attr = (WindAttribute *) closure;
    if (attr) {
        attr->dirty = 1;
    }
    // 清空 damage 区域，下一次绘制才能再次触发回调
    DamageEmpty(pDamage);
}

static void lorie_window_damage_destroy(DamagePtr pDamage, void *closure) {
    WindAttribute *attr = (WindAttribute *) closure;
    if (attr) {
        attr->window_damage = NULL;
        attr->dirty = 1;    // 失去 damage 跟踪后退化为每帧上传
    }
}

// 只有顶层窗口（composite 重定向后拥有独立 pixmap，子树绘制也落在该 pixmap）才能按窗口跟踪
void android_register_window_damage(WindowPtr pWin, Window window) {
    if (!pWin || !pWin->parent || pWin->parent != pScreenPtr->root) {
        return;
    }
    WindAttribute *attr = _surface_find_window(sfWraper, window);
    if (!attr || attr->window_damage) {
        return;
    }
    DamagePtr damage = DamageCreate(lorie_window_damage_report, lorie_window_damage_destroy,
                                    DamageReportNonEmpty, TRUE, pScreenPtr, attr);
    if (!damage) {
        loge("android_register_window_damage: DamageCreate failed window:%lx", (unsigned long) window);
        attr->dirty = 1;
        return;
    }
    DamageRegister(&pWin->drawable, damage);
    attr->window_damage = damage;
    attr->dirty = 1;
}

// 弹窗判别：决定这个窗口用 View 还是 Activity 承载，也决定 WM 要不要给它建 frame。
// 两边（这里和 fusionwindowmanager 的 checkPopupLikeWindow）必须用同一套判据，
// 否则会出现"WM 托管、宿主按浮层渲染"的错位——位置由 WM 定，菜单就飞到屏幕顶上。
//
//   1) _NET_WM_WINDOW_TYPE 属于菜单/提示类（MENU/POPUP_MENU/DROPDOWN_MENU/COMBO/
//      TOOLTIP/DND）：本来就不该被 reparent，坐标是绝对的；
//   2) UTILITY 且 WM_HINTS.input == False：ToDesk 的下拉菜单是这类，要键盘的
//      工具窗（调色板）不算；
//   3) _KDE_NET_WM_WINDOW_TYPE_OVERRIDE + SKIP_TASKBAR：老的"伪 OR"判据。
static bool window_is_menu_type(const char *name) {
    return name && (STRING_EQUAL(name, "_NET_WM_WINDOW_TYPE_MENU")
                    || STRING_EQUAL(name, "_NET_WM_WINDOW_TYPE_POPUP_MENU")
                    || STRING_EQUAL(name, "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU")
                    || STRING_EQUAL(name, "_NET_WM_WINDOW_TYPE_COMBO")
                    || STRING_EQUAL(name, "_NET_WM_WINDOW_TYPE_TOOLTIP")
                    || STRING_EQUAL(name, "_NET_WM_WINDOW_TYPE_DND"));
}

static bool window_hints_input_false(WindowPtr pWin) {
    PropertyPtr pHints = NULL;
    if (property_lookup_string(&pHints, pWin, "WM_HINTS") && pHints && pHints->data
        && pHints->format == 32 && pHints->size >= 2) {
        CARD32 *v = (CARD32 *) pHints->data;
        // ICCCM WM_HINTS：flags 第 0 位是 InputHint，第 1 个字是 input
        return (v[0] & (1u << 0)) && v[1] == 0;
    }
    return false;
}

/* WM_HINTS 里是否**显式**声明了 input=true。
 *
 * 为什么需要区分"显式"：ICCCM 规定没有 WM_HINTS 时 input 默认 True，而 Qt 会给每个窗口
 * 都写 input=1。只看"input 为真"会把所有工具面板都判成需要键盘的独立窗口。
 * 只有真的写了 InputHint 且值为 1，才算客户端明确要求键盘。 */
static bool window_hints_input_explicit_true(WindowPtr pWin) {
    PropertyPtr pHints = NULL;
    if (property_lookup_string(&pHints, pWin, "WM_HINTS") && pHints && pHints->data
        && pHints->format == 32 && pHints->size >= 2) {
        CARD32 *v = (CARD32 *) pHints->data;
        return (v[0] & (1u << 0)) && v[1] != 0;
    }
    return false;
}

/* 这个窗口有没有 WM_TRANSIENT_FOR：有就说明它是挂在父窗口上的附属窗口
 * （工具面板、菜单、对话框），不是独立任务。 */
static bool window_has_transient(WindowPtr pWin) {
    PropertyPtr p = NULL;
    if (property_lookup_string(&p, pWin, WINDWO_TRANSIENT_FOR) && p && p->data
        && p->format == 32 && p->size >= 1) {
        return ((Window *) p->data)[0] != None;
    }
    return false;
}

static bool window_is_popup_like(WindowPtr pWin) {
    bool kdeOverride = false;
    bool utility = false;
    bool skipTaskbar = false;
    bool inputFalse = window_hints_input_false(pWin);

    PropertyPtr pType;
    if (property_lookup_string(&pType, pWin, WINDOW_TYPE) && pType && pType->data) {
        ATOM *atoms = (ATOM *) pType->data;
        for (int i = 0; i < pType->size; i++) {
            const char *name = NameForAtom(atoms[i]);
            if (window_is_menu_type(name)) {
                return true;
            }
            if (name && STRING_EQUAL(name, "_KDE_NET_WM_WINDOW_TYPE_OVERRIDE")) {
                kdeOverride = true;
            } else if (name && STRING_EQUAL(name, "_NET_WM_WINDOW_TYPE_UTILITY")) {
                utility = true;
            }
        }
    }
    PropertyPtr pState;
    if (property_lookup_string(&pState, pWin, "_NET_WM_STATE") && pState && pState->data) {
        ATOM *atoms = (ATOM *) pState->data;
        for (int i = 0; i < pState->size; i++) {
            const char *name = NameForAtom(atoms[i]);
            if (name && STRING_EQUAL(name, "_NET_WM_STATE_SKIP_TASKBAR")) {
                skipTaskbar = true;
                break;
            }
        }
    }

    // 小尺寸浮动工具条（WPS 的 102x40 黑条）：UTILITY + (KDE override 或 SKIP_TASKBAR)
    // + 小尺寸。即使 input=1 也按浮层处理——它只吃鼠标，做成独立窗口反而多一个任务窗口。
    if (utility && (kdeOverride || skipTaskbar)
        && pWin->drawable.width > 0 && pWin->drawable.width <= 320
        && pWin->drawable.height > 0 && pWin->drawable.height <= 120) {
        return true;
    }
    if (utility && inputFalse) {
        return true;
    }
    /* UTILITY + SKIP_TASKBAR：应用自己说了"我不是任务"。带 WM_TRANSIENT_FOR 的是挂在
     * 父窗口上的工具面板（kylin-software-center 的 320x416 就是这种，虽然 input 显式是
     * True —— Qt 对所有窗口都这么写），必须按浮层处理；不带 transient 的才留给独立窗口
     * （WPS 登录框：UTILITY + input=true，但没有 SKIP_TASKBAR）。
     * 以前要求尺寸 <= 320x120，320x416 的面板正好被挡在外面，结果建了个独立 Activity：
     * 闪一下就走、坐标也对不上。 */
    if (utility && skipTaskbar
        && (window_has_transient(pWin) || !window_hints_input_explicit_true(pWin))) {
        logd("popup_like hit window:%lx transient:%d", pWin->drawable.id,
             window_has_transient(pWin));
        return true;
    }
    // 诊断：重定向那一刻这些因子各是什么值。属性通常在 CreateNotify 之后才设，
    // 如果这里 skipTaskbar/transient 都是 0、而事后的 xprop 能看到，就说明
    // "属性还没就绪就判了宿主"，需要等属性到了再重判一次。
    logd("popup_like miss window:%lx utility:%d skipTaskbar:%d kde:%d transient:%d inputFalse:%d",
         pWin->drawable.id, utility, skipTaskbar, kdeOverride,
         window_has_transient(pWin), inputFalse);
    // KDE override + SKIP_TASKBAR：不参与任务管理的弹层（WPS 的下拉面板）。
    // 不看 input —— 这类面板 input 常常是 TRUE，但做成独立窗口交互就变味了。
    if (kdeOverride && skipTaskbar) {
        return true;
    }
    // 要键盘的窗口不能走浮层：浮层宿主是 FLAG_NOT_FOCUSABLE，
    // WPS 的"账号登录"就是 UTILITY + KDE override + input=true，
    // 按老判据会被塞进浮层，结果登录框能看不能打字。
    if (!kdeOverride || !inputFalse) {
        return false;
    }
    return false;
}

/* ---------------------------------------------------------------------------
 * JNI 方法 ID 缓存
 *
 * 这些回调都在窗口生命周期/几何变化的热路径上（每个窗口创建、每次 configure 都要走），
 * 而 GetStaticMethodID 每次都要按"类 + 名字 + 签名"重新查一遍表，属于纯重复劳动。
 * 这里用"文件级静态变量 + 小助手"缓存，第一次查到后直接复用。
 *
 * JavaCmdEntryPointClass 是全局引用、类不会被卸载；android.graphics.* 和
 * ParcelFileDescriptor 是系统类，同样不会卸载，所以缓存的 jmethodID 一直有效。
 * 多线程同时首次进入时最多各自查一次，结果相同，无害。
 * --------------------------------------------------------------------------- */
static jmethodID cache_static_method(JNIEnv *env, jclass cls, jmethodID *cache,
                                     const char *name, const char *signature)
{
    if (*cache == NULL && env != NULL && cls != NULL)
    {
        *cache = (*env)->GetStaticMethodID(env, cls, name, signature);
    }
    return *cache;
}

/* ---------------------------------------------------------------------------
 * 待建宿主表（deferred host）
 *
 * android_redirect_window() 的调用点是 WM 收到 MapNotify 后对 frame 调
 * NameWindowPixmap，这一刻 frame 已经 map 了，但它的客户端子窗口不一定：
 * WM 重新 reparent 时先把客户端 unmap、随后再 map。以前在这里立刻建宿主，
 * 就会出现"宿主先出现、紧接着被客户端的 unmap 拆掉"——肉眼就是"闪一下"。
 * 现在这里只登记 (frame, client, attr)，等客户端真正 map 的时候
 * （dix MapWindow → android_map_window）再建；在那之前就被 unmap 掉的窗口
 * 直接从表里丢弃，一个空宿主都不会出现。
 *
 * 表项持有 WindAttribute 的拷贝（含深拷贝的字符串），所以丢弃时必须
 * property_cleanup()。容量很小：同一时刻最多只有几个窗口处在
 * "frame 已 map / client 还没 map"这个几毫秒的窗口期里。
 * --------------------------------------------------------------------------- */
#define PENDING_HOST_MAX 8

typedef struct {
    Window frame;
    Window client;
    WindAttribute attr;
    int used;
} PendingHost;

static PendingHost pending_hosts[PENDING_HOST_MAX];

static void pending_host_release(PendingHost *p) {
    if (!p) return;
    property_cleanup(&p->attr.prop);
    memset(p, 0, sizeof(*p));
}

static PendingHost *pending_host_find(Window window) {
    if (window == None) return NULL;
    for (int i = 0; i < PENDING_HOST_MAX; i++) {
        if (pending_hosts[i].used
            && (pending_hosts[i].frame == window || pending_hosts[i].client == window)) {
            return &pending_hosts[i];
        }
    }
    return NULL;
}

/* 登记一个待建宿主；表满时退回旧行为（立刻建），保证窗口不会永远不显示 */
static void pending_host_admit(WindAttribute *attr, Window frame, Window client) {
    if (!attr) {
        return;
    }
    PendingHost *slot = NULL;
    for (int i = 0; i < PENDING_HOST_MAX; i++) {
        if (!pending_hosts[i].used) {
            slot = &pending_hosts[i];
            break;
        }
    }
    if (!slot) {
        loge("pending host table full, create window:%lx now", frame);
        android_create_or_map_window(*attr, attr->prop, 0, false, true);
        return;
    }
    memset(slot, 0, sizeof(*slot));
    slot->frame = frame;
    slot->client = client;
    /* 结构体浅拷贝后把字符串重新深拷贝一份：attr 归调用方（surface manager 也保存了一份） */
    slot->attr = *attr;
    memset(&slot->attr.prop, 0, sizeof(WindProperty));
    property_win_copy(&slot->attr.prop, &attr->prop);
    slot->used = 1;
    logd("pending host frame:%lx client:%lx", frame, client);
}

/* 窗口在宿主建出来之前就没了：丢掉待建记录（否则属性字符串会一直挂着，
 * 而且下一次 map 会拿一个已经失效的 pWin 去建宿主）。 */
static void pending_host_discard(Window window) {
    PendingHost *p = pending_host_find(window);
    if (!p) return;
    logd("drop pending host frame:%lx client:%lx (gone before map)", p->frame, p->client);
    pending_host_release(p);
}

/* 窗口真正 map 了：如果它在待建表里，现在把宿主建出来 */
void android_map_window(Window window) {
    PendingHost *p = pending_host_find(window);
    if (!p) {
        return;
    }
    WindAttribute attr = p->attr;
    Window frame = p->frame;
    Window client = p->client;
    /* 记录已从表里摘掉，attr 的字符串所有权转到局部变量 */
    memset(&p->attr.prop, 0, sizeof(WindProperty));
    p->used = 0;
    logd("android_map_window %lx -> create host frame:%lx client:%lx", window, frame, client);
    android_create_or_map_window(attr, attr.prop, 0, false, true);
    property_cleanup(&attr.prop);
}

/* Xserver 的静态入口 */
static jmethodID m_xserverMapWindow;
static jmethodID m_updateWindowAttribute;
static jmethodID m_createBitmapFromNative;
static jmethodID m_startOrUpdateWindow;
static jmethodID m_configureWidget;
static jmethodID m_closeOrDestroyWindow;
static jmethodID m_updateCursor;
static jmethodID m_updateXserverCliptext;
static jmethodID m_requestConnection;
/* 系统类 */
static jmethodID m_pfdAdoptFd;
static jmethodID m_bitmapCreateBitmap;
static jmethodID m_bitmapConfigValueOf;

void android_redirect_window(WindowPtr pWin) {
    //already redirect to android
    if(_surface_count_window_any(sfWraper, pWin->drawable.id)){
        loge( "already redirect_window window:%lx", pWin->drawable.id)
        /* 兜底：WM 会在 frame 和 client 各自 MapNotify 时各 NameWindowPixmap 一次。
         * 如果宿主的创建还在待建表里（客户端那次 MapWindow 没等到），第二次进到这里
         * 就把它补建出来，避免窗口一直不显示。没有待建记录时什么都不做。 */
        android_map_window(pWin->drawable.id);
        WindAttribute *attr = _surface_find_window(sfWraper, pWin->drawable.id);
        JNIEnv *JavaEnv = GetJavaEnv();
        if (JavaEnv && JavaCmdEntryPointClass) {
            jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_xserverMapWindow,
                                                   "xserverMapWindow", "(J)V");
            if (method) {
                (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass,  method, (long) pWin->drawable.id);
            }
        }
        return;
    }

    //lunch activity
    PropertyPtr pProp;
    int rc = property_lookup(&pProp, pWin, XA_WM_NAME);
    char *wm_name = property_copy_data(pProp->data, pProp->size);
    if(rc &&  wm_name && STRING_EQUAL(wm_name, "android_frame")){
        logd( "ready to redirect_activity %lx", pWin->drawable.id)
        loge( "key_process redirect_window frame %lx should lunch activity", pWin->drawable.id)
        logd( "     get property from its first child", pWin->drawable.id)
        WindowPtr p;
        if (!pWin->firstChild->overrideRedirect) {
            p = pWin->firstChild;
        } else {
            p = pWin->firstChild->nextSib;
        }
        // 一个属性都没有的顶层窗口：ICCCM 要求属性在 map 之前设好，map 之后还一个都没有的，
        // 基本都是工具包建了就马上销毁的临时窗（kylin-os-manager 启动时会建两个 716x36
        // 的裸窗口，每次都会闪出一个空宿主）。直接不重定向，让它安静地消失。
        if (!p || !p->optional || !p->optional->userProps) {
            logd("skip redirect for propertyless window %lx", p ? p->drawable.id : 0);
            return;
        }
        WindAttribute *attr = android_create_attr(pWin, p);
        /* 宿主类型之前在这里写死成 ACTIVITY，于是"工具面板类"窗口（UTILITY /
         * 菜单类 / transient + SKIP_TASKBAR）也被建成了独立 Activity：闪一下就走、
         * 坐标也对不上。判定必须用客户端子窗口 p —— 类型/状态/transient 这些属性
         * 都在客户端窗口上，frame 上一个都没有。 */
        if (window_is_popup_like(p)) {
            attr->android_component = ANDROID_COMPONENT_VIEW;
            logd("android_frame %lx: client %lx popup-like -> VIEW", pWin->drawable.id,
                 p->drawable.id);
        } else {
            attr->android_component = ANDROID_COMPONENT_ACTIVITY;
        }
        _surface_redirect_window(sfWraper, pWin->drawable.id, attr, attr->prop.window_type);
        android_register_window_damage(pWin, pWin->drawable.id);
        /* 宿主推迟到客户端窗口真正 map 时再建（见 pending_hosts 的注释）：
         * 这时 frame 刚被 WM map 出来，客户端子窗口往往还处在"reparent 后还没 map"
         * 的那几毫秒里，先建宿主就会被紧接着的 UnmapNotify 拆掉，肉眼看到一闪。 */
        pending_host_admit(attr, pWin->drawable.id, p->drawable.id);
        /* WM 有可能先 map 客户端、再 map frame；那种顺序下不会再有一次 MapNotify，
         * 这里按"已经 mapped"补建一次。 */
        if (p->mapped) {
            android_map_window(p->drawable.id);
        }
        return;
    }

    loge( "key_process ready to redirect_view %lx", pWin->drawable.id)
    //lunch system view
    PropertyPtr pType;
    rc = property_lookup_string(&pType, pWin, WINDOW_TYPE);
    if(rc){
        ATOM type = ((ATOM*)(pType->data))[0];
        logd( "window type %d ", type)
        if(rc && type >= _WM_WINDOW_TYPE_SYSTRAY){
            logd( "redirect_view %lx for systemtray ", pWin->drawable.id)
            WindAttribute *attr = android_create_attr(pWin, pWin);
            attr->android_component = ANDROID_COMPONENT_VIEW;
            attr->override_window_type = _WM_WINDOW_TYPE_SYSTRAY;
            _surface_redirect_window(sfWraper, pWin->drawable.id, attr, attr->prop.window_type);
            android_register_window_damage(pWin, pWin->drawable.id);
            android_create_or_map_window(*attr, attr->prop, 0, false, true);
            return;
        }
    }
    if(pWin->overrideRedirect || window_is_popup_like(pWin)){
        WindProperty windProperty;
        WindAttribute* attr;
        memset(&windProperty, 0, sizeof(WindProperty));
        property_get(pWin, &windProperty);
        loge( "key_process redirect_view %x for overrideRedirect transient:%x leader:%x, pid:%ld, windowtype:%d",
            pWin->drawable.id, windProperty.transient, windProperty.leader, windProperty.pid, windProperty.window_type)
        _surface_log_traversal_window(sfWraper);
        if(windProperty.transient){
            attr = _surface_find_window_in_type(sfWraper, TYPE_ANY , windProperty.transient);
            if(attr)
            {
                logd( "redirect_view %x for transient found attr:%x", pWin->drawable.id, attr->window)
            }
        } else if(focusWindow){
            // 不再用 leader 找父窗口：同一个应用的所有窗口共享一个 leader
            // （WPS 的登录框/工具栏就被挂到了 splash 上）。找不到 transient
            // 时优先跟随当前焦点窗口，再退回 pid。
            attr = _surface_find_window_in_type(sfWraper, TYPE_ANY , focusWindow);
            if(attr)
            {
                logd( "redirect_view %x for focusWindow found attr:%x", pWin->drawable.id, attr->window)
            }
        } else if (windProperty.pid) {
            attr = _surface_find_window_in_type(sfWraper, TYPE_ANY , windProperty.pid);
            if(attr)
            {
                logd( "redirect_view %x for pid found attr:%x", pWin->drawable.id, attr->window)
            }
        }
        // transient 的弹层优先内嵌进父窗口的 Surface（相当于 X 里当子窗口画）：
        // 层级跟随父窗口、超出部分被裁掉，这才是 KDE override 这类"贴片"该有的行为。
        // 以前还要求 attr->status >= FOCUSED，父窗口一失焦就退化成独立浮层，
        // 于是它浮到了所有窗口上面。
        // 只把"真正的 transient 子窗口"内嵌进父窗口的 Surface。
        // 没有 WM_TRANSIENT_FOR 的（ToDesk 的二维码弹窗 transient=0）内嵌进当前焦点
        // 窗口是错的：它在 surface manager 里只有 widget 记录、没有 window_attrs 登记，
        // 后续 configure/damage 都找不到它，纹理停在创建时的大小（439x305 的窗口
        // 只画了 376x241 的内容，边上一条黑）。这种窗口走独立 view 分支。
        if(windProperty.transient && attr && attr->android_component > ANDROID_COMPONENT_VIEW){
            logd( "redirect_widget  %x should create view for widget", pWin->drawable.id)
            android_redirect_widget(pWin, windProperty, attr->window);
            property_cleanup(&windProperty);
            return;
        } else {
            logd( "transient window not resumed redirect_widget  %lx should create view for attr", pWin->drawable.id)
            WindAttribute *create_attr = android_create_attr(pWin, pWin);
            create_attr->override_window_type = _WM_WINDOW_TYPE_SYSTIP;
            create_attr->android_component = ANDROID_COMPONENT_VIEW;
            _surface_redirect_window(sfWraper, pWin->drawable.id, create_attr, create_attr->override_window_type);
            android_register_window_damage(pWin, pWin->drawable.id);
            android_create_or_map_window(*create_attr, create_attr->prop, 0, false, true);
            return;
        }
    }
}

WindAttribute *android_create_attr(WindowPtr pWin, WindowPtr pPropWin) {
    WindProperty windProperty;
    Window taskTo = 0;
    memset(&windProperty, 0, sizeof(WindProperty));
    property_get(pPropWin, &windProperty);
    if(windProperty.net_wm_name && STRING_EQUAL("WPS文字", windProperty.net_wm_name))
    {
        windProperty.support_motif = 1;
    }
    PixmapPtr pixmap = (*pScreenPtr->GetWindowPixmap)(pWin);
    int x = pWin->drawable.x;
    int y = pWin->drawable.y;
    int w = pixmap->drawable.width;
    int h = pixmap->drawable.height;
    logd( " %lx x:%d y:%d w:%d h:%d", pWin->drawable.id, x, y, w, h)
    GLuint tid = renderer_gen_bind_texture(x, y, w, h, pixmap->devPrivate.ptr, 0);
    // 使用 calloc 替代 malloc + memset
    WindAttribute *windAttribute = (WindAttribute *)calloc(1, sizeof(WindAttribute));
    if (!windAttribute) {
        loge("Failed to allocate WindAttribute");
        return NULL;
    }
    windAttribute->offset_x = x;
    windAttribute->offset_y = y;
    windAttribute->width = w;
    windAttribute->height = h;
    windAttribute->pWin = pWin;
    windAttribute->window = pWin->drawable.id;
    windAttribute->texture_id = tid;
    windAttribute->widget_size = 0;
    windAttribute->discard = 0;
    windAttribute->dirty = 1;
    windAttribute->window_damage = NULL;
    windAttribute->status = 0;
    windAttribute->level = 0;
    property_win_copy(&windAttribute->prop, &windProperty);
    if (pWin->firstChild) {
        windAttribute->child = pWin->firstChild->drawable.id;
        windAttribute->frame = pWin->drawable.id;
    }
    logd( "%lx redirect:%d x:%d y:%d w:%d h:%d atom:%d transient:%lx, "
               "taskTo:%lx mapped:%d clientNum:%d prop.window_type %d",
        pWin->drawable.id, x, y, w, h, pWin->overrideRedirect, windProperty.window_type,
        windProperty.transient, taskTo, pWin->mapped, clientNum, windProperty.window_type);

    // 证据快照：把"这个窗口身上有哪些元数据"记下来，供
    // WindowRolePolicy 做判定和诊断。这里只采集，不做任何判断。
    {
        WindowFacts facts;
        window_facts_capture(pWin, pPropWin, &facts);
        window_facts_record(&facts);
    }

    return windAttribute;
}

// 仅读取与 Android 窗口宿主类型/装饰相关的属性；
// 不复用 property_get 以避免反复转换 icon 造成 jobject global ref 泄漏
static void property_get_type_info(WindowPtr pWin, WindProperty *prop) {
    memset(prop, 0, sizeof(WindProperty));
    prop->window = pWin->drawable.id;
    bool overrideRedirect = pWin->overrideRedirect;
    PropertyPtr pProper = (pWin->optional) ? pWin->optional->userProps : NULL;
    while (pProper) {
        ATOM name = pProper->propertyName;
        unsigned char *propData = pProper->data;
        if (STRING_EQUAL(NameForAtom(name), WINDOW_TYPE)) {
            Atom *atoms = (Atom *) propData;
            for (int i = 0; i < pProper->size; i++) {
                if (atoms[i] == _WM_WINDOW_TYPE_SYSTRAY) {
                    prop->window_type = _WM_WINDOW_TYPE_SYSTRAY;
                    break;
                }
                if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_NORMAL)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_NORMAL;
                    if (!overrideRedirect) {
                        break;
                    } else {
                        prop->window_type = _NET_WM_WINDOW_TYPE_MENU;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), "_NET_WM_WINDOW_TYPE_SPLASH")) {
                    // 启动画面：不能落回 NORMAL，否则会被当成普通窗口套上标题栏
                    prop->window_type = _NET_WM_WINDOW_TYPE_SPLASH;
                    if (!overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), "_KDE_NET_WM_WINDOW_TYPE_OVERRIDE")) {
                    // KDE override = "别装饰我、别进任务栏"；support_motif 在老 Java 侧
                    // 就表示"无装饰"，直接置 1，避免 splash/登录框被套上标题栏
                    prop->support_motif = 1;
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_DIALOG)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_DIALOG;
                    if (!overrideRedirect) {
                        break;
                    } else {
                        prop->window_type = _NET_WM_WINDOW_TYPE_MENU;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_UTILITY)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_UTILITY;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_POPUP)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_POPUP_MENU;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_MENU)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_MENU;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_TOOLTIP)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_TOOLTIP;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_COMBO)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_COMBO;
                    if (overrideRedirect) {
                        break;
                    }
                } else {
                    prop->window_type = atoms[i];
                }
            }
        } else if (STRING_EQUAL(NameForAtom(name), WINDWO_TRANSIENT_FOR)) {
            prop->transient = ((Window *) propData)[0];
        } else if (STRING_EQUAL(NameForAtom(name), NET_WINDOW_NAME)) {
            prop->net_wm_name = property_copy_data((char *) propData, pProper->size);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_CLASS)) {
            prop->wm_class = property_copy_data((char *) propData, pProper->size);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_NAME)) {
            prop->wm_name = property_copy_data((char *) propData, pProper->size);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_PROTOCOLS)) {
            Atom *atoms = (Atom *) propData;
            for (int i = 0; i < pProper->size; i++) {
                if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_DELETE_WINDOW)) {
                    prop->support_wm_delete = TRUE;
                }
            }
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_MOTIF_WM_HINTS)) {
            prop->support_motif = property_get_motif_hints(name, (uint32_t *) pProper->data,
                                                           pProper->size, pProper->format);
        }
        pProper = pProper->next;
    }
}

// X 窗口的类型/装饰/transient 属性变化时，把新的属性同步给 Java 侧已有宿主
void android_update_window_attribute(WindowPtr pWin, WindAttribute *old_attr) {
    WindProperty prop;
    property_get_type_info(pWin, &prop);

    int old_type = old_attr->override_window_type ? old_attr->override_window_type
                                                  : old_attr->prop.window_type;
    int new_type = old_attr->override_window_type ? old_attr->override_window_type
                                                  : prop.window_type;
    bool changed = old_type != new_type
                   || old_attr->prop.support_motif != prop.support_motif
                   || old_attr->prop.transient != prop.transient;
    if (!changed) {
        property_cleanup(&prop);
        return;
    }
    loge("window:%lx type changed old:%d new:%d motif old:%d new:%d transient old:%lx new:%lx",
         pWin->drawable.id, old_type, new_type,
         old_attr->prop.support_motif, prop.support_motif,
         old_attr->prop.transient, prop.transient);
    WindAttribute *stored = _surface_find_window(sfWraper, old_attr->window);
    if (!stored) {
        property_cleanup(&prop);
        return;
    }
    jobject old_icon = stored->prop.icon;
    property_win_copy(&stored->prop, &prop);   // 深拷贝字符串
    stored->prop.icon = old_icon;              // type_info 不携带 icon，保留原值

    JNIEnv *JavaEnv = GetJavaEnv();
    if (JavaEnv && JavaCmdEntryPointClass) {
        jstring wm_name = NULL, net_wm_name = NULL, wm_class = NULL;
        if (util_is_valid_utf8(prop.net_wm_name)) {
            net_wm_name = (*JavaEnv)->NewStringUTF(JavaEnv, prop.net_wm_name);
        }
        if (util_is_valid_utf8(prop.wm_name)) {
            wm_name = (*JavaEnv)->NewStringUTF(JavaEnv, prop.wm_name);
        }
        if (util_is_valid_utf8(prop.wm_class)) {
            wm_class = (*JavaEnv)->NewStringUTF(JavaEnv, prop.wm_class);
        }
        jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_updateWindowAttribute,
                                               "updateWindowAttribute",
                                               "(JJJILjava/lang/String;Ljava/lang/String;IIIIIJJJIIZIZJ)V");
        (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method,
                                         (long) stored->window, (long) prop.transient, (long) prop.leader,
                                         prop.window_type,
                                         wm_class, net_wm_name == NULL ? wm_name : net_wm_name,
                                         stored->pWin->drawable.x, stored->pWin->drawable.y,
                                         stored->pWin->drawable.width, stored->pWin->drawable.height,
                                         stored->index, (long) stored->pWin, (long) stored->window,
                                         (long) prop.transient,
                                         prop.support_wm_delete, prop.support_motif,
                                         false, clientNum,
                                         stored->android_component == ANDROID_COMPONENT_ACTIVITY,
                                         (long) stored->child);
        if (wm_name) (*JavaEnv)->DeleteLocalRef(JavaEnv, wm_name);
        if (net_wm_name) (*JavaEnv)->DeleteLocalRef(JavaEnv, net_wm_name);
        if (wm_class) (*JavaEnv)->DeleteLocalRef(JavaEnv, wm_class);
    }
    property_cleanup(&prop);
}

//update some effect property and do sth if need , eg. window icon
void property_update_android(WindowPtr pWin, Atom prop, ClientPtr client) {
    WindAttribute attribute = {0};
    if (!_surface_count_window_in_type(sfWraper, pWin->drawable.id,
                                       TYPE_WINDOW, &attribute)) {
        /* 这里直接 return 是图标/窗口类型不更新的常见原因：属性多半设在 client 窗口上，
         * 而 sfWraper 里登记的是 frame。日志里能看到到底哪个 XID 没登记。 */
        logd("property_update_android win:%lx not hosted, skip", pWin->drawable.id);
        return;
    }
    CHECK_WITH_PROP;
    const char *prop_name = NameForAtom(prop);
    if (prop_name == NULL) {
        return;
    }
    logd("property_update_android win:%lx prop:%s hosted", pWin->drawable.id, prop_name);
    if (STRING_EQUAL(prop_name, WINDOW_ICON)) {
        loge("window:%lx name:%s", pWin->drawable.id, NameForAtom(prop))
        PropertyPtr pProp;
        int rc = dixLookupProperty(&pProp, pWin, prop, client,
                                   DixReadAccess);
        if (rc == Success && pProp->size >= 2 && pProp->format == 32) {
            int *icon_data = (int *) pProp->data;
            int width = icon_data[0];
            int height = icon_data[1];
            long need = 2 + (long) width * height;
            if (width > 0 && height > 0 && need <= (long) pProp->size) {
                android_icon_update(icon_data + 2, width, height, (long) pWin->drawable.id);
            } else {
                loge("invalid _NET_WM_ICON w:%d h:%d size:%lu", width, height,
                     (unsigned long) pProp->size);
            }
        }
    } else if (STRING_EQUAL(prop_name, WINDOW_TYPE)
               || STRING_EQUAL(prop_name, WINDOW_MOTIF_WM_HINTS)
               || STRING_EQUAL(prop_name, WINDWO_TRANSIENT_FOR)) {
        android_update_window_attribute(pWin, &attribute);
    }
}

void android_icon_update(int *data, int width, int height, long window) {
    if (!data || width <= 0 || height <= 0) {
        loge( "Invalid input parameters: data=%p, width=%d, height=%d", data, width, height);
        return;
    }
    if (width > 8192 || height > 8192 || (long) width * height > 8192L * 8192L) {
        loge( "Icon too large: width=%d, height=%d", width, height);
        return;
    }
    JNIEnv *env = GetJavaEnv();
    if (!env) {
        loge( "Failed to get JavaEnv");
        return;
    }
    int dataLength = width * height;
    jintArray javaData = (*env)->NewIntArray(env, dataLength);
    if (!javaData) {
        loge( "Failed to create jintArray");
        return;
    }
    (*env)->SetIntArrayRegion(env, javaData, 0, dataLength, data);
    if (!JavaCmdEntryPointClass) {
        loge( "Failed to find class com/fde/x11/Xserver");
        return;
    }
    jmethodID mid = cache_static_method(env, JavaCmdEntryPointClass, &m_createBitmapFromNative,
                                        "createBitmapFromNative", "([IIIJ)V");
    if (!mid) {
        loge( "Failed to get method ID for createBitmapFromNative");
        (*env)->DeleteLocalRef(env, javaData);
        return;
    }
    (*env)->CallStaticVoidMethod(env, JavaCmdEntryPointClass, mid, javaData, width, height, window);
    (*env)->DeleteLocalRef(env, javaData);
    logd("android_icon_update window:%lx %dx%d -> createBitmapFromNative", window, width, height);
}

bool util_check_bounds(int x, int y, int w, int h, int x1, int y1, int w1, int h1) {
    logd("x:%d y:%d w:%d h:%d x1:%d y1:%d w1:%d h1:%d ",
        x, y, w, h, x1, y1, w1, h1);
    return (x >= x1 && y >= y1 && (x + w) <= (x1 + w1) && (y + h) <= (y1 + h1));
}

bool util_check_window_bounds(WindowPtr pWindow, WindAttribute *attr) {
    int x = pWindow->drawable.x;
    int y = pWindow->drawable.y;
    int w = pWindow->drawable.width;
    int h = pWindow->drawable.height;
    int x1 = attr->offset_x;
    int y1 = attr->offset_y;
    int w1 = attr->width;
    int h1 = attr->height;
    // 容差 2px：应用把悬浮条贴着父窗口右上角摆时，会出现 +1/+2 的溢出
    // （WPS 的 102 宽贴片在 800 宽的登录框上，右边缘正好差 1px，上边缘差 1px），
    // 严格包含判断会让它掉进"独立 view"分支，变成浮在所有窗口上的顶层窗口。
    // 注意容差要加在父窗口矩形上，不能加在子窗口矩形上——把子窗口矩形放大反而
    // 会让它更容易超出父窗口上边缘（y=241 的贴片，放大后 239 < 240 直接判失败）。
    const int tolerance = 2;
    bool inbound = util_check_bounds(x, y, w, h,
                                     x1 - tolerance, y1 - tolerance,
                                     w1 + tolerance * 2, h1 + tolerance * 2);
    logd( "inbound:%d", inbound);
    return inbound;
}

void android_redirect_widget(WindowPtr pWin, WindProperty prop, Window window) {
    PixmapPtr pixmap = (*pScreenPtr->GetWindowPixmap)(pWin);
    WindAttribute *attr = _surface_find_window(sfWraper, window);
    if (!attr) {
        loge("window:%lx taskto:%lx - attribute not found", pWin->drawable.id, window);
        return;
    }

    GLuint id = renderer_gen_bind_texture(pWin->drawable.x, pWin->drawable.y,
                                          pixmap->drawable.width,
                                          pixmap->drawable.height, pixmap->devPrivate.ptr, 0);
    bool inBound = util_check_window_bounds(pWin, attr) &&
                   prop.window_type != _NET_WM_WINDOW_TYPE_DND;

    Widget widget = {
            .texture_id = id,
            .offset_x = pWin->drawable.x,
            .offset_y = pWin->drawable.y,
            .width = pWin->drawable.width,
            .height = pWin->drawable.height,
            .window = pWin->drawable.id,
            .pWin = pWin,
            .task_to = window,
            .inbounds = inBound,
            .has_alpha = (pWin->drawable.depth == 32)
    };

    // 动态扩容 widgets 数组，容量按 10 递增，避免固定 10 个元素导致的堆越界写
    if (!attr->widgets || attr->widget_size >= attr->widget_capacity) {
        size_t new_capacity = attr->widgets ? (size_t) (attr->widget_capacity + 10) : 10;
        Widget *new_widgets = (Widget *) realloc(attr->widgets, sizeof(Widget) * new_capacity);
        if (!new_widgets) {
            loge("widget realloc failed");
            // 清理已分配的纹理资源
            if (id) {
                glDeleteTextures(1, &id);
            }
            return;
        }
        attr->widgets = new_widgets;
        attr->widget_capacity = (int) new_capacity;
    }

    attr->widgets[attr->widget_size] = widget;
    attr->widget_size++;

    // 内嵌子窗口不经过 android_create_attr，之前完全不在登记表里；而菜单/下拉/提示
    // 绝大多数走这条路，所以必须单独记一份证据，否则诊断永远看不到它们。
    {
        WindowFacts facts;
        window_facts_capture(pWin, pWin, &facts);
        facts.actual_kind = inBound ? WF_ACTUAL_WIDGET : WF_ACTUAL_VIEW;
        window_facts_record(&facts);
    }

    if (!inBound) {
        android_create_view(widget, prop, window, inBound);
    }
}

void android_create_view(Widget widget, WindProperty aProperty, Window taskTo, bool inbound) {
    logd( "window:%lx wm_name:%s net_wm_name:%s inbound:%d",
        widget.window, aProperty.wm_name, aProperty.net_wm_name, inbound);
    JNIEnv *JavaEnv = GetJavaEnv();
    if (JavaEnv && JavaCmdEntryPointClass) {
        logd( "ready to create view");
        Window aWindow = aProperty.window;
        Window aTransient = aProperty.transient;
        Window aLeader = aProperty.leader;
        int aType = aProperty.window_type;
        jstring wm_name = NULL, net_wm_name = NULL, wm_class = NULL;
        if (util_is_valid_utf8(aProperty.net_wm_name)) {
            net_wm_name = (*JavaEnv)->NewStringUTF(JavaEnv, aProperty.net_wm_name);
        }
        if (util_is_valid_utf8(aProperty.wm_name)) {
            wm_name = (*JavaEnv)->NewStringUTF(JavaEnv, aProperty.wm_name);
        }
        if (util_is_valid_utf8(aProperty.wm_class)) {
            wm_class = (*JavaEnv)->NewStringUTF(JavaEnv, aProperty.wm_class);
        }
        int offsetX = widget.pWin->drawable.x;
        int offsetY = widget.pWin->drawable.y;
        int width = widget.pWin->drawable.width;
        int height = widget.pWin->drawable.height;
//        int index = widget.index;
        WindowPtr windowPtr = widget.pWin;
        Window window = widget.window;
        jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_startOrUpdateWindow,
                                               "startOrUpdateWindow",
                                               "(JJJILjava/lang/String;Ljava/lang/String;IIIIIJJJIILandroid/graphics/Bitmap;ZIZJZ)V");
        (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method,
                                         aWindow, aTransient, aLeader, aType, wm_class,
                                         net_wm_name == NULL ? wm_name : net_wm_name,
                                         offsetX, offsetY, width, height, 0,
                                         (long) windowPtr, (long) window, (long) taskTo,
                                         aProperty.support_wm_delete, aProperty.support_motif,
                                         aProperty.icon ? aProperty.icon : NULL, inbound, clientNum,
                                         false, aWindow, true);
        // 清理局部引用
        if (wm_name) (*JavaEnv)->DeleteLocalRef(JavaEnv, wm_name);
        if (net_wm_name) (*JavaEnv)->DeleteLocalRef(JavaEnv, net_wm_name);
        if (wm_class) (*JavaEnv)->DeleteLocalRef(JavaEnv, wm_class);

    }
}

void android_create_or_map_window(WindAttribute attribute, WindProperty prop, Window taskTo, bool inbound, bool create) {
    logd( "window:%x wm_name:%s net_wm_name:%s inbound:%d",
        attribute.window, prop.wm_name, prop.net_wm_name, inbound);
    JNIEnv *JavaEnv = GetJavaEnv();
    if (JavaEnv && JavaCmdEntryPointClass) {
        logd( "key_process ready to create window %x", attribute.window);
        Window aid = attribute.window;
        Window aTransient = prop.transient;
        Window aLeader = prop.leader;
        int aType = attribute.override_window_type ? attribute.override_window_type :prop.window_type;
        jstring wm_name = NULL, net_wm_name = NULL, wm_class = NULL;
        if (util_is_valid_utf8(prop.net_wm_name)) {
            net_wm_name = (*JavaEnv)->NewStringUTF(JavaEnv, prop.net_wm_name);
        }
        if (util_is_valid_utf8(prop.wm_name)) {
            wm_name = (*JavaEnv)->NewStringUTF(JavaEnv, prop.wm_name);
        }
        if (util_is_valid_utf8(prop.wm_class)) {
            wm_class = (*JavaEnv)->NewStringUTF(JavaEnv, prop.wm_class);
        }
        int offsetX = attribute.pWin->drawable.x;
        int offsetY = attribute.pWin->drawable.y;
        int width = attribute.pWin->drawable.width;
        int height = attribute.pWin->drawable.height;
        int index = attribute.index;
        WindowPtr windowPtr = attribute.pWin;
        /* isActivity 必须和 native 侧已经判好的宿主种类一致：它决定 Java 是启动一个
         * 独立 Activity 任务（有桌面窗口、进 dock、要 100~200ms 才画出来）还是挂一个
         * 浮层 View。以前这里写死 true，于是 android_frame 分支判成 VIEW 的窗口
         * （软件商店的 320x416 加载面板）在 Java 侧照样又开了一个任务：
         * winrole 日志里 actual=ACTIVITY_NODECOR 而 policy=OVERLAY/IN_PARENT，
         * 就是这条分裂。宿主随后被 unmap 收掉时又按 VIEW 走 destroy_view，
         * 任务没人收尾，于是"闪一下 + 留一个空任务"。
         * SYSTRAY 例外：宿主仍是 View，但 Java 侧要靠 isActivity=true 才能进
         * X_START_SYSTRAY 分支，不能按浮层处理。 */
        Bool isActivity = (attribute.android_component == ANDROID_COMPONENT_ACTIVITY)
                          || attribute.override_window_type == _WM_WINDOW_TYPE_SYSTRAY;
        jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_startOrUpdateWindow,
                                               "startOrUpdateWindow",
                                               "(JJJILjava/lang/String;Ljava/lang/String;IIIIIJJJIILandroid/graphics/Bitmap;ZIZJZ)V");
        (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method,
                                         (long) aid, (long) aTransient, (long) aLeader, aType,
                                         wm_class, net_wm_name == NULL ? wm_name : net_wm_name,
                                         offsetX, offsetY, width, height, index,
                                         (long) windowPtr, (long) aid, (long) taskTo,
                                         prop.support_wm_delete, prop.support_motif,
                                         prop.icon ? prop.icon : NULL, inbound, clientNum,
                                         isActivity, (long) attribute.child, create);
//        free(prop.net_wm_name);
//        free(prop.wm_class);
//        free(prop.wm_name);
    }
}

void android_configure_window(WindowPtr pWin, short x, short y, short w, short h) {
//    _surface_log_traversal_window(sfWraper);
//    WindAttribute *attr = _surface_find_window(sfWraper, pWin->drawable.id);
    logd( "rediret:%d pWin:%lx x:%d y:%d w:%d h:%d",
        pWin->overrideRedirect, pWin->drawable.id, x, y, w, h)
    // 普通窗口的几何由 WM 的 frame 负责（syncConfigureRequest 那条路）。
    // 这里不能用 window_is_popup_like() 做闸门：它是按"当前"属性判定的，
    // 而客户端映射之后可能改写/删除 WM_HINTS，判定结果就从中变成否，
    // 于是这个窗口再也拿不到几何更新（ToDesk 弹窗宽度 357->439 就是这样丢的）。
    // 改成看"它现在是不是真的被我们托管成浮层/widget"。
    WindAttribute *hosted_attr = _surface_find_window(sfWraper, pWin->drawable.id);
    Widget *hosted_widget = hosted_attr ? NULL : _surface_find_widget(sfWraper, pWin->drawable.id);
    if (!hosted_attr && !hosted_widget) {
        return;
    }
    // 渲染用的几何在 native 侧的 WindAttribute 里，这里必须同步更新；
    // 只通知 Java 的话，宿主 Surface 变成新尺寸了，纹理却还按旧尺寸画，
    // 露出的一圈就是黑的（ToDesk 二维码弹窗右边/下边那条黑带）。
    {
        WindAttribute *attr = hosted_attr;
        if (!attr) {
            // 内嵌 widget（transient 弹层）不登记在 window_attrs 里，只存在父窗口的
            // widgets[] 中。它的绘制几何（widget->width/height）和纹理都要跟着窗口
            // resize 更新，否则窗口 439x305 了还按创建时的 357 宽去画，右边一条黑。
            Widget *widget = _surface_find_widget(sfWraper, pWin->drawable.id);
            if (widget) {
                if (widget->width != w || widget->height != h
                    || widget->offset_x != x || widget->offset_y != y) {
                    logd("configure_window widget %x: (%.0f,%.0f %.0fx%.0f) -> (%d,%d %dx%d)",
                         pWin->drawable.id, widget->offset_x, widget->offset_y,
                         widget->width, widget->height, x, y, w, h);
                    widget->offset_x = (float) x;
                    widget->offset_y = (float) y;
                    widget->width = (float) w;
                    widget->height = (float) h;
                    widget->tex_w = 0;
                    widget->tex_h = 0;
                }
            } else {
                loge("configure_window: no attr/widget for %lx", pWin->drawable.id);
            }
        } else {
            if (attr->width != w || attr->height != h
                || attr->offset_x != x || attr->offset_y != y) {
                logd("configure_window geometry %x: (%d,%d %dx%d) -> (%d,%d %dx%d)",
                     pWin->drawable.id, attr->offset_x, attr->offset_y, attr->width, attr->height,
                     x, y, w, h);
                attr->offset_x = x;
                attr->offset_y = y;
                attr->width = w;
                attr->height = h;
                // 纹理尺寸也变了，强制重新上传一次整窗内容
                attr->dirty = 1;
                attr->tex_w = 0;
                attr->tex_h = 0;
            }
        }
    }
    /* 需要通知 Java 的只有两类：
       - 内嵌 widget（hosted_widget）：宿主 Activity 的 mFloatViews 里按 XID 找到浮层视图；
       - 独立浮层（hosted_attr 且 android_component == ANDROID_COMPONENT_VIEW）：
         SYSTIP / override-redirect / tray 这些窗口也登记在 window_attrs 里，但 Java 侧同样
         用 mFloatViews + X_CONFIGURE_WIDGET 更新它们的位置和尺寸。
       主窗口（ANDROID_COMPONENT_ACTIVITY）不在这里发：它的几何走 WM 的 frame →
       syncConfigureRequest → resizeTask，Java 侧 mFloatViews 里也没有这个 XID，
       发了也只是让所有 MainActivity 各收一份广播再扔掉。 */
    if (hosted_attr == NULL
        || hosted_attr->android_component == ANDROID_COMPONENT_VIEW)
    {
        JNIEnv *JavaEnv = GetJavaEnv();
        if (JavaEnv && JavaCmdEntryPointClass) {
            jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_configureWidget,
                                                   "configureWidget", "(JIIII)V");
            (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method,
                                             (long) pWin->drawable.id,
                                             x, y, w, h);
        }
    }
}

void android_destroy_activity(int index, WindowPtr pWin, Window window, int action, Bool wm_delete) {
    logd( "index:%d action:%d window:%lx clientNum:%d", index, action,
        window, clientNum);
    JNIEnv *JavaEnv = GetJavaEnv();
    if (JavaEnv && JavaCmdEntryPointClass) {
        jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_closeOrDestroyWindow,
                                                "closeOrDestroyWindow", "(IJJJIII)V");
        (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method, index,
                                         (long) pWin, 0L, (long) window, action, wm_delete,
                                         clientNum);
    }
}

void android_destroy_view(int index, WindowPtr pWin, Window task_to, Window window, int action) {
    logd( "index%d task_to:%p window:%lx", index, task_to, window);
    JNIEnv *JavaEnv = GetJavaEnv();
    if (JavaEnv && JavaCmdEntryPointClass) {
        jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_closeOrDestroyWindow,
                                                "closeOrDestroyWindow", "(IJJJIII)V");
        (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method, index,
                                         (long) pWin, (long) task_to, (long) window, action, 0,
                                         clientNum);
    }
}

void android_update_cursor(int w, int h, int xhot, int yhot, void *data) {
    JNIEnv *JavaEnv = GetJavaEnv();
    (*jniVM)->GetEnv(jniVM, (void **) &JavaEnv, JNI_VERSION_1_6);
    if (JavaEnv && JavaCmdEntryPointClass) {
        jobject cursor_icon = property_icon_convert_bitmap(data, w, h);
        jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_updateCursor,
                                               "updateCursor",
                                               "(Landroid/graphics/Bitmap;II)V");
        (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method, cursor_icon, xhot,
                                         yhot);
    }
}

static void *startServer(unused void *cookie) {
    lorieSetVM((JavaVM *) cookie);
    char *envp[] = {NULL};
    exit(dix_main(argc, (char **) argv, envp));
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
    JNIEnv *env;
    if ((*vm)->GetEnv(vm, (void **) &env, JNI_VERSION_1_6) != JNI_OK) {
        return JNI_ERR;
    }
    jniVM = vm;
    sfWraper = _surface_create_manager();
    return JNI_VERSION_1_6;
}

JNIEXPORT jboolean JNICALL
Java_com_fde_x11_Xserver_start(JNIEnv *env, unused jobject thiz, jobjectArray args, jboolean logEnable) {
//    JavaVM *vm = NULL;
    // execv's argv array is a bit incompatible with Java's String[], so we do some converting here...
    argc = (*env)->GetArrayLength(env, args) + 1; // Leading executable path
    argv = (char **) calloc(argc, sizeof(char *));
    LOG_ENABLE = logEnable;

    JNIEnv *JavaEnv = env;
    JavaCmdEntryPointClass = (*JavaEnv)->NewGlobalRef(JavaEnv, thiz);
    setenv("XKB_CONFIG_ROOT", "/data/data/com.fde.x11/files/xkb/", 1);

    argv[0] = (char *) "FDEX11";
    for (int i = 1; i < argc; i++) {
        jstring js = (jstring) ((*env)->GetObjectArrayElement(env, args, i - 1));
        const char *pjc = (*env)->GetStringUTFChars(env, js, JNI_FALSE);
        argv[i] = (char *) calloc(strlen(pjc) + 1,
                                  sizeof(char)); //Extra char for the terminating NULL
        strcpy((char *) argv[i], pjc);
        (*env)->ReleaseStringUTFChars(env, js, pjc);
    }

    {
        cpu_set_t mask;
        long num_cpus = sysconf(_SC_NPROCESSORS_ONLN);

        for (int i = num_cpus / 2; i < num_cpus; i++)
            CPU_SET(i, &mask);

        if (sched_setaffinity(0, sizeof(cpu_set_t), &mask) == -1)
            loge( "Failed to set process affinity: %s", strerror(errno));
    }

    if (getenv("TERMUX_X11_DEBUG") && !fork()) {
        // Printing logs of local logcat.
        char pid[32] = {0};
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        sprintf(pid, "%d", getppid());
        execlp("logcat", "logcat", "--pid", pid, NULL);
    }

    // adb sets TMPDIR to /data/local/tmp which is pretty useless.
//    if (!strcmp("/data/local/tmp", getenv("TMPDIR") ?: ""))
    unsetenv("TMPDIR");

    if (!getenv("TMPDIR")) {
        if (access("/tmp", F_OK) == 0)
            setenv("TMPDIR", "/tmp", 1);
        else if (access("/data/data/com.termux/files/usr/tmp", F_OK) == 0)
            setenv("TMPDIR", "/data/data/com.termux/files/usr/tmp", 1);
    }


    if (!getenv("TMPDIR")) {
        char *error = (char *) "$TMPDIR is not set. Normally it is pointing to /tmp of a container.";
        loge( "%s", error);
        dprintf(2, "%s\n", error);
        return JNI_FALSE;
    }

    {
        char *tmp = getenv("TMPDIR");
        char cwd[1024] = {0};

        if (!getcwd(cwd, sizeof(cwd)) || access(cwd, F_OK) != 0)
            chdir(tmp);
        asprintf(&xtrans_unix_path_x11, "%s/.X11-unix/X", tmp);
        asprintf(&xtrans_unix_dir_x11, "%s/.X11-unix/", tmp);

    }


    {
        const char *root_dir = dirname(getenv("TMPDIR"));
        const char *pathes[] = {
                "/etc/X11/fonts", "/usr/share/fonts/X11", "/share/fonts", NULL
        };
        for (int i = 0; pathes[i]; i++) {
            char current_path[1024] = {0};
            snprintf(current_path, sizeof(current_path), "%s%s", root_dir, pathes[i]);
            if (access(current_path, F_OK) == 0) {
                char default_font_path[4096] = {0};
                snprintf(default_font_path, sizeof(default_font_path),
                         "%s/misc,%s/TTF,%s/OTF,%s/Type1,%s/100dpi,%s/75dpi",
                         current_path, current_path, current_path, current_path, current_path,
                         current_path);
                defaultFontPath = strdup(default_font_path);
                break;
            }
        }
    }

    if (!getenv("XKB_CONFIG_ROOT")) {
        // chroot case
        const char *root_dir = dirname(getenv("TMPDIR"));
        char current_path[1024] = {0};
        snprintf(current_path, sizeof(current_path), "%s/usr/share/X11/xkb", root_dir);
        if (access(current_path, F_OK) == 0)
            setenv("XKB_CONFIG_ROOT", current_path, 1);
    }
    if (!getenv("XKB_CONFIG_ROOT")) {
        // proot case
        if (access("/usr/share/X11/xkb", F_OK) == 0)
            setenv("XKB_CONFIG_ROOT", "/usr/share/X11/xkb", 1);
            // Termux case
        else if (access("/data/data/com.termux/files/usr/share/X11/xkb", F_OK) == 0)
            setenv("XKB_CONFIG_ROOT", "/data/data/com.termux/files/usr/share/X11/xkb", 1);
    }

    if (!getenv("XKB_CONFIG_ROOT")) {
        char *error = (char *) "$XKB_CONFIG_ROOT is not set. Normally it is pointing to /usr/share/X11/xkb of a container.";
        loge( "%s", error);
        dprintf(2, "%s\n", error);
        return JNI_FALSE;
    }

    XkbBaseDirectory = getenv("XKB_CONFIG_ROOT");
    if (access(XkbBaseDirectory, F_OK) != 0) {
        loge( "%s is unaccessible: %s\n", XkbBaseDirectory, strerror(errno));
        printf("%s is unaccessible: %s\n", XkbBaseDirectory, strerror(errno));
        return JNI_FALSE;
    }

    char *xkb_root = getenv("XKB_CONFIG_ROOT");

    JavaVM *vm = NULL;
    pthread_t t = 0;
    if ((*env)->GetJavaVM(env, &vm) != JNI_OK) {
        loge( "GetJavaVM fail")
        return JNI_FALSE;
    }
    logd( "vm address is %p ", vm)
    if (vm == NULL) {
        loge( "VM isNULL")
    }
    logd( "t address is %p ", &t)
    if (pthread_create(&t, NULL, startServer, vm) != 0) {
        logd( "t address is %p ", &t)
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_fde_x11_Xserver_windowChanged(JNIEnv *env, unused jobject cls, jobject surface,
       jfloat offsetX, jfloat offsetY, jfloat width, jfloat height, jint index, jlong windowPtr, jlong window) {
    jobject sfc = surface ? (*env)->NewGlobalRef(env, surface) : NULL;
    logd( "windowChanged index:%d surface:%p x:%f y:%f w:%f h:%f", index, sfc, offsetX, offsetY, width, height);
    SurfaceRes *res = (SurfaceRes *) malloc(sizeof(SurfaceRes));
    res->id = (int) index;
    res->surface = sfc;
    res->offset_x = (int) offsetX;
    res->offset_y = (int) offsetY;
    res->width = (int) width;
    res->height = (int) height;
    res->pWin = (WindowPtr) windowPtr;
    res->window = window;
    if(res->width == -1 && res->height == -1){
        WindAttribute *attr =  _surface_find_window(sfWraper, res->window);
        if(attr){
            attr->discard = 1;
//            glDeleteTextures(1, &attr->texture_id);
//            renderer_release_window(GetJavaEnv(), attr->window);
//            _surface_delete_window(sfWraper, attr->window);
        }
        if (sfc) {
            (*env)->DeleteGlobalRef(env, sfc);
        }
        free(res);
        return;
    }
    QueueWorkProc(lorieChangeWindow, NULL, res);
}

/* 最近一次绝对指针位置：只服务日志（leave 时能看出"从哪挪到哪"），-1 表示还没收到过 */
static int lorie_last_pointer_x = -1;
static int lorie_last_pointer_y = -1;

/* 指针设备是否就绪。
 *
 * InitInput() 之前 lorieMouse / lorieMouseRelative 还是 NULL（BSS），而 Java 侧的
 * Xserver.sendMouseEvent 是 Binder 线程**直接**调进来的：装完包重启、桌面刚重连的
 * 头几秒里点一下就能命中。QueuePointerEvents(NULL, ...) 会一路走到
 * GetPointerEvents() 里读 pDev->enabled（= [NULL + 0x44]），xserver 进程直接
 * SIGSEGV —— 2026-11-13 18:59 那个 tombstone 就是它
 * （fault addr 0x44、GetPointerEvents+144、Java_..._sendMouseEvent+708）。
 *
 * 设备没就绪就把这次输入丢掉：这条链路本来就是"尽力送达"，而且设备都没有的时候
 * 根本还没有可以点的 X 窗口。注意这只防 NULL；Binder 线程和 X server 主线程
 * 并发改 InputEventList 的老问题还在，见 docs/window-host-handoff.md 第六节。 */
static inline bool loriePointerDeviceReady(void) {
    return lorieMouse != NULL && lorieMouseRelative != NULL;
}

/* 窗口在屏幕上的绝对矩形。
 * 注意：WindAttribute 的 offset_x/offset_y 是"内容相对 frame"的偏移（含标题栏高度），
 * 不是屏幕坐标；drawable.x/y 又只是相对父窗口。所以要沿着 parent 链累加到 root。 */
static void lorieWindowAbsRect(WindowPtr pWin, int *x, int *y, int *w, int *h) {
    WindowPtr p = pWin;
    int ax = 0, ay = 0;

    *w = pWin->drawable.width;
    *h = pWin->drawable.height;
    while (p != NULL) {
        ax += p->drawable.x;
        ay += p->drawable.y;
        if (p->parent == NULL || p->parent->parent == NULL) {
            break;              /* 已经到了 root 的直接子窗口 */
        }
        p = p->parent;
    }
    *x = ax;
    *y = ay;
}

/* 指针离开宿主窗口：把 X 指针挪到窗口外侧 2px，让 X server 自己算出 LeaveNotify。
 *
 * 为什么要这样：X 的指针是服务端状态，Enter/Leave、hover、tooltip、光标形状全依赖
 * "server 知道指针在哪"。Android 只在应用自己的窗口里给事件，指针移到别的窗口/桌面后
 * 应用就收不到了，X 的指针会停在最后位置，窗口一直"被 hover"。
 * 挪到窗口外是最接近原生 X 的补偿方式（相当于指针真的移出去了）。
 * 全屏窗口没有外侧点，直接放弃：那种情况下窗口被 Android UI 盖住，hover 状态不可见。 */
static void loriePointerLeaveWindow(Window window) {
    WindAttribute *attr;
    ValuatorMask mask;
    int sw, sh;
    int x0, y0, w, h;
    int px = -1, py = -1;

    if (window == None || !_surface_count_window(sfWraper, window)) {
        logd("pointerLeave window:%lx not hosted, ignore", window);
        return;
    }
    attr = _surface_find_window(sfWraper, window);
    if (!attr) {
        return;
    }

    sw = pScreenPtr->GetScreenPixmap(pScreenPtr)->drawable.width;
    sh = pScreenPtr->GetScreenPixmap(pScreenPtr)->drawable.height;
    if (attr->pWin == NULL) {
        logd("pointerLeave window:%lx no pWin, ignore", window);
        return;
    }
    lorieWindowAbsRect(attr->pWin, &x0, &y0, &w, &h);

    /* 从四条边里挑离当前指针最近、且落在屏幕内的外侧点：
     * 这样 Enter 会落到指针本来就要去的那个方向上的窗口，比较像真实移动。 */
    {
        int cx = (lorie_last_pointer_x >= 0) ? lorie_last_pointer_x : x0 + w / 2;
        int cy = (lorie_last_pointer_y >= 0) ? lorie_last_pointer_y : y0 + h / 2;
        int best = -1;
        int cand[4][2] = {
            {x0 - 2,     cy},            /* 左 */
            {x0 + w + 2, cy},            /* 右 */
            {cx,         y0 - 2},        /* 上 */
            {cx,         y0 + h + 2},    /* 下 */
        };
        for (int i = 0; i < 4; i++) {
            int qx = cand[i][0], qy = cand[i][1];
            int dx, dy, dist;
            if (qx < 0 || qy < 0 || qx >= sw || qy >= sh) {
                continue;               /* 出屏的候选点不要 */
            }
            dx = qx - cx;
            dy = qy - cy;
            /* 左右优先：距离相同时横向便宜一点（指针通常横向移动） */
            dist = dx * dx + dy * dy + ((i < 2) ? 0 : 64);
            if (best < 0 || dist < best) {
                best = dist;
                px = qx;
                py = qy;
            }
        }
    }

    if (px < 0 || py < 0) {
        logd("pointerLeave window:%lx covers screen (%d,%d %dx%d), skip",
             window, x0, y0, w, h);
        return;
    }
    if (px >= sw) px = sw - 1;
    if (py >= sh) py = sh - 1;

    if (!loriePointerDeviceReady()) {
        logd("pointerLeave window:%lx before InitInput, skip", window);
        return;
    }
    valuator_mask_zero(&mask);
    valuator_mask_set_double(&mask, 0, (double) px);
    valuator_mask_set_double(&mask, 1, (double) py);
    QueuePointerEvents(lorieMouse, MotionNotify, 0,
                       POINTER_ABSOLUTE | POINTER_SCREEN | POINTER_NORAW, &mask);
    logd("pointerLeave window:%lx (%d,%d %dx%d): (%d,%d) -> warp (%d,%d)",
         window, x0, y0, w, h, lorie_last_pointer_x, lorie_last_pointer_y, px, py);
}

/* 失焦时是否把 X 输入焦点放回 PointerRoot（客户端才会收到 FocusOut）。
 * 1 = 放回（默认）；0 = 不动焦点。
 * 如果出现"切窗口后点回去没反应 / 要点两次"这类现象，先把它改成 0 验证是不是焦点策略引起的。 */
#ifndef FDE_DROP_X_FOCUS
#define FDE_DROP_X_FOCUS 1
#endif

/* 宿主窗口失焦：X 焦点放回 PointerRoot，客户端才会收到 FocusOut
 * （否则插入符继续闪、模态对话框不收尾、incremental selection 不结束）。 */
static void lorieDropInputFocus(void) {
#if FDE_DROP_X_FOCUS
    int rc = SetInputFocus(serverClient, inputInfo.keyboard, PointerRoot, RevertToPointerRoot,
                           CurrentTime, TRUE);
    /* rc==Success 才算成功；focus 打印 1 表示 PointerRoot、0 表示 None */
    logd("focus lost -> SetInputFocus(PointerRoot) rc:%d focus:%lx", rc,
         (unsigned long) (intptr_t) inputInfo.keyboard->focus->win);
#else
    logd("focus lost -> skipped (FDE_DROP_X_FOCUS=0)");
#endif
}

void handleLorieEvents(int fd, maybe_unused int ready, maybe_unused void *data) {
    ValuatorMask mask;
    lorieEvent e = {0};
    valuator_mask_zero(&mask);

    if (ready & X_NOTIFY_ERROR) {
//        RemoveNotifyFd(fd);
        InputThreadUnregisterDev(fd);
        // 仅当仍是当前连接时才关闭，避免误关新建立的连接
        pthread_mutex_lock(&conn_fd_mutex);
        if (conn_fd == fd) {
            close(fd);
            conn_fd = -1;
        }
        pthread_mutex_unlock(&conn_fd_mutex);
        lorieEnableClipboardSync(FALSE);
        return;
    }
//    __android_log_print(ANDROID_LOG_ERROR, "native_android",
//                        "handleLorieEvents: %d ", fd);
    if (read(fd, &e, sizeof(e)) == sizeof(e)) {
        switch (e.type) {
            case EVENT_POINTER_LEAVE:
                loriePointerLeaveWindow((Window) e.pointerLeave.window);
                break;
            case EVENT_FOCUS_LOST:
                lorieDropInputFocus();
                break;
            case EVENT_SCREEN_SIZE:
                logd( "tx11-request", "window changed: %d %d",
                                    e.screenSize.width, e.screenSize.height);
                lorieConfigureNotify(e.screenSize.width, e.screenSize.height,
                                     e.screenSize.framerate);
                break;
            case EVENT_TOUCH: {
                double x, y;
                DDXTouchPointInfoPtr touch = TouchFindByDDXID(lorieTouch, e.touch.id, FALSE);
                // 这里原来每个触摸事件打一条 loge（不受 APP_LOG 门控）+ 一条
                // __android_log_print(ERROR)，120Hz 采样下是每秒 240 行 ERROR 日志，
                // 会直接拖慢触摸响应。降级为 logd。
                x = (float) e.touch.x * 0xFFFF /
                    (float) pScreenPtr->GetScreenPixmap(pScreenPtr)->drawable.width;
                y = (float) e.touch.y * 0xFFFF /
                    (float) pScreenPtr->GetScreenPixmap(pScreenPtr)->drawable.height;

                // Avoid duplicating events
                if (touch && touch->active) {
                    double oldx, oldy;
                    if (e.touch.type == XI_TouchUpdate &&
                        valuator_mask_fetch_double(touch->valuators, 0, &oldx) &&
                        valuator_mask_fetch_double(touch->valuators, 1, &oldy) &&
                        oldx == x && oldy == y)
                        break;
                }

                // Sometimes activity part does not send XI_TouchBegin and sends only XI_TouchUpdate.
                if (e.touch.type == XI_TouchUpdate && (!touch || !touch->active))
                    e.touch.type = XI_TouchBegin;

                if (e.touch.type == XI_TouchEnd && (!touch || !touch->active))
                    break;

                logd("touch event: %d %d %d %d",
                     e.touch.type, e.touch.id, e.touch.x, e.touch.y);
                valuator_mask_set_double(&mask, 0, x);
                valuator_mask_set_double(&mask, 1, y);
//                loge( "EVENT_TOUCH button %d x:%.0f y:%.0f", e.mouse.detail, e.mouse.x,
//                    e.mouse.y);
                QueueTouchEvents(lorieTouch, e.touch.type, e.touch.id, 0, &mask);
                break;
            }
            case EVENT_MOUSE: {
                int flags;
                logd( "EVENT_MOUSE button %d x:%.0f y:%.0f, down:%d", e.mouse.detail,
                    e.mouse.x,
                    e.mouse.y, e.mouse.down);
                switch (e.mouse.detail) {
                    case 0: // BUTTON_UNDEFINED
                        if (e.mouse.relative) {
                            valuator_mask_set_double(&mask, 0, (double) e.mouse.x);
                            valuator_mask_set_double(&mask, 1, (double) e.mouse.y);
                            QueuePointerEvents(lorieMouseRelative, MotionNotify, 0,
                                               POINTER_RELATIVE | POINTER_ACCELERATE, &mask);
                        } else {
                            flags = POINTER_ABSOLUTE | POINTER_SCREEN | POINTER_NORAW;
                            lorie_last_pointer_x = (int) e.mouse.x;
                            lorie_last_pointer_y = (int) e.mouse.y;
                            valuator_mask_set_double(&mask, 0, (double) e.mouse.x);
                            valuator_mask_set_double(&mask, 1, (double) e.mouse.y);
                            QueuePointerEvents(lorieMouse, MotionNotify, 0, flags, &mask);
                        }
                        break;
                    case 1: // BUTTON_LEFT
                    case 2: // BUTTON_MIDDLE
                    case 3: // BUTTON_RIGHT
                        QueuePointerEvents(e.mouse.relative ? lorieMouseRelative : lorieMouse,
                                           e.mouse.down ? ButtonPress : ButtonRelease,
                                           e.mouse.detail, 0, &mask);
                        break;
                    case 4: // BUTTON_SCROLL
                        if (e.mouse.x) {
                            valuator_mask_zero(&mask);
                            valuator_mask_set_double(&mask, 2, (double) e.mouse.x / 120);
                            QueuePointerEvents(lorieMouseRelative, MotionNotify, 0,
                                               POINTER_RELATIVE, &mask);
                        }
                        if (e.mouse.y) {
                            valuator_mask_zero(&mask);
                            valuator_mask_set_double(&mask, 3, (double) e.mouse.y / 120);
                            QueuePointerEvents(lorieMouseRelative, MotionNotify, 0,
                                               POINTER_RELATIVE, &mask);
                        }
                        break;
                }
                break;
            }
            case EVENT_KEY:
                QueueKeyboardEvents(lorieKeyboard, e.key.state ? KeyPress : KeyRelease, e.key.key);
                break;
            case EVENT_UNICODE: {
                int ks = ucs2keysym((long) e.unicode.code);
                __android_log_print(ANDROID_LOG_DEBUG, "LorieNative", "Trying to input keysym %d\n",
                                    ks);
                lorieKeysymKeyboardEvent(ks, TRUE);
                lorieKeysymKeyboardEvent(ks, FALSE);
                break;
            }
            case EVENT_CLIPBOARD_SYNC:
                lorieEnableClipboardSync(e.clipboardSync.enable);
                break;
            case EVENT_CLIPBOARD_TEXT:
//                updateClipText(e.cliptext.text);
                break;
        }
    }
}

int util_is_valid_utf8(const char *string) {
    if (!string)
        return 0;

    const unsigned char *bytes = (const unsigned char *) string;
    while (*bytes) {
        if ((bytes[0] == 0x99) ||
            (bytes[0] == 0xC0 || bytes[0] == 0xC1) ||
            (bytes[0] >= 0xF5))
            return 0;

        // More checks for UTF-8 validity
        if ((bytes[0] & 0x80) == 0x00) {
            // ASCII byte
            bytes += 1;
        } else if ((bytes[0] & 0xE0) == 0xC0) {
            // 2-byte sequence
            if ((bytes[1] & 0xC0) != 0x80)
                return 0;
            bytes += 2;
        } else if ((bytes[0] & 0xF0) == 0xE0) {
            // 3-byte sequence
            if ((bytes[1] & 0xC0) != 0x80 || (bytes[2] & 0xC0) != 0x80)
                return 0;
            bytes += 3;
        } else if ((bytes[0] & 0xF8) == 0xF0) {
            // 4-byte sequence
            if ((bytes[1] & 0xC0) != 0x80 || (bytes[2] & 0xC0) != 0x80 || (bytes[3] & 0xC0) != 0x80)
                return 0;
            bytes += 4;
        } else {
            return 0;
        }
    }
    return 1;
}

void lorieSendClipboardData(const char *data) {
    if (data && conn_fd != -1) {
        logd( "lorieSendClipboardData data:%s", data);
        write(conn_fd, data, strlen(data));
        JNIEnv *JavaEnv = GetJavaEnv();
        if (JavaEnv && JavaCmdEntryPointClass && util_is_valid_utf8(data)) {
            jstring cliptext = (*JavaEnv)->NewStringUTF(JavaEnv, data);
            jmethodID method = cache_static_method(JavaEnv, JavaCmdEntryPointClass, &m_updateXserverCliptext,
                                                   "updateXserverCliptext",
                                                   "(Ljava/lang/String;)V");
            (*JavaEnv)->CallStaticVoidMethod(JavaEnv, JavaCmdEntryPointClass, method, cliptext);
        }
    }
}

static Bool addFd(unused ClientPtr pClient, void *closure) {
//    SetNotifyFd((int) (int64_t) closure, handleLorieEvents, X_NOTIFY_READ, NULL);
    InputThreadRegisterDev((int) (int64_t) closure, handleLorieEvents, NULL);
    conn_fd = (int) (int64_t) closure;
    return TRUE;
}

JNIEXPORT jobject JNICALL
Java_com_fde_x11_Xserver_getXConnection(JNIEnv *env, unused jobject cls) {
    // 多个 Activity 可能并发 tryConnect，加锁避免创建多个 socketpair 覆盖 conn_fd
    pthread_mutex_lock(&conn_fd_mutex);
    if (conn_fd != -1) {
        pthread_mutex_unlock(&conn_fd_mutex);
        return NULL;
    }
    int client[2];
    jclass ParcelFileDescriptorClass = (*env)->FindClass(env,
                                                         "android/os/ParcelFileDescriptor");
    jmethodID adoptFd = cache_static_method(env, ParcelFileDescriptorClass, &m_pfdAdoptFd, "adoptFd",
                                            "(I)Landroid/os/ParcelFileDescriptor;");
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, client) != 0) {
        loge("getXConnection: socketpair failed: %s", strerror(errno));
        pthread_mutex_unlock(&conn_fd_mutex);
        return NULL;
    }
    fcntl(client[0], F_SETFL, fcntl(client[0], F_GETFL, 0) | O_NONBLOCK);
    // 先在锁内占用 conn_fd，输入线程注册排队到主线程执行
    conn_fd = client[1];
    pthread_mutex_unlock(&conn_fd_mutex);
    QueueWorkProc(addFd, NULL, (void *) (int64_t) client[1]);
    return (*env)->CallStaticObjectMethod(env, ParcelFileDescriptorClass, adoptFd, client[0]);
}

void *logcatThread(void *arg) {
    char buffer[4096];
    size_t len;
    while ((len = read((int) (int64_t) arg, buffer, 4096)) >= 0)
        write(2, buffer, len);
    close((int) (int64_t) arg);
    return NULL;
}

JNIEXPORT jobject JNICALL
Java_com_fde_x11_Xserver_getLogcatOutput(JNIEnv *env, unused jobject cls) {
    jclass ParcelFileDescriptorClass = (*env)->FindClass(env, "android/os/ParcelFileDescriptor");
    jmethodID adoptFd = cache_static_method(env, ParcelFileDescriptorClass, &m_pfdAdoptFd, "adoptFd",
                                            "(I)Landroid/os/ParcelFileDescriptor;");
    const char *debug = getenv("TERMUX_X11_DEBUG");
    if (debug && !strcmp(debug, "1")) {
        pthread_t t;
        int p[2];
        pipe(p);
        fchmod(p[1], 0777);
        pthread_create(&t, NULL, logcatThread, (void *) (uint64_t) p[0]);
        return (*env)->CallStaticObjectMethod(env, ParcelFileDescriptorClass, adoptFd, p[1]);
    }
    return NULL;
}

JNIEXPORT jboolean JNICALL
Java_com_fde_x11_Xserver_connected(__unused JNIEnv *env, __unused jclass clazz) {
    return conn_fd != -1;
}

static inline void checkConnection(JNIEnv *env) {
    int retval, b = 0;

    if (conn_fd == -1)
        return;

    if ((retval = recv(conn_fd, &b, 1, MSG_PEEK)) <= 0 && errno != EAGAIN) {
        logd( "recv %d %s", retval, strerror(errno));
        jclass cls = (*env)->FindClass(env, "com/fde/x11/Xserver");
        jmethodID method = !cls ? NULL : cache_static_method(env, cls, &m_requestConnection,
                                                             "requestConnection", "()V");
        if (method)
            (*env)->CallStaticVoidMethod(env, cls, method);

        close(conn_fd);
        conn_fd = -1;
    }
}

JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_connect(unused JNIEnv *env, unused jobject cls, jint fd) {
    conn_fd = fd;
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    checkConnection(env);
    logd( "XCB connection is successfull");
}

static char clipboard[1024 * 1024] = {0};

JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_sendWindowChange(unused JNIEnv *env, unused jobject cls, jint width, jint height, jint framerate) {
    if (conn_fd != -1) {
        lorieEvent e = {.screenSize = {.t = EVENT_SCREEN_SIZE, .width = width, .height = height, .framerate = framerate}};
        write(conn_fd, &e, sizeof(e));
        checkConnection(env);
    }
}

JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_sendMouseEvent(unused JNIEnv *env, unused jobject cls, jfloat x,jfloat y, jint which_button, jboolean button_down,jboolean relative, jint index) {
    if (conn_fd != -1) {
//        __android_log_print(ANDROID_LOG_ERROR, "native_android",
//                            "lorieview sendmouseevent: x:%.0f y:%.0f", x, y);
        logd( "lorieview sendmouseevent x:%.0f y:%.0f detail:%d down:%d", x, y, which_button,
            button_down);
        lorieEvent e = {.mouse = {.t = EVENT_MOUSE, .x = x, .y = y, .detail = which_button, .down = button_down, .relative = relative}};
        write(conn_fd, &e, sizeof(e));
        checkConnection(env);
    }
}

JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_sendTouchEvent(unused JNIEnv *env, unused jobject cls, jint action,jint id, jint x, jint y) {    if (conn_fd != -1 && action != -1) {
        lorieEvent e = {.touch = {.t = EVENT_TOUCH, .type = action, .id = id, .x = x, .y = y}};
        write(conn_fd, &e, sizeof(e));
        checkConnection(env);
    }
}

/* 指针离开宿主窗口（Activity 侧窗口边界 / 失焦 / 被别的 Android 窗口盖住时调用）。
 * 只是发一条事件给 X server 线程，真正的 leave 由 loriePointerLeaveWindow() 处理。 */
JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_notifyPointerLeave(unused JNIEnv *env, unused jobject cls, jlong window) {
    if (conn_fd != -1) {
        logd("lorieview notifyPointerLeave window:%lx", (unsigned long) window);
        lorieEvent e = {.pointerLeave = {.t = EVENT_POINTER_LEAVE, .window = (uint32_t) window}};
        write(conn_fd, &e, sizeof(e));
        checkConnection(env);
    }
}

/* 宿主窗口失焦：让 X 侧把焦点放回 PointerRoot（见 lorieDropInputFocus）。 */
JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_notifyFocusLost(unused JNIEnv *env, unused jobject cls) {
    if (conn_fd != -1) {
        logd("lorieview notifyFocusLost");
        lorieEvent e = {.focusLost = {.t = EVENT_FOCUS_LOST}};
        write(conn_fd, &e, sizeof(e));
        checkConnection(env);
    }
}

JNIEXPORT jboolean JNICALL
Java_com_fde_x11_LorieView_sendKeyEvent(unused JNIEnv *env, unused jobject cls, jint scan_code, jint key_code, jboolean key_down) {    if (conn_fd != -1) {
        int code = (scan_code) ?: android_to_linux_keycode[key_code];
        logd( "Sending key: %d (%d %d %d)", code + 8, scan_code, key_code, key_down);
        lorieEvent e = {.key = {.t = EVENT_KEY, .key = code + 8, .state = key_down}};
        write(conn_fd, &e, sizeof(e));
        checkConnection(env);
    }
    return true;
}

JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_sendTextEvent(JNIEnv *env, unused jobject thiz, jbyteArray text) {
    if (conn_fd != -1 && text) {
        jsize length = (*env)->GetArrayLength(env, text);
        jbyte *str = (*env)->GetByteArrayElements(env, text, JNI_FALSE);
        char *p = (char *) str;
        char *end = (char *) str + length;
        mbstate_t state = {0};
        logd( "Parsing text: %.*s", length, str);

        // 以数组长度作为边界，避免 JNI 数组没有 NUL 结尾时越界读取
        while (p < end && *p) {
            wchar_t wc;
            size_t remain = (size_t) (end - p);
            size_t max = remain > MB_CUR_MAX ? MB_CUR_MAX : remain;
            size_t len = mbrtowc(&wc, p, max, &state);

            if (len == (size_t) -1 || len == (size_t) -2) {
                loge( "Invalid UTF-8 sequence encountered");
                break;
            }

            if (len == 0)
                break;

            logd( "Sending unicode event: %lc (U+%X)", wc, wc);
            lorieEvent e = {.unicode = {.t = EVENT_UNICODE, .code = wc}};
            write(conn_fd, &e, sizeof(e));
            p += len;
            if (p - (char *) str >= length)
                break;
            usleep(30000);
        }

        (*env)->ReleaseByteArrayElements(env, text, str, JNI_ABORT);
        checkConnection(env);
    }
}

JNIEXPORT void JNICALL
Java_com_fde_x11_LorieView_sendUnicodeEvent(JNIEnv *env, unused jobject thiz, jint code) {
    if (conn_fd != -1) {
        logd( "Sending unicode event: %lc (U+%X)", code, code);
        lorieEvent e = {.unicode = {.t = EVENT_UNICODE, .code = code}};
        write(conn_fd, &e, sizeof(e));
        checkConnection(env);
    }
}

void abort(void) {
    _exit(134);
}

void exit(int code) {
    _exit(code);
}

#if 1

static Bool lorieTellFocusWindowProc(unused ClientPtr pClient, void *closure) {
    long window = (long) (intptr_t) closure;
    logd( "tellFocusWindow window:%lx", window);
    focusWindow = window;
    if (_surface_count_window(sfWraper, window)) {
        WindAttribute *attr = _surface_find_window(sfWraper, window);
        window_top_level++;
        window_top_level %= LEVEL_MAX;
        attr->level = window_top_level;
    }
    return TRUE;
}

static Bool lorieRemoveWindowProc(unused ClientPtr pClient, void *closure) {
    long window = (long) (intptr_t) closure;
    logd( "removeWindow window:%lx (unbind only)", window);
    // 仅解绑 Android Surface 与渲染资源，保留 SurfaceManager 中的窗口状态。
    // 真正销毁由 X 窗口 DestroyNotify(compDestroyWindow) 驱动，
    // 这样 Activity 因类型变化重启时可以重新绑定同一个 X 窗口。
    if (!renderer_release_window(GetJavaEnv(), window)) {
        logd("removeWindow: window:%lx not found, nothing to unbind", window);
    }
    return TRUE;
}

JNIEXPORT void JNICALL
Java_com_fde_x11_Xserver_tellFocusWindow(JNIEnv *env, jobject thiz, jlong window) {
    // SurfaceManager 及渲染资源只能在 X server 主线程访问，排队执行避免与渲染并发
    QueueWorkProc(lorieTellFocusWindowProc, NULL, (void *) (intptr_t) window);
}

JNIEXPORT void JNICALL
Java_com_fde_x11_Xserver_removeWindow(JNIEnv *env, jobject thiz, jlong window) {
    // 同 tellFocusWindow：由 Java/Binder 线程调用，必须转移到 X server 主线程
    QueueWorkProc(lorieRemoveWindowProc, NULL, (void *) (intptr_t) window);
}

JNIEXPORT void JNICALL
Java_com_fde_x11_Xserver_sendMouseEvent(JNIEnv *env, jobject thiz, jfloat x, jfloat y,jint which_button, jboolean button_down, jboolean relative, jint index) {
    /* 见 loriePointerDeviceReady()：设备还没建好就丢，别把 NULL 传进 GetPointerEvents */
    if (!loriePointerDeviceReady()) {
        static int dropped = 0;
        if (dropped++ < 5) {
            loge("sendMouseEvent before InitInput (mouse:%p relative:%p), drop x:%.0f y:%.0f detail:%d",
                 (void *) lorieMouse, (void *) lorieMouseRelative, x, y, which_button);
        }
        return;
    }
    if(which_button != 0){
        loge( "key_process x:%.0f y:%.0f detail:%d  down:%s relative:%d", x, y, which_button,
              button_down == 1 ? "true" : "false", relative);
    }
    lorieEvent e = {.mouse = {.t = EVENT_MOUSE, .x = x, .y = y, .detail = which_button, .down = button_down, .relative = relative}};
    ValuatorMask mask;
    valuator_mask_zero(&mask);
    int flags;
    switch (e.mouse.detail) {
        case 0: // BUTTON_UNDEFINED
            if (e.mouse.relative) {
                valuator_mask_set_double(&mask, 0, (double) e.mouse.x);
                valuator_mask_set_double(&mask, 1, (double) e.mouse.y);
                QueuePointerEvents(lorieMouseRelative, MotionNotify, 0,
                                   POINTER_RELATIVE | POINTER_ACCELERATE, &mask);
            } else {
                flags = POINTER_ABSOLUTE | POINTER_SCREEN | POINTER_NORAW;
                // 应用的实际输入走的就是这条 Binder 路径（不经过 handleLorieEvents），
                // 这里也要记，否则 leave 日志永远是 (-1,-1)。
                lorie_last_pointer_x = (int) e.mouse.x;
                lorie_last_pointer_y = (int) e.mouse.y;
                valuator_mask_set_double(&mask, 0, (double) e.mouse.x);
                valuator_mask_set_double(&mask, 1, (double) e.mouse.y);
                QueuePointerEvents(lorieMouse, MotionNotify, 0, flags, &mask);
            }
            break;
        case 1: // BUTTON_LEFT
        case 2: // BUTTON_MIDDLE
        case 3: // BUTTON_RIGHT
            if (!e.mouse.relative) {
                /* 绝对坐标的按键：先把指针挪到该坐标再派发按键。
                 * 否则按键事件不带位置，X 会按指针的"旧位置"分发点击——
                 * launcher 上点一下想关掉悬浮窗时，点会落到上一次的位置上。 */
                valuator_mask_zero(&mask);
                valuator_mask_set_double(&mask, 0, (double) e.mouse.x);
                valuator_mask_set_double(&mask, 1, (double) e.mouse.y);
                QueuePointerEvents(lorieMouse, MotionNotify, 0,
                                   POINTER_ABSOLUTE | POINTER_SCREEN | POINTER_NORAW, &mask);
                lorie_last_pointer_x = (int) e.mouse.x;
                lorie_last_pointer_y = (int) e.mouse.y;
            }
            QueuePointerEvents(e.mouse.relative ? lorieMouseRelative : lorieMouse,
                               e.mouse.down ? ButtonPress : ButtonRelease,
                               e.mouse.detail, 0, &mask);
            break;
        case 4: // BUTTON_SCROLL
            if (e.mouse.x) {
                valuator_mask_zero(&mask);
                valuator_mask_set_double(&mask, 2, (double) e.mouse.x / 120);
                QueuePointerEvents(lorieMouseRelative, MotionNotify, 0,
                                   POINTER_RELATIVE, &mask);
            }
            if (e.mouse.y) {
                valuator_mask_zero(&mask);
                valuator_mask_set_double(&mask, 3, (double) e.mouse.y / 120);
                QueuePointerEvents(lorieMouseRelative, MotionNotify, 0,
                                   POINTER_RELATIVE, &mask);
            }
            break;
        default:
            break;
    }

}

void property_cleanup(WindProperty *prop) {
    if (!prop) return;

    if (prop->net_wm_name) {
        free((char *) prop->net_wm_name);
        prop->net_wm_name = NULL;
    }
    if (prop->wm_name) {
        free((char *) prop->wm_name);
        prop->wm_name = NULL;
    }
    if (prop->wm_class) {
        free((char *) prop->wm_class);
        prop->wm_class = NULL;
    }
    // 重置其他字段
    prop->window = 0;
    prop->transient = 0;
    prop->leader = 0;
    prop->window_type = 0;
    prop->support_wm_delete = FALSE;
    prop->support_motif = FALSE;
    prop->icon = NULL;
    prop->pid = 0;
}

void property_win_copy(WindProperty *dest, const WindProperty *src) {
    if (!dest || !src) return;
    property_cleanup(dest);
    dest->window = src->window;
    dest->transient = src->transient;
    dest->leader = src->leader;
    dest->window_type = src->window_type;
    dest->support_wm_delete = src->support_wm_delete;
    dest->support_motif = src->support_motif;
    dest->icon = src->icon;  // 注意：jobject 可能需要特殊处理
    dest->pid = src->pid;
    if (src->net_wm_name) {
        dest->net_wm_name = strdup(src->net_wm_name);
    }
    if (src->wm_name) {
        dest->wm_name = strdup(src->wm_name);
    }
    if (src->wm_class) {
        dest->wm_class = strdup(src->wm_class);
    }
}

int property_lookup(PropertyPtr *result, WindowPtr pWin, Atom name)
{
    int rc = FALSE;
    PropertyPtr pProp;
    for (pProp = wUserProps(pWin); pProp; pProp = pProp->next)
    {
        logd( "检查属性: pProp=%p, propertyName=%s, 目标name=%s",
            pProp, NameForAtom(pProp->propertyName), NameForAtom(name));
        if (pProp->propertyName == name)
        {
            *result = pProp;
            rc = TRUE;
            break;
        }
    }
    return rc;
}

int property_lookup_string(PropertyPtr *result, WindowPtr pWin, char* name)
{
    int rc = FALSE;
    PropertyPtr pProp;
    for (pProp = wUserProps(pWin); pProp; pProp = pProp->next)
    {
        if (STRING_EQUAL(NameForAtom(pProp->propertyName), name))
        {
            *result = pProp;
            rc = TRUE;
            break;
        }
    }
    return rc;
}

void property_get(WindowPtr pWin, WindProperty *prop) {
    CHECK_WITH_PROP;
    PropertyPtr pProper = pWin->optional->userProps;
    unsigned char *propData;
    prop->window = pWin->drawable.id;
    bool overrideRedirect = pWin->overrideRedirect;
//    loge( "prop start================================>");
//    loge( "prop window:%lx realized:%d", pWin->drawable.id, pWin->realized);
//    loge( "prop window:%lx overrideRedirect:%d", pWin->drawable.id, overrideRedirect);
    while (pProper) {
        ATOM name = pProper->propertyName;
        propData = pProper->data;
//        loge( "GET property NAME:%s", NameForAtom(name))
        if (STRING_EQUAL(NameForAtom(name), WINDOW_TYPE)) {
            Atom *atoms = (Atom *) propData;
            for (int i = 0; i < pProper->size; i++) {
                char *type = NameForAtom(atoms[i]);
//                loge( "prop window:%lx type:%s atom:%d", pWin->drawable.id, type, atoms[i]);
                if (atoms[i] == _WM_WINDOW_TYPE_SYSTRAY) {
                    prop->window_type = _WM_WINDOW_TYPE_SYSTRAY;
                    break;
                }
                if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_NORMAL)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_NORMAL;
                    if (!overrideRedirect) {
                        break;
                    } else {
                        prop->window_type = _NET_WM_WINDOW_TYPE_MENU;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), "_NET_WM_WINDOW_TYPE_SPLASH")) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_SPLASH;
                    if (!overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), "_KDE_NET_WM_WINDOW_TYPE_OVERRIDE")) {
                    prop->support_motif = 1;
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_DIALOG)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_DIALOG;
                    if (!overrideRedirect) {
                        break;
                    } else {
                        prop->window_type = _NET_WM_WINDOW_TYPE_MENU;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_UTILITY)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_UTILITY;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_POPUP)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_POPUP_MENU;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_MENU)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_MENU;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_TOOLTIP)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_TOOLTIP;
                    if (overrideRedirect) {
                        break;
                    }
                } else if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_TYPE_COMBO)) {
                    prop->window_type = _NET_WM_WINDOW_TYPE_COMBO;
                    if (overrideRedirect) {
                        break;
                    }
                } else {
                    prop->window_type = atoms[i];
                }
//                loge( "get_window_property window:%lx type:%d", prop->window, prop->window_type)
            }
        } else if (STRING_EQUAL(NameForAtom(name), WINDWO_TRANSIENT_FOR)) {
            prop->transient = ((Window *) propData)[0];
            // loge( "prop window:%x transient:%x", pWin->drawable.id, prop->transient);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_CLIENT_LEADER)) {
            prop->leader = ((Window *) propData)[0];
//             loge( "prop window:%x leader:%x", pWin->drawable.id, prop->leader);
        } else if (STRING_EQUAL(NameForAtom(name), NET_WINDOW_NAME)) {
            char *name_copy = property_copy_data(propData, pProper->size);
            prop->net_wm_name = name_copy;
//             loge( "prop_window:%x net_wm_name:%s", pWin->drawable.id, prop->net_wm_name);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_CLASS)) {
            char *name_copy = property_copy_data(propData, pProper->size);
            prop->wm_class = name_copy;
//              loge( "prop_window:%x wm_class:%s", pWin->drawable.id, prop->wm_class);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_NAME)) {
            char *name_copy = property_copy_data(propData, pProper->size);
            prop->wm_name = name_copy;
//             loge( "prop_window:%x wm_name:%s", pWin->drawable.id, prop->wm_name);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_ICON)) {
            int *icon_data = (int *) propData;
            int width = *icon_data;
            int height = *(icon_data + 1);
            int *imageData = (int *) (icon_data + 2);
            prop->icon = property_icon_convert_bitmap(imageData, width, height);
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_PROTOCOLS)) {
            Atom *atoms = (Atom *) propData;
            for (int i = 0; i < pProper->size; i++) {
                if (STRING_EQUAL(NameForAtom(atoms[i]), WINDOW_DELETE_WINDOW)) {
                    prop->support_wm_delete = TRUE;
                }
                // loge( "prop window:%x protocol:%s", pWin->drawable.id, NameForAtom(atoms[i]));
            }
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_X11_PID)) {
            long pid = (propData[0]);
            prop->pid = *propData;
//            loge( "prop window:%x pid:%d size:%d format:%d pid:%ld",
//            pWin->drawable.id, prop->pid, pProper->size, pProper->format, pid);
            //TODO revert from steam
//        } else if(STRING_EQUAL(NameForAtom(name), "STEAM_GAME")) {
//            prop->window_type = _NET_WM_WINDOW_TYPE_NORMAL;
        } else if (STRING_EQUAL(NameForAtom(name), WINDOW_MOTIF_WM_HINTS)) {
//            unsigned long *data = ((unsigned long *) propData);
            prop->support_motif = property_get_motif_hints(name, (uint32_t *) pProper->data,
                                                           pProper->size,
                                                           pProper->format);
        }
        pProper = pProper->next;
    }
//    if(prop->window_type == 0){
//        prop->window_type = _NET_WM_WINDOW_TYPE_NORMAL;
//    }
    // loge( "prop end================================>");
}

char *property_copy_data(const char *propData, int size) {
    if (!propData || size <= 0) return NULL;

    char *atom_value = (char *) calloc(size + 1, sizeof(char));
    if (!atom_value) return NULL;

    strncpy(atom_value, propData, size);
    atom_value[size] = '\0';
    return atom_value;
}

int property_get_motif_hints(Atom name, uint32_t *data, unsigned long nitems, uint32_t format) {
    if (STRING_EQUAL(NameForAtom(name), WINDOW_MOTIF_WM_HINTS)) {
        if (nitems >= MWM_HINTS_ELEMENTS) {
            PropMwmHints hints;
            hints.flags = data[0];
            hints.functions = data[1];
            hints.decorations = data[2];
            logd( "- Flags: 0x%lx, Functions: 0x%lx, Decorations: 0x%lx\n",
                hints.flags, hints.functions, hints.decorations);
            if (hints.flags & MWM_HINTS_FUNCTIONS) {
                logd( "Functions hint present\n");
                if (hints.functions & MWM_FUNC_ALL) {
                    logd( "All functions enabled\n");
                }
                if (hints.functions & MWM_FUNC_RESIZE) {
                    logd( "Resize function enabled\n");
                }
                if (hints.functions & MWM_FUNC_MOVE) {
                    logd( "Move function enabled\n");
                }
                if (hints.functions & MWM_FUNC_MINIMIZE) {
                    logd( "Minimize function enabled\n");
                }
                if (hints.functions & MWM_FUNC_MAXIMIZE) {
                    logd( "Maxmize function enabled\n");
                }
                if (hints.functions & MWM_FUNC_CLOSE) {
                    logd( "Close function enabled\n");
                }
            }

            if (hints.flags & MWM_HINTS_DECORATIONS) {
                logd( "Decorations hint present\n");
                if (hints.decorations & MWM_DECOR_ALL) {
                    logd( "All decorations enabled\n");
                }
                if (hints.decorations & MWM_DECOR_BORDER) {
                    logd( "Border decoration enabled\n");
                }
                if (hints.decorations & MWM_DECOR_RESIZE) {
                    logd( "Resize decoration enabled\n");
                }
                if (hints.decorations & MWM_DECOR_TITLE) {
                    logd( "Title decoration enabled\n");
                }
                if (hints.decorations & MWM_DECOR_MENU) {
                    logd( "Menu decoration enabled\n");
                }
                if (hints.decorations & MWM_DECOR_MINIMIZE) {
                    logd( "Minimize decoration enabled\n");
                }
                if (hints.decorations & MWM_DECOR_MAXIMIZE) {
                    logd( "Maxmize decoration enabled\n");
                }
                if (
                        (hints.decorations & MWM_DECOR_ALL)
                        || (hints.decorations & MWM_DECOR_TITLE)
                        || (hints.decorations & MWM_DECOR_MENU)
                        || (hints.decorations & MWM_DECOR_MINIMIZE)
                        || (hints.decorations & MWM_DECOR_MAXIMIZE)
                        ) {
                    return 0;
                }
            }
        } else {
            logd( "Insufficient data for MOTIF_WM_HINTS: got %lu, need %ld\n",
                nitems, MWM_HINTS_ELEMENTS);
        }
    }
    return 1;
}

jobject property_icon_convert_bitmap(int *data, int width, int height) {
    if (!data || width <= 0 || height <= 0) {
        loge( "Invalid input parameters: data=%p, width=%d, height=%d", data, width, height);
        return NULL;
    }
//    logd( "CONVERT_ICON width:%d height:%d", width, height);
    JNIEnv *JavaEnv = GetJavaEnv();
    if (!JavaEnv) {
        loge( "Failed to get JavaEnv");
        return NULL;
    }
    jclass bitmapClass = (*JavaEnv)->FindClass(JavaEnv, "android/graphics/Bitmap");
    if (!bitmapClass) {
        loge( "Failed to find class android/graphics/Bitmap");
        return NULL;
    }
    jmethodID createBitmapMethod = cache_static_method(JavaEnv, bitmapClass, &m_bitmapCreateBitmap,
                                                       "createBitmap",
                                                       "(IILandroid/graphics/Bitmap$Config;)Landroid/graphics/Bitmap;");
    if (!createBitmapMethod) {
        loge( "Failed to get method ID for createBitmap");
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);
        return NULL;
    }
    jstring configName = (*JavaEnv)->NewStringUTF(JavaEnv, "ARGB_8888");
    jclass bitmapConfigClass = (*JavaEnv)->FindClass(JavaEnv, "android/graphics/Bitmap$Config");
    if (!bitmapConfigClass) {
        loge( "Failed to find class android/graphics/Bitmap$Config");
        (*JavaEnv)->DeleteLocalRef(JavaEnv, configName);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);
        return NULL;
    }

    jmethodID valueOfMethod = cache_static_method(JavaEnv, bitmapConfigClass, &m_bitmapConfigValueOf,
                                                  "valueOf",
                                                  "(Ljava/lang/String;)Landroid/graphics/Bitmap$Config;");
    if (!valueOfMethod) {
        loge( "Failed to get method ID for valueOf");
        (*JavaEnv)->DeleteLocalRef(JavaEnv, configName);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfigClass);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);
        return NULL;
    }

    jobject bitmapConfig = (*JavaEnv)->CallStaticObjectMethod(JavaEnv, bitmapConfigClass,
                                                              valueOfMethod, configName);
    if (!bitmapConfig) {
        loge( "Failed to create Bitmap$Config object");
        (*JavaEnv)->DeleteLocalRef(JavaEnv, configName);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfigClass);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);
        return NULL;
    }

    jobject bitmap = (*JavaEnv)->CallStaticObjectMethod(JavaEnv, bitmapClass, createBitmapMethod,
                                                        width, height, bitmapConfig);
    if (!bitmap) {
        loge( "Failed to create Bitmap object");
        (*JavaEnv)->DeleteLocalRef(JavaEnv, configName);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfigClass);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfig);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);
        return NULL;
    }

    void *bitmapPixels;
    if (AndroidBitmap_lockPixels(JavaEnv, bitmap, &bitmapPixels) < 0) {
        loge( "Failed to lock bitmap pixels");
        (*JavaEnv)->DeleteLocalRef(JavaEnv, configName);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfigClass);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfig);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmap);
        return NULL;
    }

    if (!bitmapPixels) {
        loge( "Bitmap pixels pointer is NULL");
        AndroidBitmap_unlockPixels(JavaEnv, bitmap);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, configName);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfigClass);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfig);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);
        (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmap);
        return NULL;
    }

    uint32_t *src = (uint32_t *) data;
    uint32_t *dst = (uint32_t *) bitmapPixels;
    for (unsigned long i = 0; i < (unsigned long) (width * height); i++) {
        uint32_t pixel = src[i];
        uint8_t alpha = (pixel >> 24) & 0xFF;
        uint8_t red = (pixel >> 16) & 0xFF;
        uint8_t green = (pixel >> 8) & 0xFF;
        uint8_t blue = pixel & 0xFF;
        dst[i] = (alpha << 24) | (blue << 16) | (green << 8) | red;  // ABGR
    }

    AndroidBitmap_unlockPixels(JavaEnv, bitmap);

    (*JavaEnv)->DeleteLocalRef(JavaEnv, configName);
    (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfigClass);
    (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapConfig);
    (*JavaEnv)->DeleteLocalRef(JavaEnv, bitmapClass);

    logd( " success width: %d, height: %d", width, height)
    return bitmap;
}
#endif




