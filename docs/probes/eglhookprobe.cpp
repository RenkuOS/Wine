/* eglhookprobe: can a program draw through Mesa's EGL driver for RenkuOS the way BGLView
 * does, with a window surface of its own?
 *
 * g++ -O1 -Wall eglhookprobe.cpp -o eglhookprobe -lbe -lEGL -lGL
 *
 * Mesa's EGL driver for RenkuOS (src/egl/drivers/haiku/egl_haiku.cpp) takes as the native
 * window of eglCreateWindowSurface a BitmapHook: an object with a virtual GetSize, which says
 * how big the surface is, and a virtual SetBitmap, through which every swap hands over the
 * BBitmap that llvmpipe just rendered (src/gallium/winsys/sw/hgl/hgl_sw_winsys.h,
 * hgl_winsys_displaytarget_display). libglvnd's BGLView is one. This probe is another, with
 * no view and no window, and checks what the Wine driver's OpenGL would rely on:
 * - the default display (the native platform) initializes, with the EGL extensions win32u
 *   requires (init_egl_platform in dlls/win32u/opengl.c) and the configs it offers;
 * - a core-profile request gives a core context, and a surface's alpha, depth and stencil
 *   bits are what the config says;
 * - a swap hands over a bitmap: its colour space and row length, the frame's size (the size
 *   GetSize answered last; llvmpipe pads the bitmap beyond it), and the pattern in it the
 *   right way up (top half green, bottom half red);
 * - the bitmap handed over is not drawn into by the next frame;
 * - GetSize resizes the surface;
 * - when SetBitmap(NULL) comes: once at creation, and once when the surface is really
 *   destroyed, which for a surface still current is only when it stops being current;
 * - a pbuffer and no surface at all can be made current and drawn into.
 * PASS/FAIL per check, INFO lines for what is only reported; exit status = failures. Opens
 * no window. */

#include <Application.h>
#include <Bitmap.h>

#define EGL_EGLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/gl.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef GL_CONTEXT_PROFILE_MASK
#define GL_CONTEXT_PROFILE_MASK 0x9126
#define GL_CONTEXT_CORE_PROFILE_BIT 0x1
#define GL_CONTEXT_COMPATIBILITY_PROFILE_BIT 0x2
#endif

static int failures;

static void check(bool ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    fflush(stdout);
    if (!ok) failures++;
}

/* The interface Mesa calls, as declared in src/gallium/winsys/sw/hgl/hgl_sw_winsys.h (and
 * libglvnd's src/HGL/BitmapHook.h): the same virtual functions in the same order. */
class BitmapHook {
public:
    virtual ~BitmapHook() {};
    virtual void GetSize(uint32_t &width, uint32_t &height) = 0;
    virtual BBitmap *SetBitmap(BBitmap *bmp) = 0;
};

class ProbeHook : public BitmapHook {
public:
    uint32_t width = 200, height = 100;
    uint32_t read_width = 0, read_height = 0;    /* what GetSize answered last */
    uint32_t frame_width = 0, frame_height = 0;  /* that, when the last frame came */
    BBitmap *last = NULL;
    int frames = 0, nulls = 0;

    void GetSize(uint32_t &w, uint32_t &h) override { w = read_width = width; h = read_height = height; }
    BBitmap *SetBitmap(BBitmap *bmp) override
    {
        if (bmp) { last = bmp; frames++; frame_width = read_width; frame_height = read_height; }
        else nulls++;
        return NULL;  /* Mesa keeps its bitmaps: hgl_winsys_displaytarget_destroy deletes them */
    }
};

static bool has_ext(const char *list, const char *name)
{
    size_t len = strlen(name);
    for (const char *p = list; p && (p = strstr(p, name)); p += len)
        if ((p == list || p[-1] == ' ') && (p[len] == ' ' || !p[len])) return true;
    return false;
}

/* The pixel at (x, y) of a B_RGB32 bitmap, top row first, as 0xRRGGBB. */
static unsigned int bitmap_pixel(BBitmap *bitmap, int x, int y)
{
    const unsigned char *p = (const unsigned char *)bitmap->Bits() + y * bitmap->BytesPerRow() + x * 4;
    return (p[2] << 16) | (p[1] << 8) | p[0];
}

static void draw_pattern(int w, int h)
{
    glViewport(0, 0, w, h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, h / 2, w, h - h / 2);  /* GL's origin is bottom left: this is the top half */
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glScissor(0, 0, w, h / 2);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
}

