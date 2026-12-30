#pragma once
#include <jni.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include "screenint.h"
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

typedef struct SurfaceRes {
    int id;
    jobject surface;
    ANativeWindow *psf;
    float width, height;
    float offset_x, offset_y;
    WindowPtr pWin;
    Window window;
} SurfaceRes ;

typedef struct {
    GLuint  texture;
    /* DRI3 dmabuf: owned dup fd and layout metadata. */
    int fd;
    int width, height, depth;
    uint32_t stride; /* actual source row stride in bytes */
    uint64_t modifier;
} TexturePrivRec, *TexturePrivRecPtr;

typedef struct SurfaceResNode {
    SurfaceRes data;
    struct SurfaceRes* next;
} SurfaceResNode;

//SurfaceResNode* surface_create(SurfaceRes data);
//
//void surface_append(SurfaceResNode** head, SurfaceRes data);
//
//SurfaceResNode* surface_search(SurfaceResNode* head, WindowPtr key);
//
//SurfaceResNode* surface_get_at_position(SurfaceResNode* head, int position);
//
//SurfaceResNode* surface_get_at_index(SurfaceResNode* head, int index);


#ifndef maybe_unused
#define maybe_unused __attribute__((__unused__))
#endif

// X server is already linked to mesa so linking to Android's GLESv2 will confuse the linker.
// That is a reason why we should compile renderer as separate hared library with its own dependencies.
// In that case part of X server's api is unavailable,
// so we should pass addresses to all needed functions to the renderer lib.
typedef void (*renderer_message_func_type) (int type, int verb, const char *format, ...);
maybe_unused void renderer_message_func(renderer_message_func_type function);

maybe_unused int renderer_init(JNIEnv* env, int* legacy_drawing, uint8_t* flip);
maybe_unused void renderer_set_buffer(JNIEnv* env, AHardwareBuffer* buffer);
maybe_unused void renderer_set_window_each(JNIEnv* env, SurfaceRes* res, AHardwareBuffer* buffer);
maybe_unused void renderer_set_window_init(JNIEnv* env, AHardwareBuffer* buffer);
maybe_unused int renderer_should_redraw(void);
maybe_unused int renderer_redraw(JNIEnv* env, uint8_t flip, bool empty);
maybe_unused int renderer_redraw_traversal_1(JNIEnv* env, uint8_t flip, int index, Window window, bool empty);
maybe_unused void renderer_print_fps(float millis);

maybe_unused void renderer_update_root(int w, int h, void* data, uint8_t flip);
maybe_unused void renderer_update_texture(int x, int y, int w, int h, void *data, uint8_t flip, Window window, GLuint texture_id, uint32_t pitch);
//maybe_unused void renderer_update_widget_texture(int x, int y, int w, int h, void *data, uint8_t flip, Widget * widget);
maybe_unused GLuint renderer_gen_bind_texture(int x, int y, int w, int h, void* data, uint8_t flip, uint32_t pitch);
maybe_unused void renderer_update_cursor(int w, int h, int xhot, int yhot, void* data);
maybe_unused void renderer_set_cursor_coordinates(int x, int y);
maybe_unused GLuint renderer_create_image(const int fd, CARD16 width, CARD16 height,
                                          const CARD32 *strides, const CARD32 *offsets, CARD8 depth, __unused CARD8 bpp, CARD64 modifier);
maybe_unused int renderer_get_format(__unused ScreenPtr screen, CARD32 *num_formats, CARD32 **formats);
maybe_unused int renderer_get_modifier(__unused ScreenPtr screen, __unused uint32_t format, uint32_t *num_modifiers, uint64_t **modifiers);
maybe_unused int renderer_release_window(JNIEnv *env, Window window);
maybe_unused void renderer_update_widget_texture(int x, int y, int w, int h, void *data, uint8_t flip,
                                           void *widget, GLuint texture_id, uint32_t pitch);
maybe_unused int renderer_has_pending(void);
maybe_unused void renderer_schedule_redraw(void);

#define AHARDWAREBUFFER_FORMAT_B8G8R8A8_UNORM 5 // Stands to HAL_PIXEL_FORMAT_BGRA_8888
/* CPU mappable, GPU-sampleable BGRA buffers (linear layout on FTG340). */
#define FDE_DRM_FORMAT_MOD_VIVANTE_SUPER_TILED 0x0600000000000002ULL
#define FDE_AHB_USAGE (AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN | \
                       AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | \
                       AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE)