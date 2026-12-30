#pragma clang diagnostic ignored "-Wunknown-pragmas"
#pragma ide diagnostic ignored "UnusedParameter"
#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
/*
 * FDE-X11 ASurfaceControl renderer.
 *
 * Every X window is hosted in its own Android SurfaceView.  Instead of keeping a
 * per-window EGLSurface and sharing one EGLContext across all of them (which
 * made one broken surface poison every other window), each window gets a child
 * ASurfaceControl parented to its SurfaceView's layer.  The X server keeps
 * drawing into normal software window pixmaps; this file copies those pixmaps
 * into per-window AHardwareBuffers and hands them to SurfaceFlinger through
 * ASurfaceTransaction.  DRI3/Present dmabufs are imported into an offscreen
 * EGL texture (honouring the negotiated DRM format modifier) and blitted by
 * the GPU into another normal AHardwareBuffer, which is then submitted on a
 * child ASurfaceControl.  SurfaceFlinger never receives an imported/synthetic
 * gralloc handle, which avoids RenderEngine texture-creation failures.
 *
 * SurfaceFlinger owns composition and buffer lifetime.  A dead Android surface
 * can only affect its own Output object.
 */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <dlfcn.h>
#include <pthread.h>
#include <math.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <android/log.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <drm_fourcc.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#ifdef __aarch64__
#include <arm_neon.h>
#endif
#include <pixmapstr.h>
#include <windowstr.h>
#include <scrnintstr.h>
#include <dix.h>
#include <dixaccess.h>
#include "android.h"
#include "renderer.h"
#include "os.h"
#include <globals.h>
#include "c_interface.h"
#include "native_log.h"

extern ScreenPtr pScreenPtr;
struct SurfaceManagerWrapper *sfWraper = NULL;

/* ------------------------------------------------------------------------- */
/* Minimal C declarations for the C++-only parts of <android/surface_control.h>.
 * The header uses C++ references for ARect and default arguments, so it cannot
 * be included from a C translation unit.  The exported symbols are extern "C";
 * references are passed as pointers in the platform ABI. */
typedef struct ASurfaceControl ASurfaceControl;
typedef struct ASurfaceTransaction ASurfaceTransaction;
typedef struct {
    int32_t left, top, right, bottom;
} LorieARect;

enum {
    LORIE_ASURFACE_HIDE = 0,
    LORIE_ASURFACE_SHOW = 1,
};
enum {
    LORIE_ASURFACE_TRANSPARENCY_TRANSPARENT = 0,
    LORIE_ASURFACE_TRANSPARENCY_TRANSLUCENT = 1,
    LORIE_ASURFACE_TRANSPARENCY_OPAQUE = 2,
};

extern ASurfaceControl *ASurfaceControl_createFromWindow(ANativeWindow *parent, const char *debug_name);
extern ASurfaceControl *ASurfaceControl_create(ASurfaceControl *parent, const char *debug_name);
extern void ASurfaceControl_release(ASurfaceControl *surface_control);
extern ASurfaceTransaction *ASurfaceTransaction_create(void);
extern void ASurfaceTransaction_delete(ASurfaceTransaction *transaction);
extern void ASurfaceTransaction_apply(ASurfaceTransaction *transaction);
extern void ASurfaceTransaction_reparent(ASurfaceTransaction *transaction, ASurfaceControl *surface_control,
                                         ASurfaceControl *new_parent);
extern void ASurfaceTransaction_setVisibility(ASurfaceTransaction *transaction, ASurfaceControl *surface_control, int8_t visibility);
extern void ASurfaceTransaction_setZOrder(ASurfaceTransaction *transaction, ASurfaceControl *surface_control, int32_t z_order);
extern void ASurfaceTransaction_setBuffer(ASurfaceTransaction *transaction, ASurfaceControl *surface_control,
                                          AHardwareBuffer *buffer, int acquire_fence_fd);
extern void ASurfaceTransaction_setGeometry(ASurfaceTransaction *transaction, ASurfaceControl *surface_control,
                                            const LorieARect *source, const LorieARect *destination,
                                            int32_t transform);
extern void ASurfaceTransaction_setBufferTransparency(ASurfaceTransaction *transaction,
                                                      ASurfaceControl *surface_control, int8_t transparency);

typedef void (*LorieBufferReleaseFunc)(void *context, int release_fence_fd);
typedef void (*LorieSetBufferWithReleaseFunc)(ASurfaceTransaction *transaction,
                                              ASurfaceControl *surface_control,
                                              AHardwareBuffer *buffer, int acquire_fence_fd,
                                              void *context, LorieBufferReleaseFunc on_release);
static LorieSetBufferWithReleaseFunc g_set_buffer_with_release = NULL;
static int g_android_symbols_loaded = 0;

/* ------------------------------------------------------------------------- */
/* Output: one Android layer tree per hosted X window / widget. */
typedef struct Output Output;
typedef struct {
    Output *out;
    int slot;
    uint64_t generation;
} BufferReleaseCtx;

typedef struct {
    AHardwareBuffer *buf;
    int w, h;
    uint32_t stride;
    int in_use;
    int release_fd;
    /* Cached EGL objects for these AHB slots (DRI slots 2/3).  Recreating the
     * EGLImage / texture / FBO every frame was the dominant cost of the DRI
     * path (~17 DRM ioctls per frame on FTG340) and blocked the X server main
     * thread.  X server main thread only. */
    EGLImageKHR dst_img;
    GLuint dst_tex;
    GLuint dst_fbo;
} OutputBuffer;

static void output_buffer_reset_gpu(OutputBuffer *ob);

struct Output {
    Window window;
    Window parent;
    int is_widget;
    int inbounds;
    int root_sc;            /* sc was created from the SurfaceView surface */
    ASurfaceControl *sc;    /* window layer, or child layer for inbounds widgets */
    ASurfaceControl *dri_sc;/* DRI3/Present child layer */
    ANativeWindow *parent_anw; /* ref held while sc is parented to this SurfaceView */
    int width, height;      /* SurfaceView size for root sc */
    int base_w, base_h;     /* dimensions of the base buffer (parent local coords) */
    OutputBuffer bufs[4];   /* 0/1: base software, 2/3: DRI CPU-copy fallback */
    int next_slot[2];
    int base_dirty;
    int dri_dirty;
    int dri_present;
    uint64_t generation;
    pthread_mutex_t lock;
    int refs;
    struct Output *next;
};

static Output *g_outputs = NULL;
static int g_redrawing = 0;

static void *xcalloc(size_t n, size_t s) {
    return calloc(n, s);
}

static int load_android_symbols(void) {
    if (g_android_symbols_loaded)
        return 1;
    g_android_symbols_loaded = 1;

    void *libandroid = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (!libandroid)
        libandroid = RTLD_DEFAULT;
    g_set_buffer_with_release =
            (LorieSetBufferWithReleaseFunc)dlsym(libandroid, "ASurfaceTransaction_setBufferWithRelease");
    if (!g_set_buffer_with_release)
        g_set_buffer_with_release =
                (LorieSetBufferWithReleaseFunc)dlsym(RTLD_DEFAULT, "ASurfaceTransaction_setBufferWithRelease");
    logd("ASurfaceTransaction_setBufferWithRelease=%p", g_set_buffer_with_release);
    return 1;
}

static Output *output_find(Window window) {
    for (Output *o = g_outputs; o; o = o->next) {
        if (o->window == window)
            return o;
    }
    return NULL;
}

static Output *output_get(Window window) {
    Output *o = output_find(window);
    if (o)
        return o;
    o = (Output *)xcalloc(1, sizeof(Output));
    if (!o)
        return NULL;
    o->window = window;
    o->refs = 1; /* list reference */
    o->generation = 1;
    for (int i = 0; i < 4; i++)
        o->bufs[i].release_fd = -1;
    pthread_mutex_init(&o->lock, NULL);
    o->next = g_outputs;
    g_outputs = o;
    return o;
}

static void output_ref(Output *o) {
    if (!o)
        return;
    pthread_mutex_lock(&o->lock);
    o->refs++;
    pthread_mutex_unlock(&o->lock);
}

