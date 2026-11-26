/* glviewprobe: does a native BGLView draw on the screen?
 *
 * g++ -O1 -Wall glviewprobe.cpp -o glviewprobe -lbe -lGL
 *
 * The OpenGL kit RenkuOS programs use (BGLView) comes from libglvnd's libGL, on Mesa's EGL
 * driver (src/HGL/GLView.cpp in libglvnd). This opens a window with a BGLView, gets its GL
 * strings, draws a pattern (top half green, bottom half red), and reads the pixels back from
 * the screen with BScreen::GetBitmap, as screencheck does, so orientation and colour order
 * are checked. Then it resizes the window, clears to blue, and checks a pixel in the part
 * that the resize added. PASS/FAIL per check; exit status = failures. Opens one window for
 * about two seconds. The screen must show the desktop: with the screensaver running every
 * pixel reads 000000. */

#include <Application.h>
#include <Bitmap.h>
#include <GLView.h>
#include <Screen.h>
#include <Window.h>

#include <GL/gl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int failures;

static void check(bool ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    fflush(stdout);
    if (!ok) failures++;
}

static unsigned int screen_pixel(BPoint p)
{
    BScreen screen;
    BRect rect(p.x, p.y, p.x, p.y);
    BBitmap *bitmap = NULL;
    unsigned int got = 0xffffffff;

    if (screen.GetBitmap(&bitmap, false, &rect) == B_OK)
    {
        const unsigned char *b = (const unsigned char *)bitmap->Bits();
        color_space space = bitmap->ColorSpace();
        if (space == B_RGB32 || space == B_RGBA32 || space == B_RGB24)
            got = (b[2] << 16) | (b[1] << 8) | b[0];  /* B, G, R(, X) in memory */
        else
            printf("      screen colour space %#x not handled\n", (unsigned)space);
        delete bitmap;
    }
    return got;
}

/* A view point, in screen coordinates. */
static BPoint on_screen(BWindow *window, BView *view, BPoint p)
{
    window->Lock();
    BPoint s = view->ConvertToScreen(p);
    window->Unlock();
    return s;
}

static void expect_pixel(BWindow *window, BView *view, BPoint p, unsigned int want, const char *what)
{
    BPoint s = on_screen(window, view, p);
    unsigned int got = screen_pixel(s);
    char line[200];
    snprintf(line, sizeof(line), "screen: %s: view (%.0f,%.0f) = screen (%.0f,%.0f) is %06x, want %06x",
             what, p.x, p.y, s.x, s.y, got, want);
    check(got == want, line);
}

static void view_size(BWindow *window, BView *view, int *w, int *h)
{
    window->Lock();
    BRect b = view->Bounds();
    window->Unlock();
    *w = b.IntegerWidth() + 1;
    *h = b.IntegerHeight() + 1;
}

static int32 test_thread(void *arg)
{
    BWindow *window = new BWindow(BRect(100, 100, 299, 299), "glviewprobe", B_TITLED_WINDOW,
                                  B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS);
    BGLView *view = new BGLView(window->Bounds(), "gl", B_FOLLOW_ALL_SIDES, 0,
                                BGL_RGB | BGL_DOUBLE | BGL_DEPTH);
    window->AddChild(view);
    window->Show();
    usleep(500000);

    int w, h;
    view_size(window, view, &w, &h);

    view->LockGL();
    const char *version = (const char *)glGetString(GL_VERSION);
    const char *renderer = (const char *)glGetString(GL_RENDERER);
    printf("      GL_VERSION  : %s\n      GL_RENDERER : %s\n", version ? version : "(null)",
           renderer ? renderer : "(null)");
    check(version && renderer, "GL strings through BGLView");

    /* GL's origin is bottom left: the top half of the view is y >= h/2 in GL. */
    glViewport(0, 0, w, h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, h / 2, w, h - h / 2);
    glClearColor(0.0f, 1.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glScissor(0, 0, w, h / 2);
    glClearColor(1.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    view->SwapBuffers();
    check(glGetError() == GL_NO_ERROR, "no GL error after drawing");
    view->UnlockGL();
    usleep(500000);

    expect_pixel(window, view, BPoint(w / 2, h / 4), 0x00ff00, "top half green");
    expect_pixel(window, view, BPoint(w / 2, 3 * h / 4), 0xff0000, "bottom half red");
    expect_pixel(window, view, BPoint(2, 2), 0x00ff00, "top-left corner green");
    expect_pixel(window, view, BPoint(w - 3, h - 3), 0xff0000, "bottom-right corner red");

    /* Resize: the frame grows to 300x260; draw blue and check the added area. */
    window->Lock();
    window->ResizeTo(299, 259);
    window->Unlock();
    usleep(500000);
    view_size(window, view, &w, &h);
    char line[64];
    snprintf(line, sizeof(line), "view resized to %dx%d", w, h);
    check(w == 300 && h == 260, line);

    view->LockGL();
    glViewport(0, 0, w, h);
    glClearColor(0.0f, 0.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    view->SwapBuffers();
    view->UnlockGL();
    usleep(500000);

    expect_pixel(window, view, BPoint(w - 10, h - 10), 0x0000ff, "after resize, added area blue");
    expect_pixel(window, view, BPoint(10, 10), 0x0000ff, "after resize, top-left blue");

    window->Lock();
    window->Quit();
    be_app->PostMessage(B_QUIT_REQUESTED);
    return 0;
}

class App : public BApplication
{
public:
    App() : BApplication("application/x-vnd.renku-glviewprobe") {}
    void ReadyToRun()
    {
        resume_thread(spawn_thread(test_thread, "glviewprobe test", B_NORMAL_PRIORITY, NULL));
    }
};

int main(void)
{
    App app;
    app.Run();
    printf("glviewprobe: %d failure(s)\n", failures);
    return failures;
}