static void expect_pixel(BBitmap *bitmap, int x, int y, unsigned int want, const char *what)
{
    char line[160];
    unsigned int got = bitmap_pixel(bitmap, x, y);
    snprintf(line, sizeof(line), "%s: (%d,%d) is %06x, want %06x", what, x, y, got, want);
    check(got == want, line);
}

/* The bound surface's bits, against what the config says. */
static void check_bits(EGLDisplay dpy, EGLConfig config, const char *what)
{
    GLint r = -1, a = -1, d = -1, s = -1;
    EGLint cr = -2, ca = -2, cd = -2, cs = -2;
    char line[200];
    glGetIntegerv(GL_RED_BITS, &r);
    glGetIntegerv(GL_ALPHA_BITS, &a);
    glGetIntegerv(GL_DEPTH_BITS, &d);
    glGetIntegerv(GL_STENCIL_BITS, &s);
    eglGetConfigAttrib(dpy, config, EGL_RED_SIZE, &cr);
    eglGetConfigAttrib(dpy, config, EGL_ALPHA_SIZE, &ca);
    eglGetConfigAttrib(dpy, config, EGL_DEPTH_SIZE, &cd);
    eglGetConfigAttrib(dpy, config, EGL_STENCIL_SIZE, &cs);
    snprintf(line, sizeof(line), "%s: red %d, alpha %d, depth %d, stencil %d bits; the config says %d, %d, %d, %d",
             what, r, a, d, s, cr, ca, cd, cs);
    check(r == cr && a == ca && d == cd && s == cs, line);
}

int main(void)
{
    BApplication app("application/x-vnd.renku-eglhookprobe");
    char line[256];

    EGLDisplay dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    check(dpy != EGL_NO_DISPLAY, "eglGetDisplay(EGL_DEFAULT_DISPLAY)");
    if (dpy == EGL_NO_DISPLAY) return failures;
    EGLint major = 0, minor = 0;
    bool init = eglInitialize(dpy, &major, &minor);
    snprintf(line, sizeof(line), "eglInitialize: EGL %d.%d, vendor %s", major, minor,
             init ? eglQueryString(dpy, EGL_VENDOR) : "-");
    check(init, line);
    if (!init) return failures;

    const char *exts = eglQueryString(dpy, EGL_EXTENSIONS);
    printf("INFO display extensions: %s\n", exts ? exts : "(none)");
    static const char *const required[] = {
        "EGL_KHR_create_context", "EGL_KHR_create_context_no_error", "EGL_KHR_no_config_context",
    };
    for (const char *name : required)
    {
        snprintf(line, sizeof(line), "%s (win32u requires it)", name);
        check(has_ext(exts, name), line);
    }
    printf("INFO EGL_KHR_surfaceless_context: %s\n", has_ext(exts, "EGL_KHR_surfaceless_context") ? "yes" : "no");

    EGLint count = 0;
    eglGetConfigs(dpy, NULL, 0, &count);
    EGLConfig configs[16];
    if (count > 16) count = 16;
    eglGetConfigs(dpy, configs, count, &count);
    check(count > 0, "eglGetConfigs gives a config");
    if (!count) return failures;
    for (int i = 0; i < count; i++)
    {
        EGLint id, r, g, b, a, d, s, type, render;
        eglGetConfigAttrib(dpy, configs[i], EGL_CONFIG_ID, &id);
        eglGetConfigAttrib(dpy, configs[i], EGL_RED_SIZE, &r);
        eglGetConfigAttrib(dpy, configs[i], EGL_GREEN_SIZE, &g);
        eglGetConfigAttrib(dpy, configs[i], EGL_BLUE_SIZE, &b);
        eglGetConfigAttrib(dpy, configs[i], EGL_ALPHA_SIZE, &a);
        eglGetConfigAttrib(dpy, configs[i], EGL_DEPTH_SIZE, &d);
        eglGetConfigAttrib(dpy, configs[i], EGL_STENCIL_SIZE, &s);
        eglGetConfigAttrib(dpy, configs[i], EGL_SURFACE_TYPE, &type);
        eglGetConfigAttrib(dpy, configs[i], EGL_RENDERABLE_TYPE, &render);
        printf("INFO config %d: id %d, rgba %d%d%d%d, depth %d, stencil %d, surface type %#x, renderable %#x\n",
               i, id, r, g, b, a, d, s, type, render);
    }

    check(eglBindAPI(EGL_OPENGL_API), "eglBindAPI(EGL_OPENGL_API)");

    /* What win32u asks for a core context (egldrv_context_create): no config, a version, the
     * core profile bit. */
    const EGLint core_attribs[] = {
        EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 5,
        EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE,
    };
    EGLContext core = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, core_attribs);
    snprintf(line, sizeof(line), "eglCreateContext(no config, 4.5 core) (error %#x)", core ? 0 : eglGetError());
    check(core != EGL_NO_CONTEXT, line);
    if (core && eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, core))
    {
        GLint mask = 0;
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &mask);
        snprintf(line, sizeof(line), "a 4.5 core request gives a core context: %s, profile mask %#x",
                 (const char *)glGetString(GL_VERSION), mask);
        check(mask & GL_CONTEXT_CORE_PROFILE_BIT, line);
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
    if (core) eglDestroyContext(dpy, core);

    EGLContext ctx = eglCreateContext(dpy, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, NULL);
    check(ctx != EGL_NO_CONTEXT, "eglCreateContext(no config, default)");
    if (!ctx) return failures;

    /* No surface at all: what win32u's internal contexts use. */
    check(eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx), "eglMakeCurrent with no surface");
    printf("INFO GL_VERSION %s, GL_RENDERER %s\n", (const char *)glGetString(GL_VERSION),
           (const char *)glGetString(GL_RENDERER));

    /* A window surface on a hook of our own. */
    ProbeHook *hook = new ProbeHook;
    EGLSurface surf = eglCreateWindowSurface(dpy, configs[0], (EGLNativeWindowType)(BitmapHook *)hook, NULL);
    snprintf(line, sizeof(line), "eglCreateWindowSurface on a BitmapHook (error %#x)", surf ? 0 : eglGetError());
    check(surf != EGL_NO_SURFACE, line);
    if (!surf) return failures;
    snprintf(line, sizeof(line), "SetBitmap(NULL) once at creation (%d), no frame yet (%d)", hook->nulls, hook->frames);
    check(hook->nulls == 1 && hook->frames == 0, line);

    check(eglMakeCurrent(dpy, surf, surf, ctx), "eglMakeCurrent on the window surface");
    check_bits(dpy, configs[0], "window surface");
    EGLint qw = 0, qh = 0;
    eglQuerySurface(dpy, surf, EGL_WIDTH, &qw);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &qh);
    printf("INFO eglQuerySurface: %dx%d (hook says 200x100)\n", qw, qh);

    draw_pattern(200, 100);
    check(eglSwapBuffers(dpy, surf), "eglSwapBuffers");
    BBitmap *first = hook->last;
    snprintf(line, sizeof(line), "a swap hands over one bitmap (%d)", hook->frames);
    check(hook->frames == 1 && first, line);
    if (!first) return failures;
    BRect bounds = first->Bounds();
    /* llvmpipe pads the bitmap; the frame is in its top-left corner. */
    snprintf(line, sizeof(line), "bitmap is %dx%d for a %ux%u frame, colour space %#x (B_RGB32 is %#x), %d bytes a row",
             bounds.IntegerWidth() + 1, bounds.IntegerHeight() + 1, hook->frame_width, hook->frame_height,
             (unsigned)first->ColorSpace(), (unsigned)B_RGB32, (int)first->BytesPerRow());
    check(bounds.IntegerWidth() + 1 >= 200 && bounds.IntegerHeight() + 1 >= 100 &&
          hook->frame_width == 200 && hook->frame_height == 100 &&
          first->ColorSpace() == B_RGB32 && first->BytesPerRow() >= 200 * 4, line);
    expect_pixel(first, 100, 2, 0x00ff00, "first frame, top row green");
    expect_pixel(first, 100, 97, 0xff0000, "first frame, bottom row red");
    expect_pixel(first, 0, 0, 0x00ff00, "first frame, top-left corner green");
    expect_pixel(first, 199, 99, 0xff0000, "first frame, bottom-right corner red");

    /* The next frame goes into the other buffer. */
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glFinish();
    expect_pixel(first, 100, 2, 0x00ff00, "first frame untouched while the next is drawn");
    check(eglSwapBuffers(dpy, surf), "second eglSwapBuffers");
    snprintf(line, sizeof(line), "second frame in another bitmap (%p, first %p)", (void *)hook->last, (void *)first);
    check(hook->frames == 2 && hook->last != first, line);
    expect_pixel(hook->last, 100, 50, 0x0000ff, "second frame blue");

    /* Resize through GetSize. Mesa reads it after each swap (update_size), so the frame after
     * that one has the new size. */
    hook->width = 320;
    hook->height = 240;
    draw_pattern(200, 100);
    eglSwapBuffers(dpy, surf);
    snprintf(line, sizeof(line), "the frame swapped as the size changes still has the old size (%ux%u)",
             hook->frame_width, hook->frame_height);
    check(hook->frame_width == 200 && hook->frame_height == 100, line);
    expect_pixel(hook->last, 199, 0, 0x00ff00, "that frame, top-right green");
    eglQuerySurface(dpy, surf, EGL_WIDTH, &qw);
    eglQuerySurface(dpy, surf, EGL_HEIGHT, &qh);
    printf("INFO eglQuerySurface after the size change: %dx%d\n", qw, qh);
    draw_pattern(320, 240);
    eglSwapBuffers(dpy, surf);
    bounds = hook->last->Bounds();
    snprintf(line, sizeof(line), "the next frame is 320x240 (%ux%u, in a %dx%d bitmap, %d bytes a row)",
             hook->frame_width, hook->frame_height, bounds.IntegerWidth() + 1, bounds.IntegerHeight() + 1,
             (int)hook->last->BytesPerRow());
    check(hook->frame_width == 320 && hook->frame_height == 240 &&
          bounds.IntegerWidth() + 1 >= 320 && bounds.IntegerHeight() + 1 >= 240, line);
    expect_pixel(hook->last, 319, 0, 0x00ff00, "resized frame, top-right green");
    expect_pixel(hook->last, 0, 239, 0xff0000, "resized frame, bottom-left red");

    /* BGLView's way: no surface current between frames (UnlockGL), the size changed while
     * unbound, then bound again (LockGL) and drawn. Making it current reads the new size. */
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    hook->width = 300;
    hook->height = 260;
    eglMakeCurrent(dpy, surf, surf, ctx);
    glViewport(0, 0, 300, 260);
    glClearColor(0, 0, 1, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    eglSwapBuffers(dpy, surf);
    bounds = hook->last->Bounds();
    snprintf(line, sizeof(line), "rebound after a resize, the next frame is 300x260 (%ux%u, in a %dx%d bitmap)",
             hook->frame_width, hook->frame_height, bounds.IntegerWidth() + 1, bounds.IntegerHeight() + 1);
    check(hook->frame_width == 300 && hook->frame_height == 260 &&
          bounds.IntegerWidth() + 1 >= 300 && bounds.IntegerHeight() + 1 >= 260, line);
    expect_pixel(hook->last, 290, 250, 0x0000ff, "that frame, bottom-right blue");

    /* Destroying the surface while it is current: Mesa keeps it until it is no longer current. */
    int nulls = hook->nulls;
    check(eglDestroySurface(dpy, surf), "eglDestroySurface while current");
    snprintf(line, sizeof(line), "no SetBitmap(NULL) while still current (%d more)", hook->nulls - nulls);
    check(hook->nulls == nulls, line);
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);
    snprintf(line, sizeof(line), "SetBitmap(NULL) once it is no longer current (%d more)", hook->nulls - nulls);
    check(hook->nulls == nulls + 1, line);
    delete hook;

    /* A surface that is not current goes at once. */
    hook = new ProbeHook;
    surf = eglCreateWindowSurface(dpy, configs[0], (EGLNativeWindowType)(BitmapHook *)hook, NULL);
    nulls = hook->nulls;
    eglDestroySurface(dpy, surf);
    snprintf(line, sizeof(line), "a surface never current: SetBitmap(NULL) at eglDestroySurface (%d more)", hook->nulls - nulls);
    check(hook->nulls == nulls + 1, line);
    delete hook;

    /* A pbuffer (wglCreatePbufferARB). */
    const EGLint pb_attribs[] = { EGL_WIDTH, 64, EGL_HEIGHT, 32, EGL_NONE };
    EGLSurface pb = eglCreatePbufferSurface(dpy, configs[0], pb_attribs);
    snprintf(line, sizeof(line), "eglCreatePbufferSurface 64x32 (error %#x)", pb ? 0 : eglGetError());
    check(pb != EGL_NO_SURFACE, line);
    if (pb && eglMakeCurrent(dpy, pb, pb, ctx))
    {
        unsigned char px[4] = { 0 };
        check_bits(dpy, configs[0], "pbuffer");
        glViewport(0, 0, 64, 32);
        glClearColor(0, 1, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glReadPixels(10, 10, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        snprintf(line, sizeof(line), "pbuffer cleared green reads back %02x%02x%02x", px[0], px[1], px[2]);
        check(px[0] == 0 && px[1] == 0xff && px[2] == 0, line);
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);
    }
    if (pb) eglDestroySurface(dpy, pb);

    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(dpy, ctx);
    eglTerminate(dpy);
    printf("eglhookprobe: %d failure(s)\n", failures);
    return failures;
}