static void output_unref(Output *o) {
    if (!o)
        return;
    int dead = 0;
    pthread_mutex_lock(&o->lock);
    o->refs--;
    if (o->refs <= 0)
        dead = 1;
    pthread_mutex_unlock(&o->lock);
    if (dead) {
        pthread_mutex_destroy(&o->lock);
        free(o);
    }
}

static void output_reset_pending_locked(Output *o) {
    for (int i = 0; i < 4; i++) {
        if (o->bufs[i].release_fd >= 0) {
            close(o->bufs[i].release_fd);
            o->bufs[i].release_fd = -1;
        }
        o->bufs[i].in_use = 0;
    }
}

/* Drop one of our child SurfaceControl layers from SurfaceFlinger.
 *
 * ASurfaceControl_release() only drops the client reference. SurfaceFlinger
 * marks the handle dead but keeps the layer in its hierarchy (and in the GPU
 * CLIENT composition list) while its parent is still alive: a RequestedLayerState
 * is only removed when !handleAlive && parentId == UNASSIGNED_LAYER_ID.
 * Our fde-window/fde-dri layers are children of the long-lived SurfaceView
 * layer, so releasing them directly leaked one full-screen dead layer per
 * bind/unbind. Detach to a null parent first (null-parent SurfaceControls do
 * not appear on display), then release the handle so SurfaceFlinger can
 * destroy the layer on the next transaction. */
static void destroy_surface_control(ASurfaceControl **psc) {
    if (!psc || !*psc)
        return;
    ASurfaceControl *sc = *psc;
    *psc = NULL;
    ASurfaceTransaction *tx = ASurfaceTransaction_create();
    if (tx) {
        ASurfaceTransaction_reparent(tx, sc, NULL);
        ASurfaceTransaction_apply(tx);
        ASurfaceTransaction_delete(tx);
    }
    ASurfaceControl_release(sc);
}

static void output_reset_resources(Output *o) {
    if (!o)
        return;
    pthread_mutex_lock(&o->lock);
    o->generation++;
    output_reset_pending_locked(o);
    AHardwareBuffer *oldbufs[4];
    for (int i = 0; i < 4; i++) {
        oldbufs[i] = o->bufs[i].buf;
        o->bufs[i].buf = NULL;
        o->bufs[i].w = o->bufs[i].h = 0;
        o->bufs[i].stride = 0;
    }
    pthread_mutex_unlock(&o->lock);
    for (int i = 0; i < 4; i++) {
        output_buffer_reset_gpu(&o->bufs[i]);
        if (oldbufs[i])
            AHardwareBuffer_release(oldbufs[i]);
    }
    destroy_surface_control(&o->dri_sc);
    destroy_surface_control(&o->sc);
    if (o->parent_anw) {
        ANativeWindow_release(o->parent_anw);
        o->parent_anw = NULL;
    }
    o->root_sc = 0;
    o->dri_present = 0;
    o->base_dirty = 0;
    o->dri_dirty = 0;
    o->base_w = 0;
    o->base_h = 0;
}

/* Releasing a parent sc implicitly invalidates any inbounds child layers. */
static void output_reset_children(Window parent_window) {
    for (Output *o = g_outputs; o; o = o->next) {
        if (o->is_widget && o->inbounds && o->parent == parent_window && o->sc) {
            pthread_mutex_lock(&o->lock);
            o->generation++;
            output_reset_pending_locked(o);
            pthread_mutex_unlock(&o->lock);
            destroy_surface_control(&o->dri_sc);
            destroy_surface_control(&o->sc);
            if (o->parent_anw) {
                ANativeWindow_release(o->parent_anw);
                o->parent_anw = NULL;
            }
            o->base_dirty = 0;
            o->base_w = 0;
            o->base_h = 0;
        }
    }
}

static void output_remove(Window window) {
    Output **pp = &g_outputs;
    while (*pp) {
        Output *o = *pp;
        if (o->window == window) {
            *pp = o->next;
            output_reset_resources(o);
            output_unref(o);
            return;
        }
        pp = &o->next;
    }
}

static void output_remove_children(Window parent_window) {
    Output **pp = &g_outputs;
    while (*pp) {
        Output *o = *pp;
        if (o->parent == parent_window && o->window != parent_window) {
            *pp = o->next;
            output_reset_resources(o);
            output_unref(o);
            continue;
        }
        pp = &o->next;
    }
}

static int output_acquire_slot(Output *o, int kind, int *release_fd) {
    int slot = -1;
    *release_fd = -1;
    if (kind < 0 || kind > 1)
        return -1;
    int base = kind * 2;
    pthread_mutex_lock(&o->lock);
    for (int k = 0; k < 2; k++) {
        int idx = base + ((o->next_slot[kind] + k) % 2);
        if (!o->bufs[idx].in_use) {
            o->bufs[idx].in_use = 1;
            o->next_slot[kind] = (o->next_slot[kind] + k + 1) % 2;
            *release_fd = o->bufs[idx].release_fd;
            o->bufs[idx].release_fd = -1;
            slot = idx;
            break;
        }
    }
    pthread_mutex_unlock(&o->lock);
    return slot;
}

static void output_release_slot_no_cb(Output *o, int slot, uint64_t generation) {
    if (!o || slot < 0)
        return;
    pthread_mutex_lock(&o->lock);
    if (o->generation == generation && slot < 4)
        o->bufs[slot].in_use = 0;
    pthread_mutex_unlock(&o->lock);
}

static void output_buffer_release_cb(void *context, int release_fence_fd) {
    BufferReleaseCtx *ctx = (BufferReleaseCtx *)context;
    Output *o = ctx ? ctx->out : NULL;
    if (o) {
        pthread_mutex_lock(&o->lock);
        if (o->generation == ctx->generation) {
            int slot = ctx->slot;
            if (slot >= 0 && slot < 4) {
                o->bufs[slot].in_use = 0;
                if (o->bufs[slot].release_fd >= 0)
                    close(o->bufs[slot].release_fd);
                o->bufs[slot].release_fd = release_fence_fd;
                release_fence_fd = -1;
            }
        }
        pthread_mutex_unlock(&o->lock);
    }
    if (release_fence_fd >= 0)
        close(release_fence_fd);
    if (o)
        output_unref(o);
    free(ctx);
}

static AHardwareBuffer *output_alloc_ahb(Output *o, int slot, int w, int h, uint32_t *stride_out) {
    if (w <= 0 || h <= 0 || slot < 0 || slot >= 4)
        return NULL;
    OutputBuffer *ob = &o->bufs[slot];
    if (ob->buf && ob->w == w && ob->h == h) {
        if (stride_out)
            *stride_out = ob->stride;
        return ob->buf;
    }
    if (ob->buf) {
        output_buffer_reset_gpu(ob);
        AHardwareBuffer_release(ob->buf);
        ob->buf = NULL;
        ob->w = ob->h = 0;
        ob->stride = 0;
    }
    AHardwareBuffer_Desc d;
    memset(&d, 0, sizeof(d));
    d.width = (uint32_t)w;
    d.height = (uint32_t)h;
    d.layers = 1;
    d.format = AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM;
    d.usage = (slot >= 2)
            ? (FDE_AHB_USAGE | AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER)
            : FDE_AHB_USAGE;
    AHardwareBuffer *b = NULL;
    int rc = AHardwareBuffer_allocate(&d, &b);
    if (rc != 0 || !b) {
        loge("renderer: AHardwareBuffer_allocate %dx%d failed rc=%d", w, h, rc);
        return NULL;
    }
    AHardwareBuffer_Desc out;
    memset(&out, 0, sizeof(out));
    AHardwareBuffer_describe(b, &out);
    ob->buf = b;
    ob->w = w;
    ob->h = h;
    ob->stride = out.stride * 4;
    if (stride_out)
        *stride_out = ob->stride;
    return b;
}

static void wait_release_fd(int fd) {
    if (fd < 0)
        return;
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    int rc = poll(&pfd, 1, 50);
    if (rc <= 0)
        logw("renderer: release fence wait rc=%d", rc);
    close(fd);
}

static int submit_buffer(Output *o, ASurfaceControl *sc, AHardwareBuffer *buf,
                         int src_w, int src_h, int dst_x, int dst_y, int dst_w, int dst_h,
                         int z_order, int transparency, int acquire_fence_fd, int slot) {
    uint64_t gen = 0;
    if (slot >= 0 && o) {
        pthread_mutex_lock(&o->lock);
        gen = o->generation;
        pthread_mutex_unlock(&o->lock);
    }
    if (!sc || !buf || dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0) {
        if (acquire_fence_fd >= 0)
            close(acquire_fence_fd);
        if (slot >= 0 && o)
            output_release_slot_no_cb(o, slot, gen);
        return 0;
    }
    ASurfaceTransaction *tx = ASurfaceTransaction_create();
    if (!tx) {
        loge("renderer: ASurfaceTransaction_create failed");
        if (acquire_fence_fd >= 0)
            close(acquire_fence_fd);
        if (slot >= 0 && o)
            output_release_slot_no_cb(o, slot, gen);
        return 0;
    }
    LorieARect src = {0, 0, src_w, src_h};
    LorieARect dst = {dst_x, dst_y, dst_x + dst_w, dst_y + dst_h};
    ASurfaceTransaction_setGeometry(tx, sc, &src, &dst, 0);
    ASurfaceTransaction_setVisibility(tx, sc, LORIE_ASURFACE_SHOW);
    ASurfaceTransaction_setBufferTransparency(tx, sc, (int8_t)transparency);
    if (z_order != INT32_MIN)
        ASurfaceTransaction_setZOrder(tx, sc, z_order);

    if (slot >= 0 && o) {
        if (g_set_buffer_with_release) {
            BufferReleaseCtx *ctx = (BufferReleaseCtx *)xcalloc(1, sizeof(BufferReleaseCtx));
            if (!ctx) {
                ASurfaceTransaction_delete(tx);
                if (acquire_fence_fd >= 0)
                    close(acquire_fence_fd);
                output_release_slot_no_cb(o, slot, gen);
                return 0;
            }
            ctx->out = o;
            ctx->slot = slot;
            ctx->generation = gen;
            output_ref(o);
            /* The framework takes ownership of acquire_fence_fd (closes it). */
            g_set_buffer_with_release(tx, sc, buf, acquire_fence_fd, ctx, output_buffer_release_cb);
            acquire_fence_fd = -1;
        } else {
            ASurfaceTransaction_setBuffer(tx, sc, buf, acquire_fence_fd);
            acquire_fence_fd = -1;
        }
    } else {
        ASurfaceTransaction_setBuffer(tx, sc, buf, acquire_fence_fd);
        acquire_fence_fd = -1;
    }
    ASurfaceTransaction_apply(tx);
    ASurfaceTransaction_delete(tx);
    if (acquire_fence_fd >= 0)
        close(acquire_fence_fd);
    if (slot >= 0 && o && !g_set_buffer_with_release)
        output_release_slot_no_cb(o, slot, gen);
    return 1;
}

/* ------------------------------------------------------------------------- */
/* Pixel copy helpers. */

static void copy_pixels(void *dst, uint32_t dst_stride, const uint8_t *src, uint32_t src_stride,
                        int w, int h, int force_opaque) {
    if (!dst || !src || w <= 0 || h <= 0)
        return;
    size_t row = (size_t)w * 4;
    if (src_stride < row)
        src_stride = (uint32_t)row;
    if (dst_stride < row)
        dst_stride = (uint32_t)row;
    for (int y = 0; y < h; y++) {
        const uint8_t *srow = src + (size_t)y * src_stride;
        uint8_t *drow = (uint8_t *)dst + (size_t)y * dst_stride;
        if (!force_opaque) {
            memcpy(drow, srow, row);
        } else {
#ifdef __aarch64__
            const uint32_t *s = (const uint32_t *)srow;
            uint32_t *d = (uint32_t *)drow;
            int n = w;
            uint32x4_t alpha = vdupq_n_u32(0xFF000000u);
            while (n >= 4) {
                vst1q_u32(d, vorrq_u32(vld1q_u32(s), alpha));
                s += 4;
                d += 4;
                n -= 4;
            }
            while (n-- > 0)
                *d++ = *s++ | 0xFF000000u;
#else
            const uint32_t *s = (const uint32_t *)srow;
            uint32_t *d = (uint32_t *)drow;
            for (int x = 0; x < w; x++)
                d[x] = s[x] | 0xFF000000u;
#endif
        }
    }
}

static AHardwareBuffer *g_black_ahb = NULL;

static AHardwareBuffer *get_black_ahb(void) {
    if (g_black_ahb)
        return g_black_ahb;
    AHardwareBuffer_Desc d;
    memset(&d, 0, sizeof(d));
    d.width = 1;
    d.height = 1;
    d.layers = 1;
    d.format = AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM;
    d.usage = FDE_AHB_USAGE;
    AHardwareBuffer *b = NULL;
    if (AHardwareBuffer_allocate(&d, &b) != 0 || !b)
        return NULL;
    void *p = NULL;
    if (AHardwareBuffer_lock(b, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, NULL, &p) == 0 && p) {
        *(uint32_t *)p = 0xFF000000u;
        AHardwareBuffer_unlock(b, NULL);
    }
    g_black_ahb = b;
    return b;
}

/* Submit an X pixmap to sc, either by exporting the pixmap's AHB directly
 * (DRI3 export path) or by copying into a double-buffered AHB. */
static int submit_pixmap(Output *out, ASurfaceControl *sc, PixmapPtr pix,
                         int dst_x, int dst_y, int dst_w, int dst_h,
                         int z_order, int allow_direct, int force_alpha_mode) {
    if (!out || !sc || !pix)
        return 0;
    int pw = (int)pix->drawable.width;
    int ph = (int)pix->drawable.height;
    if (pw <= 0 || ph <= 0)
        return 0;
    int depth = (int)pix->drawable.depth;
    int translucent = (depth == 32) || force_alpha_mode;
    int transparency = translucent ? LORIE_ASURFACE_TRANSPARENCY_TRANSLUCENT
                                   : LORIE_ASURFACE_TRANSPARENCY_OPAQUE;
    if (allow_direct) {
        AHardwareBuffer *export_ahb = lorie_export_pixmap_get_ahb(pix);
        if (export_ahb) {
            AHardwareBuffer_Desc desc;
            memset(&desc, 0, sizeof(desc));
            AHardwareBuffer_describe(export_ahb, &desc);
            if (desc.width > 0 && desc.height > 0) {
                return submit_buffer(out, sc, export_ahb, (int)desc.width, (int)desc.height,
                                     dst_x, dst_y, dst_w, dst_h, z_order, transparency, -1, -1);
            }
        }
    }
    const uint8_t *src = (const uint8_t *)pix->devPrivate.ptr;
    uint32_t src_stride = (uint32_t)pix->devKind;
    if (!src)
        return 0;

    int release_fd = -1;
    int slot = output_acquire_slot(out, 0, &release_fd);
    if (slot < 0)
        return 0; /* both buffers still in flight; keep dirty and retry */
    wait_release_fd(release_fd);

    uint32_t dst_stride = 0;
    AHardwareBuffer *buf = output_alloc_ahb(out, slot, pw, ph, &dst_stride);
    if (!buf) {
        output_release_slot_no_cb(out, slot, out->generation);
        return 0;
    }
    void *mapped = NULL;
    int rc = AHardwareBuffer_lock(buf, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN, -1, NULL, &mapped);
    if (rc != 0 || !mapped) {
        loge("renderer: AHardwareBuffer_lock failed rc=%d", rc);
        output_release_slot_no_cb(out, slot, out->generation);
        return 0;
    }
    copy_pixels(mapped, dst_stride, src, src_stride, pw, ph, depth != 32);
    AHardwareBuffer_unlock(buf, NULL);
    return submit_buffer(out, sc, buf, pw, ph, dst_x, dst_y, dst_w, dst_h,
                         z_order, transparency, -1, slot);
}

/* ------------------------------------------------------------------------- */
/* Per-window updates. */

static int update_base(Output *out, WindAttribute *attr) {
    if (!attr->pWin)
        return 1;
    /* attr->pWin can name a WindowRec that DestroyWindow already freed: the
     * Java side deletes the attr only after processing DestroyNotify, and a
     * queued set_window_each can even re-publish a stale pointer. Re-resolve
     * the window by XID (this runs on the server thread) and drop the update
     * if the window no longer exists. */
    WindowPtr pWin = attr->pWin;
    if (dixLookupWindow(&pWin, attr->window, serverClient, DixGetAttrAccess) != Success)
        return 1;
    PixmapPtr pix = (PixmapPtr)(*pScreenPtr->GetWindowPixmap)(pWin);
    if (!pix || (pix->drawable.width == 0 || pix->drawable.height == 0) ||
        (!pix->devPrivate.ptr && !lorie_export_pixmap_get_ahb(pix))) {
        AHardwareBuffer *black = get_black_ahb();
        if (black) {
            out->base_w = out->width;
            out->base_h = out->height;
            submit_buffer(out, out->sc, black, 1, 1, 0, 0, out->width, out->height,
                          0, LORIE_ASURFACE_TRANSPARENCY_OPAQUE, -1, -1);
        }
        return 1;
    }
    int pw = (int)pix->drawable.width;
    int ph = (int)pix->drawable.height;
    AHardwareBuffer *exp = lorie_export_pixmap_get_ahb(pix);
    if (exp) {
        AHardwareBuffer_Desc d;
        memset(&d, 0, sizeof(d));
        AHardwareBuffer_describe(exp, &d);
        if (d.width > 0 && d.height > 0) {
            out->base_w = (int)d.width;
            out->base_h = (int)d.height;
        } else {
            out->base_w = pw;
            out->base_h = ph;
        }
    } else {
        out->base_w = pw;
        out->base_h = ph;
    }
    int dw = out->width > 0 ? out->width : pw;
    int dh = out->height > 0 ? out->height : ph;
    return submit_pixmap(out, out->sc, pix, 0, 0, dw, dh, 0, 1, 0);
}

/* ------------------------------------------------------------------------- */
/* Minimal EGL offscreen blitter used only to import DRI3 dmabufs.
 * Host GPU dmabufs may be tiled even when DRI3 advertises a linear modifier;
 * CPU row copies then read tiled memory.  A GPU texture import (EGLImage)
 * samples the buffer with the driver's real layout and blits it into a normal
 * AHardwareBuffer which SurfaceFlinger/RenderEngine can safely composite. */
static EGLDisplay g_blit_dpy = EGL_NO_DISPLAY;
static EGLContext g_blit_ctx = EGL_NO_CONTEXT;
static EGLSurface g_blit_surf = EGL_NO_SURFACE;
static GLuint g_blit_prog = 0;
static GLuint g_blit_vbo = 0;
static GLint g_blit_pos = -1, g_blit_coord = -1, g_blit_sampler = -1;
static int g_blit_state = 0; /* 0 untried, 1 ok, -1 failed */
/* 0 = not tried yet, 1 = EGL_ANDROID_native_fence_sync works, -1 = unsupported */
static int g_native_fence_state = 0;
/* Resolved dynamically: eglDupNativeFenceFDANDROID is not in the NDK stub
 * library (API 30+ extension entry point), so dlsym/eglGetProcAddress it. */
typedef EGLSyncKHR (*PFN_eglCreateSyncKHR)(EGLDisplay, EGLenum, const EGLint *);
typedef EGLBoolean (*PFN_eglDestroySyncKHR)(EGLDisplay, EGLSyncKHR);
typedef EGLint (*PFN_eglDupNativeFenceFDANDROID)(EGLDisplay, EGLSyncKHR);
static PFN_eglCreateSyncKHR p_eglCreateSyncKHR = NULL;
static PFN_eglDestroySyncKHR p_eglDestroySyncKHR = NULL;
static PFN_eglDupNativeFenceFDANDROID p_eglDupNativeFenceFDANDROID = NULL;

/* Cached source textures keyed by the dma-buf object identity (st_dev/st_ino).
 * X11 Present clients cycle through a small pool of GBM buffers; without this
 * cache every frame called eglCreateImageKHR and issued ~15+ DRM ioctls on the
 * X server main thread. */
#define SRC_TEX_CACHE_SIZE 8
typedef struct {
    int used;
    dev_t dev;
    ino_t ino;
    int fd;
    int width, height, depth;
    uint32_t stride;
    uint64_t modifier;
    EGLImageKHR img;
    GLuint tex;
    uint64_t last_used;
} SrcTexCacheEntry;
static SrcTexCacheEntry g_src_tex_cache[SRC_TEX_CACHE_SIZE];
static uint64_t g_src_tex_tick = 0;

static void output_buffer_reset_gpu(OutputBuffer *ob) {
    if (!ob)
        return;
    if (!ob->dst_img && !ob->dst_tex && !ob->dst_fbo)
        return;
    if (g_blit_state == 1) {
        eglMakeCurrent(g_blit_dpy, g_blit_surf, g_blit_surf, g_blit_ctx);
        if (ob->dst_fbo)
            glDeleteFramebuffers(1, &ob->dst_fbo);
        if (ob->dst_tex)
            glDeleteTextures(1, &ob->dst_tex);
        if (ob->dst_img)
            eglDestroyImageKHR(g_blit_dpy, ob->dst_img);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    ob->dst_img = EGL_NO_IMAGE_KHR;
    ob->dst_tex = 0;
    ob->dst_fbo = 0;
}

static GLuint blit_compile(GLenum type, const char *src) {
    GLuint sh = glCreateShader(type);
    if (!sh)
        return 0;
    glShaderSource(sh, 1, &src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[256];
        glGetShaderInfoLog(sh, sizeof(log), NULL, log);
        loge("renderer: blit shader compile failed: %s", log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static int egl_blitter_init(void) {
    if (g_blit_state)
        return g_blit_state > 0;
    g_blit_state = -1;
    g_blit_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g_blit_dpy == EGL_NO_DISPLAY ||
        !eglInitialize(g_blit_dpy, NULL, NULL)) {
        loge("renderer: egl blitter init display failed");
        return 0;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfg_attr[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8, EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!eglChooseConfig(g_blit_dpy, cfg_attr, &cfg, 1, &ncfg) || ncfg <= 0) {
        loge("renderer: egl blitter chooseConfig failed");
        return 0;
    }
    const EGLint pb_attr[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    g_blit_surf = eglCreatePbufferSurface(g_blit_dpy, cfg, pb_attr);
    const EGLint ctx_attr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    g_blit_ctx = eglCreateContext(g_blit_dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (g_blit_surf == EGL_NO_SURFACE || g_blit_ctx == EGL_NO_CONTEXT ||
        !eglMakeCurrent(g_blit_dpy, g_blit_surf, g_blit_surf, g_blit_ctx)) {
        loge("renderer: egl blitter context failed");
        return 0;
    }
    static const char vs_src[] =
            "attribute vec4 position;\n"
            "attribute vec2 texcoord;\n"
            "varying vec2 v_texcoord;\n"
            "void main() { v_texcoord = texcoord; gl_Position = position; }\n";
    static const char fs_src[] =
            "precision mediump float;\n"
            "varying vec2 v_texcoord;\n"
            "uniform sampler2D tex;\n"
            "void main() { gl_FragColor = texture2D(tex, v_texcoord); }\n";
    GLuint vs = blit_compile(GL_VERTEX_SHADER, vs_src);
    GLuint fs = blit_compile(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs)
        return 0;
    g_blit_prog = glCreateProgram();
    glAttachShader(g_blit_prog, vs);
    glAttachShader(g_blit_prog, fs);
    glLinkProgram(g_blit_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint linked = 0;
    glGetProgramiv(g_blit_prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        char log[256];
        glGetProgramInfoLog(g_blit_prog, sizeof(log), NULL, log);
        loge("renderer: blit link failed: %s", log);
        return 0;
    }
    g_blit_pos = glGetAttribLocation(g_blit_prog, "position");
    g_blit_coord = glGetAttribLocation(g_blit_prog, "texcoord");
    g_blit_sampler = glGetUniformLocation(g_blit_prog, "tex");
    static const GLfloat verts[] = {
            -1.f, -1.f, 0.f, 0.f, 0.f,
             1.f, -1.f, 0.f, 1.f, 0.f,
            -1.f,  1.f, 0.f, 0.f, 1.f,
             1.f,  1.f, 0.f, 1.f, 1.f,
    };
    glGenBuffers(1, &g_blit_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_blit_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    for (int i = 0; i < SRC_TEX_CACHE_SIZE; i++) {
        g_src_tex_cache[i].used = 0;
        g_src_tex_cache[i].fd = -1;
        g_src_tex_cache[i].img = EGL_NO_IMAGE_KHR;
    }
    const char *egl_ext = eglQueryString(g_blit_dpy, EGL_EXTENSIONS);
    p_eglCreateSyncKHR = (PFN_eglCreateSyncKHR)eglGetProcAddress("eglCreateSyncKHR");
    p_eglDestroySyncKHR = (PFN_eglDestroySyncKHR)eglGetProcAddress("eglDestroySyncKHR");
    p_eglDupNativeFenceFDANDROID =
            (PFN_eglDupNativeFenceFDANDROID)eglGetProcAddress("eglDupNativeFenceFDANDROID");
    if (!p_eglCreateSyncKHR || !p_eglDestroySyncKHR || !p_eglDupNativeFenceFDANDROID) {
        void *libegl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
        void *h = libegl ? libegl : RTLD_DEFAULT;
        if (!p_eglCreateSyncKHR)
            p_eglCreateSyncKHR = (PFN_eglCreateSyncKHR)dlsym(h, "eglCreateSyncKHR");
        if (!p_eglDestroySyncKHR)
            p_eglDestroySyncKHR = (PFN_eglDestroySyncKHR)dlsym(h, "eglDestroySyncKHR");
        if (!p_eglDupNativeFenceFDANDROID)
            p_eglDupNativeFenceFDANDROID =
                    (PFN_eglDupNativeFenceFDANDROID)dlsym(h, "eglDupNativeFenceFDANDROID");
    }
    if (!egl_ext || !strstr(egl_ext, "EGL_ANDROID_native_fence_sync") ||
        !p_eglCreateSyncKHR || !p_eglDestroySyncKHR || !p_eglDupNativeFenceFDANDROID) {
        g_native_fence_state = -1;
        loge("renderer: EGL_ANDROID_native_fence_sync unavailable, DRI blits will glFinish");
    }
    __android_log_print(ANDROID_LOG_INFO, "fde_renderer",
                        "egl blitter ready, native_fence=%d", g_native_fence_state >= 0);
    g_blit_state = 1;
    logd("renderer: egl blitter initialized");
    return 1;
}

static void src_tex_cache_drop(SrcTexCacheEntry *e) {
    if (!e->used)
        return;
    if (g_blit_state == 1) {
        if (e->tex)
            glDeleteTextures(1, &e->tex);
        if (e->img)
            eglDestroyImageKHR(g_blit_dpy, e->img);
    }
    if (e->fd >= 0)
        close(e->fd);
    e->used = 0;
    e->fd = -1;
    e->tex = 0;
    e->img = EGL_NO_IMAGE_KHR;
}

static GLuint src_tex_cache_get(int src_fd, int width, int height, int depth,
                                uint32_t stride, uint64_t modifier) {
    struct stat st;
    if (fstat(src_fd, &st) != 0)
        return 0;
    for (int i = 0; i < SRC_TEX_CACHE_SIZE; i++) {
        SrcTexCacheEntry *e = &g_src_tex_cache[i];
        if (e->used && e->dev == st.st_dev && e->ino == st.st_ino &&
            e->width == width && e->height == height && e->depth == depth &&
            e->stride == stride && e->modifier == modifier) {
            e->last_used = ++g_src_tex_tick;
            return e->tex;
        }
    }
    int victim = -1;
    for (int i = 0; i < SRC_TEX_CACHE_SIZE; i++) {
        if (!g_src_tex_cache[i].used) {
            victim = i;
            break;
        }
        if (victim < 0 ||
            g_src_tex_cache[i].last_used < g_src_tex_cache[victim].last_used)
            victim = i;
    }
    if (victim < 0)
        return 0;
    SrcTexCacheEntry *e = &g_src_tex_cache[victim];
    src_tex_cache_drop(e);
    int fd = dup(src_fd);
    if (fd < 0)
        return 0;
    while (glGetError() != GL_NO_ERROR) {}
    EGLint fourcc = depth == 32 ? DRM_FORMAT_ARGB8888 : DRM_FORMAT_XRGB8888;
    EGLint src_attrs[] = {
            EGL_WIDTH, width,
            EGL_HEIGHT, height,
            EGL_LINUX_DRM_FOURCC_EXT, fourcc,
            EGL_DMA_BUF_PLANE0_FD_EXT, fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
            EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)stride,
            EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, (EGLint)(modifier & 0xffffffffu),
            EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, (EGLint)(modifier >> 32),
            EGL_NONE
    };
    EGLImageKHR img = eglCreateImageKHR(g_blit_dpy, EGL_NO_CONTEXT,
                                        EGL_LINUX_DMA_BUF_EXT, NULL, src_attrs);
    if (img == EGL_NO_IMAGE_KHR) {
        loge("renderer: blit eglCreateImage dmabuf failed err=%x", eglGetError());
        close(fd);
        return 0;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, img);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        loge("renderer: blit bind src texture failed err=%x", err);
        glDeleteTextures(1, &tex);
        eglDestroyImageKHR(g_blit_dpy, img);
        close(fd);
        return 0;
    }
    e->used = 1;
    e->dev = st.st_dev;
    e->ino = st.st_ino;
    e->fd = fd;
    e->width = width;
    e->height = height;
    e->depth = depth;
    e->stride = stride;
    e->modifier = modifier;
    e->img = img;
    e->tex = tex;
    e->last_used = ++g_src_tex_tick;
    return tex;
}

static GLuint egl_blit_get_dst_tex(OutputBuffer *dst_ob) {
    if (!dst_ob || !dst_ob->buf)
        return 0;
    if (dst_ob->dst_img && dst_ob->dst_tex && dst_ob->dst_fbo)
        return dst_ob->dst_tex;
    if (dst_ob->dst_img) {
        output_buffer_reset_gpu(dst_ob);
    }
    while (glGetError() != GL_NO_ERROR) {}
    EGLClientBuffer dst_cb = eglGetNativeClientBufferANDROID(dst_ob->buf);
    EGLint dst_img_attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    EGLImageKHR dst_img = dst_cb ? eglCreateImageKHR(g_blit_dpy, EGL_NO_CONTEXT,
                                                     EGL_NATIVE_BUFFER_ANDROID,
                                                     dst_cb, dst_img_attrs)
                                 : EGL_NO_IMAGE_KHR;
    if (dst_img == EGL_NO_IMAGE_KHR) {
        loge("renderer: blit eglCreateImage dst failed err=%x", eglGetError());
        return 0;
    }
    GLuint dst_tex = 0;
    glGenTextures(1, &dst_tex);
    glBindTexture(GL_TEXTURE_2D, dst_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glEGLImageTargetTexture2DOES(GL_TEXTURE_2D, dst_img);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        loge("renderer: blit bind dst texture failed err=%x", err);
        glDeleteTextures(1, &dst_tex);
        eglDestroyImageKHR(g_blit_dpy, dst_img);
        return 0;
    }
    GLuint fbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst_tex, 0);
    GLenum fbo_status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (fbo_status != GL_FRAMEBUFFER_COMPLETE) {
        loge("renderer: blit fbo incomplete %x", fbo_status);
        glDeleteFramebuffers(1, &fbo);
        glDeleteTextures(1, &dst_tex);
        eglDestroyImageKHR(g_blit_dpy, dst_img);
        return 0;
    }
    dst_ob->dst_img = dst_img;
    dst_ob->dst_tex = dst_tex;
    dst_ob->dst_fbo = fbo;
    return dst_tex;
}

static int egl_blit_dmabuf_to_ahb(int src_fd, uint32_t src_stride,
                                  int width, int height, int depth, uint64_t modifier,
                                  OutputBuffer *dst_ob, int *acquire_fence_out) {
    if (acquire_fence_out)
        *acquire_fence_out = -1;
    if (!dst_ob || !dst_ob->buf)
        return 0;
    if (!egl_blitter_init())
        return 0;
    if (!eglMakeCurrent(g_blit_dpy, g_blit_surf, g_blit_surf, g_blit_ctx))
        return 0;
    if (src_fd < 0)
        return 0;
    GLuint src_tex = src_tex_cache_get(src_fd, width, height, depth, src_stride, modifier);
    if (!src_tex)
        return 0;
    GLuint dst_tex = egl_blit_get_dst_tex(dst_ob);
    if (!dst_tex)
        return 0;

    glBindFramebuffer(GL_FRAMEBUFFER, dst_ob->dst_fbo);
    glViewport(0, 0, width, height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glUseProgram(g_blit_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src_tex);
    glUniform1i(g_blit_sampler, 0);
    glBindBuffer(GL_ARRAY_BUFFER, g_blit_vbo);
    glEnableVertexAttribArray((GLuint)g_blit_pos);
    glVertexAttribPointer((GLuint)g_blit_pos, 3, GL_FLOAT, GL_FALSE,
                          5 * sizeof(GLfloat), (const void *)0);
    glEnableVertexAttribArray((GLuint)g_blit_coord);
    glVertexAttribPointer((GLuint)g_blit_coord, 2, GL_FLOAT, GL_FALSE,
                          5 * sizeof(GLfloat), (const void *)(3 * sizeof(GLfloat)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray((GLuint)g_blit_pos);
    glDisableVertexAttribArray((GLuint)g_blit_coord);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    int fence_fd = -1;
    if (g_native_fence_state >= 0 && p_eglCreateSyncKHR &&
        p_eglDestroySyncKHR && p_eglDupNativeFenceFDANDROID) {
        EGLSyncKHR sync = p_eglCreateSyncKHR(g_blit_dpy, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
        if (sync != EGL_NO_SYNC_KHR) {
            glFlush();
            fence_fd = p_eglDupNativeFenceFDANDROID(g_blit_dpy, sync);
            p_eglDestroySyncKHR(g_blit_dpy, sync);
            if (fence_fd == EGL_NO_NATIVE_FENCE_FD_ANDROID || fence_fd < 0) {
                fence_fd = -1;
                g_native_fence_state = -1;
            } else {
                g_native_fence_state = 1;
            }
        } else {
            g_native_fence_state = -1;
        }
    }
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        loge("renderer: blit draw gl error %x", err);
        if (fence_fd >= 0) {
            close(fence_fd);
            fence_fd = -1;
        }
        /* GPU may still read dst_ob->buf; finish before releasing the slot. */
        glFinish();
        return 0;
    }
    if (fence_fd < 0)
        glFinish(); /* no native fence support: keep the old synchronous handoff */
    if (acquire_fence_out)
        *acquire_fence_out = fence_fd;
    else if (fence_fd >= 0)
        close(fence_fd);
    return 1;
}

static int update_dri(Output *out, WindAttribute *attr) {
    if (attr->dri_fd < 0 || !attr->dri_pWin)
        return 1;
    if (!out->sc)
        return 0;
    if (!out->dri_sc) {
        out->dri_sc = ASurfaceControl_create(out->sc, "fde-dri");
        if (!out->dri_sc) {
            loge("renderer: ASurfaceControl_create dri failed win=%lx", (unsigned long)attr->window);
            return 0;
        }
    }
    int src_w = attr->dri_width;
    int src_h = attr->dri_height;
    if (src_w <= 0 || src_h <= 0) {
        src_w = (int)attr->dri_pWin->drawable.width;
        src_h = (int)attr->dri_pWin->drawable.height;
    }
    if (src_w <= 0 || src_h <= 0)
        return 1;
    /* Child ASurfaceControl coordinates live in the parent's local buffer
     * coordinate space (confirmed on device with a scaled parent layer), so
     * convert window-space offsets through the base buffer dimensions. */
    float bw = out->base_w > 0 ? (float)out->base_w
                               : (out->width > 0 ? (float)out->width : (float)src_w);
    float bh = out->base_h > 0 ? (float)out->base_h
                               : (out->height > 0 ? (float)out->height : (float)src_h);
    float aw = attr->width > 0 ? attr->width : bw;
    float ah = attr->height > 0 ? attr->height : bh;
    float sx = bw / aw;
    float sy = bh / ah;
    int dx = (int)lroundf(attr->dri_x * sx);
    int dy = (int)lroundf(attr->dri_y * sy);
    int dw = (int)lroundf((float)attr->dri_pWin->drawable.width * sx);
    int dh = (int)lroundf((float)attr->dri_pWin->drawable.height * sy);
    if (dw <= 0 || dh <= 0) {
        dw = src_w;
        dh = src_h;
    }
    int depth = (int)attr->dri_pWin->drawable.depth;
    int transparency = depth == 32 ? LORIE_ASURFACE_TRANSPARENCY_TRANSLUCENT
                                   : LORIE_ASURFACE_TRANSPARENCY_OPAQUE;

    int release_fd = -1;
    int slot = output_acquire_slot(out, 1, &release_fd);
    if (slot < 0)
        return 0;
    wait_release_fd(release_fd);
    uint32_t dst_stride = 0;
    AHardwareBuffer *dst = output_alloc_ahb(out, slot, src_w, src_h, &dst_stride);
    if (!dst) {
        output_release_slot_no_cb(out, slot, out->generation);
        return 0;
    }
    uint32_t src_stride = attr->dri_stride;
    if (src_stride < (uint32_t)src_w * 4)
        src_stride = (uint32_t)src_w * 4;
    uint64_t modifier = attr->dri_modifier;
    if (modifier == DRM_FORMAT_MOD_INVALID) {
        /* Older clients that do not send a modifier on this platform still
         * allocate Vivante super-tiled GL buffers. */
        modifier = FDE_DRM_FORMAT_MOD_VIVANTE_SUPER_TILED;
    }
    int acquire_fd = -1;
    int blit_ok = egl_blit_dmabuf_to_ahb(attr->dri_fd, src_stride, src_w, src_h,
                                         depth, modifier, &out->bufs[slot], &acquire_fd);
    if (!blit_ok && modifier == 0) {
        /* CPU fallback for plain linear dmabufs. */
        size_t map_size = (size_t)src_stride * (size_t)src_h;
        void *src_ptr = mmap(NULL, map_size, PROT_READ, MAP_SHARED, attr->dri_fd, 0);
        if (src_ptr != MAP_FAILED) {
            void *dst_ptr = NULL;
            if (AHardwareBuffer_lock(dst, AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN,
                                     -1, NULL, &dst_ptr) == 0 && dst_ptr) {
                copy_pixels(dst_ptr, dst_stride, (const uint8_t *)src_ptr, src_stride,
                            src_w, src_h, depth != 32);
                AHardwareBuffer_unlock(dst, NULL);
                blit_ok = 1;
            }
            munmap(src_ptr, map_size);
        }
    }
    if (!blit_ok) {
        if (acquire_fd >= 0)
            close(acquire_fd);
        loge("renderer: DRI blit failed win=%lx %dx%d mod=0x%llx",
             (unsigned long)attr->window, src_w, src_h, (unsigned long long)modifier);
        output_release_slot_no_cb(out, slot, out->generation);
        return 0;
    }
    if (!submit_buffer(out, out->dri_sc, dst, src_w, src_h, dx, dy, dw, dh,
                       5, transparency, acquire_fd, slot))
        return 0;
    out->dri_present = 1;
    return 1;
}

static int ensure_widget_output(Output *parent_out, WindAttribute *attr, Widget *w, int index) {
    Output *wout = output_get(w->window);
    if (!wout)
        return 0;
    wout->is_widget = 1;
    wout->inbounds = w->inbounds ? 1 : 0;
    wout->parent = attr->window;
    if (!wout->sc && w->inbounds) {
        if (!parent_out || !parent_out->sc)
            return 0;
        wout->sc = ASurfaceControl_create(parent_out->sc, "fde-widget");
        if (!wout->sc)
            return 0;
        wout->root_sc = 0;
        wout->base_dirty = 1;
    }
    if (!wout->sc)
        return 0;
    return 1;
}

static int update_widget(Output *wout, WindAttribute *attr, Output *parent_out, Widget *w, int index) {
    if (!w->pWin)
        return 1;
    PixmapPtr pix = (PixmapPtr)(*pScreenPtr->GetWindowPixmap)(w->pWin);
    if (!pix || pix->drawable.width == 0 || pix->drawable.height == 0 ||
        (!pix->devPrivate.ptr && !lorie_export_pixmap_get_ahb(pix)))
        return 1;
    if (w->inbounds) {
        if (!parent_out || !parent_out->sc)
            return 0;
        float bw = parent_out->base_w > 0 ? (float)parent_out->base_w
                                          : (parent_out->width > 0 ? (float)parent_out->width : (float)pix->drawable.width);
        float bh = parent_out->base_h > 0 ? (float)parent_out->base_h
                                          : (parent_out->height > 0 ? (float)parent_out->height : (float)pix->drawable.height);
        float aw = attr->width > 0 ? attr->width : bw;
        float ah = attr->height > 0 ? attr->height : bh;
        float sx = bw / aw;
        float sy = bh / ah;
        int dx = (int)lroundf((w->offset_x - attr->offset_x) * sx);
        int dy = (int)lroundf((w->offset_y - attr->offset_y) * sy);
        int dw = (int)lroundf((w->width > 0 ? w->width : pix->drawable.width) * sx);
        int dh = (int)lroundf((w->height > 0 ? w->height : pix->drawable.height) * sy);
        return submit_pixmap(wout, wout->sc, pix, dx, dy, dw, dh, 10 + index, 1,
                             w->has_alpha ? 1 : 0);
    }
    int dw = wout->width > 0 ? wout->width : (int)pix->drawable.width;
    int dh = wout->height > 0 ? wout->height : (int)pix->drawable.height;
    return submit_pixmap(wout, wout->sc, pix, 0, 0, dw, dh, 0, 1, w->has_alpha ? 1 : 0);
}

/* ------------------------------------------------------------------------- */
/* Public renderer API. */

int renderer_init(JNIEnv *env, int *legacy_drawing, uint8_t *flip) {
    (void)env;
    if (legacy_drawing)
        *legacy_drawing = 0;
    if (flip)
        *flip = 0;
    load_android_symbols();
    logd("renderer_init: ASurfaceControl backend");
    return 1;
}

void renderer_set_buffer(JNIEnv *env, AHardwareBuffer *buf) {
    (void)env;
    (void)buf;
    /* The X root window stays a normal locked AHardwareBuffer for software
     * drawing; every visible window has its own ASurfaceControl instead. */
}

void renderer_set_window_init(JNIEnv *env, AHardwareBuffer *new_buffer) {
    (void)env;
    (void)new_buffer;
}

void renderer_set_window_each(JNIEnv *env, SurfaceRes *res, AHardwareBuffer *new_buffer) {
    (void)new_buffer;
    if (!res) {
        return;
    }
    logd("set_window_each win:%x at %.0f,%.0f size %.0fx%.0f surface:%p",
         res->window, res->offset_x, res->offset_y, res->width, res->height, res->surface);

    WindAttribute *attr = _surface_find_window(sfWraper, res->window);
    Widget *widget = NULL;
    if (!attr)
        widget = _surface_find_widget(sfWraper, res->window);
    if (!attr && !widget) {
        logd("set_window_each: %x not in attrs/widgets, ignore", res->window);
        return;
    }

    int unbind = (res->surface == NULL || res->width <= 0 || res->height <= 0 ||
                  res->width == -1 || res->height == -1);
    Output *out = output_find(res->window);
    if (unbind) {
        if (out) {
            output_reset_resources(out);
            if (attr)
                output_reset_children(attr->window);
        }
        if (attr) {
            attr->discard = 1;
            attr->dirty = 1;
            attr->dri_dirty = 0;
            if (attr->dri_fd >= 0) {
                close(attr->dri_fd);
                attr->dri_fd = -1;
            }
            attr->dri_pWin = NULL;
            attr->dri_width = attr->dri_height = 0;
        } else if (widget) {
            widget->discard = 1;
            widget->dirty = 1;
        }
        return;
    }

    if (attr) {
        attr->status = 6;
        attr->discard = 0;
        attr->offset_x = res->offset_x;
        attr->offset_y = res->offset_y;
        attr->width = res->width;
        attr->height = res->height;
        if (res->pWin) {
            /* res->pWin travels through the async Java surface pipeline and
             * may name a WindowRec a DestroyWindow already freed (which clears
             * attr->pWin). Re-resolve by XID before publishing it back. */
            WindowPtr pWin = (WindowPtr)res->pWin;
            if (dixLookupWindow(&pWin, res->window, serverClient, DixGetAttrAccess) == Success)
                attr->pWin = pWin;
        }
        attr->index = res->id;
        attr->window = res->window;
        attr->dirty = 1;
        attr->dri_dirty = 1;
    } else if (widget) {
        widget->offset_x = res->offset_x;
        widget->offset_y = res->offset_y;
        widget->width = res->width;
        widget->height = res->height;
        widget->window = res->window;
        widget->discard = 0;
        widget->dirty = 1;
    }

    out = output_get(res->window);
    if (!out)
        return;
    if (widget) {
        out->is_widget = 1;
        out->inbounds = widget->inbounds ? 1 : 0;
        out->parent = widget->task_to;
    }

    ANativeWindow *anw = ANativeWindow_fromSurface(env, res->surface);
    if (!anw) {
        logd("set_window_each: ANativeWindow_fromSurface failed win:%x", res->window);
        if (attr)
            attr->discard = 1;
        else if (widget)
            widget->discard = 1;
        return;
    }
    int sw = ANativeWindow_getWidth(anw);
    int sh = ANativeWindow_getHeight(anw);

    /* Claim nudges, rebinds and duplicate windowChanged calls pass the same
     * SurfaceHolder Surface again. Tearing down and recreating fde-window /
     * fde-dri on every one of those calls churned SurfaceFlinger layers (and
     * old SF leaves released child layers behind until the parent dies).
     * Keep the existing layer tree when the parent Surface is unchanged; the
     * dirty flags below still refresh geometry and contents. */
    if (attr && out->sc && out->root_sc && out->parent_anw == anw) {
        out->width = sw > 0 ? sw : (int)res->width;
        out->height = sh > 0 ? sh : (int)res->height;
        out->base_dirty = 1;
        out->dri_dirty = 1;
        attr->discard = 0;
        attr->dirty = 1;
        attr->dri_dirty = 1;
        ANativeWindow_release(anw);
        return;
    }

    output_reset_resources(out);
    if (attr)
        output_reset_children(attr->window);

    ASurfaceControl *sc = ASurfaceControl_createFromWindow(anw, widget ? "fde-widget" : "fde-window");
    if (!sc) {
        ANativeWindow_release(anw);
        loge("set_window_each: ASurfaceControl_createFromWindow failed win:%x", res->window);
        if (attr)
            attr->discard = 1;
        else if (widget)
            widget->discard = 1;
        return;
    }
    out->sc = sc;
    out->root_sc = 1;
    out->parent_anw = anw; /* keep the ref until this binding is torn down */
    out->width = sw > 0 ? sw : (int)res->width;
    out->height = sh > 0 ? sh : (int)res->height;
    out->base_dirty = 1;
    out->dri_dirty = 1;
    if (attr) {
        attr->discard = 0;
        attr->dirty = 1;
    } else if (widget) {
        widget->discard = 0;
        widget->dirty = 1;
    }
}

int renderer_should_redraw(void) {
    return TRUE;
}

int renderer_has_pending(void) {
    if (!sfWraper)
        return 0;
    int size = 0;
    WindAttribute *attrs = _surface_all_window(sfWraper, &size);
    int pending = 0;
    for (int i = 0; i < size && !pending; i++) {
        WindAttribute *attr = _surface_find_window(sfWraper, attrs[i].window);
        if (!attr || attr->discard)
            continue;
        Output *out = output_find(attr->window);
        int parent_ready = out && out->sc;
        if (parent_ready && (attr->dirty || attr->dri_dirty)) {
            pending = 1;
            break;
        }
        for (int j = 0; j < attr->widget_size; j++) {
            Widget *w = &attr->widgets[j];
            if (!w->window || w->discard || !w->dirty)
                continue;
            if (w->inbounds) {
                if (parent_ready) {
                    pending = 1;
                    break;
                }
            } else {
                Output *wo = output_find(w->window);
                if (wo && wo->sc) {
                    pending = 1;
                    break;
                }
            }
        }
    }
    free(attrs);
    for (Output *o = g_outputs; o && !pending; o = o->next) {
        if (o->sc && (o->base_dirty || o->dri_dirty))
            pending = 1;
    }
    return pending;
}

void renderer_schedule_redraw(void) {
    /* Pending state is derived from per-window dirty flags. */
}

int renderer_redraw(JNIEnv *env, uint8_t flip, bool empty) {
    (void)env;
    (void)flip;
    (void)empty;
    if (!sfWraper)
        return TRUE;
    g_redrawing = 1;

    int size = 0;
    WindAttribute *attrs = _surface_all_window(sfWraper, &size);
    for (int i = 0; i < size; i++) {
        WindAttribute *attr = _surface_find_window(sfWraper, attrs[i].window);
        if (!attr)
            continue;
        if (attr->discard) {
            attr->dirty = 0;
            attr->dri_dirty = 0;
            continue;
        }
        Output *out = output_find(attr->window);
        int base_needed = attr->dirty || (out && out->base_dirty);
        int any_failed = 0;

        if (out && out->sc && !attr->discard) {
            if (base_needed) {
                if (update_base(out, attr))
                    out->base_dirty = 0;
                else
                    any_failed = 1;
            }
            if (attr->dri_dirty || out->dri_dirty) {
                if (update_dri(out, attr)) {
                    attr->dri_dirty = 0;
                    out->dri_dirty = 0;
                } else {
                    any_failed = 1;
                }
            }
        } else if (attr->dri_dirty && !attr->discard && out && !out->sc) {
            any_failed = 1;
        }

        for (int j = 0; j < attr->widget_size; j++) {
            Widget *w = &attr->widgets[j];
            if (!w->window || !w->pWin || w->discard || w->width <= 0 || w->height <= 0)
                continue;
            Output *wout = output_find(w->window);
            if (!wout) {
                if (!w->inbounds)
                    continue;
                wout = output_get(w->window);
                if (!wout)
                    continue;
            }
            if (!wout->sc && !ensure_widget_output(out, attr, w, j)) {
                w->dirty = 1;
                if (w->inbounds && out && out->sc && base_needed)
                    any_failed = 1;
                continue;
            }
            if (!(base_needed || w->dirty || wout->base_dirty))
                continue;
            if (update_widget(wout, attr, out, w, j)) {
                w->dirty = 0;
                wout->base_dirty = 0;
            } else {
                w->dirty = 1;
                if (w->inbounds && out && out->sc)
                    any_failed = 1;
            }
        }

        if (!any_failed) {
            if (base_needed)
                attr->dirty = 0;
        } else {
            attr->dirty = 1;
        }
    }
    free(attrs);
    g_redrawing = 0;
    return TRUE;
}

void renderer_update_root(int w, int h, void *data, uint8_t flip) {
    (void)w; (void)h; (void)data; (void)flip;
}

void renderer_update_texture(int x, int y, int w, int h, void *data, uint8_t flip, Window window,
                             GLuint texture_id, uint32_t pitch) {
    (void)x; (void)y; (void)w; (void)h; (void)data; (void)flip; (void)window;
    (void)texture_id; (void)pitch;
}

void renderer_update_widget_texture(int x, int y, int w, int h, void *data, uint8_t flip,
                                    void *window, GLuint texture_id, uint32_t pitch) {
    (void)x; (void)y; (void)w; (void)h; (void)data; (void)flip; (void)window;
    (void)texture_id; (void)pitch;
}

GLuint renderer_gen_bind_texture(int x, int y, int w, int h, void *data, uint8_t flip, uint32_t pitch) {
    (void)x; (void)y; (void)w; (void)h; (void)data; (void)flip; (void)pitch;
    return 1; /* non-zero placeholder: textures are not used by this renderer */
}

void renderer_update_cursor(int w, int h, int xhot, int yhot, void *data) {
    (void)w; (void)h; (void)xhot; (void)yhot; (void)data;
}

void renderer_set_cursor_coordinates(int x, int y) {
    (void)x; (void)y;
}

void renderer_print_fps(float millis) {
    (void)millis;
}

GLuint renderer_create_image(const int fd, CARD16 width, CARD16 height,
                             const CARD32 *strides, const CARD32 *offsets, CARD8 depth,
                             CARD8 bpp, CARD64 modifier) {
    (void)fd; (void)width; (void)height; (void)strides; (void)offsets;
    (void)depth; (void)bpp; (void)modifier;
    return 0;
}

int renderer_get_format(__unused ScreenPtr screen, CARD32 *num_formats, CARD32 **formats) {
    if (!num_formats || !formats)
        return BadAlloc;
    *num_formats = 1;
    *formats = (CARD32 *)malloc(sizeof(CARD32));
    if (!*formats)
        return BadAlloc;
    (*formats)[0] = DRM_FORMAT_XRGB8888;
    return TRUE;
}

int renderer_get_modifier(__unused ScreenPtr screen, __unused uint32_t format,
                          uint32_t *num_modifiers, uint64_t **modifiers) {
    if (!num_modifiers || !modifiers)
        return FALSE;
    *num_modifiers = 2;
    *modifiers = (uint64_t *)malloc(2 * sizeof(uint64_t));
    if (!*modifiers)
        return FALSE;
    (*modifiers)[0] = FDE_DRM_FORMAT_MOD_VIVANTE_SUPER_TILED;
    (*modifiers)[1] = 0; /* DRM_FORMAT_MOD_LINEAR */
    return TRUE;
}

int renderer_release_window(JNIEnv *env, Window window) {
    (void)env;
    logd("renderer_release_window window:%lx", (unsigned long)window);
    WindAttribute *attr = _surface_find_window(sfWraper, window);
    if (attr) {
        attr->texture_id = 0;
        attr->dri_texture_id = 0;
        attr->tex_w = 0;
        attr->tex_h = 0;
        attr->dirty = 0;
        attr->dri_dirty = 0;
        attr->dri_pWin = NULL;
        attr->dri_width = attr->dri_height = 0;
        attr->dri_stride = 0;
        attr->dri_modifier = 0;
        if (attr->dri_fd >= 0) {
            close(attr->dri_fd);
            attr->dri_fd = -1;
        }
        for (int i = 0; i < attr->widget_size; i++) {
            Widget *w = &attr->widgets[i];
            w->texture_id = 0;
            w->tex_w = 0;
            w->tex_h = 0;
            w->dirty = 0;
            w->discard = 1;
            if (w->window)
                output_remove(w->window);
        }
        output_remove_children(attr->window);
        output_remove(attr->window);
        attr->discard = 1;
        return TRUE;
    }
    Widget *widget = _surface_find_widget(sfWraper, window);
    if (widget) {
        widget->texture_id = 0;
        widget->tex_w = 0;
        widget->tex_h = 0;
        widget->dirty = 0;
        output_remove(window);
        widget->discard = 1;
        return TRUE;
    }
    output_remove(window);
    return FALSE;
}

/* Keep old symbol for out-of-tree users; the new renderer never needs EGL. */
void renderer_message_func(renderer_message_func_type function) {
    (void)function;
}
