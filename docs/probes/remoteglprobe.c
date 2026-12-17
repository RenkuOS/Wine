/* remoteglprobe: a window drawn by another process, as Chromium's GPU process draws into its
 * browser's window (docs/REMOTE-SURFACE-PLAN.md).
 *
 * A Windows program:
 *   x86_64-w64-mingw32-gcc -O1 -Wall -o remoteglprobe.exe remoteglprobe.c -lopengl32 -ld3d11 -lgdi32 -luser32
 * Run under Wine, on RenkuOS with screencheck (screencheck.cpp) reading what it prints:
 *   wine remoteglprobe.exe --screen [--d3d11] | ./screencheck
 * Without --screen only the checks Win32 itself can make are run.
 *
 * The program runs twice. The first process (the owner) makes a top-level window with a child
 * window in it, then starts itself again with the child's handle (the renderer). The renderer
 * draws into that child window from outside and presents a few frames: with OpenGL, top half
 * green and bottom half red (it reads the pattern back with glReadPixels first); with --d3d11,
 * a Direct3D 11 swap chain on the child window cleared to green (wined3d, or DXVK when the
 * prefix has it). The owner then prints the screen points and colours it expects for
 * screencheck, covers its window with another top-level window, uncovers it, and expects the
 * same again, with no new frame: the window must keep its last frame, as on Windows. PASS/FAIL
 * per check, from both processes; the exit status is the owner's failures plus the
 * renderer's. */

#define COBJMACROS
#include <windows.h>
#include <GL/gl.h>
#include <initguid.h>
#include <d3d11.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GL_SCISSOR_TEST_ 0x0C11

static int failures, screen;

static void check(int ok, const char *what, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what, detail && *detail ? ": " : "", detail ? detail : "");
    if (!ok) failures++;
    fflush(stdout);
}

static void info(const char *fmt, const char *arg)
{
    printf("INFO  ");
    printf(fmt, arg);
    printf("\n");
    fflush(stdout);
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) return 1;  /* the renderer owns the client area */
    if (msg == WM_PAINT)
    {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);  /* validate only, as Chromium's window does */
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;
    do
    {
        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        Sleep(10);
    } while ((LONG)(GetTickCount() - end) < 0);
}

/* Waits for an object while handling messages: the renderer may need this process's windows
 * to answer (and with the driver's forwarding, this process shows its frames). */
static BOOL wait_pumping(HANDLE object, DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    for (;;)
    {
        LONG left = (LONG)(end - GetTickCount());
        DWORD ret;
        MSG msg;

        if (left <= 0) return FALSE;
        ret = MsgWaitForMultipleObjects(1, &object, FALSE, left, QS_ALLINPUT);
        if (ret == WAIT_OBJECT_0) return TRUE;
        if (ret != WAIT_OBJECT_0 + 1) return FALSE;
        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    }
}

static void expect_screen(HWND hwnd, int x, int y, unsigned int want, const char *what)
{
    POINT pt = { x, y };
    if (!screen) return;
    ClientToScreen(hwnd, &pt);
    printf("SCREEN %ld %ld %06x %s\n", pt.x, pt.y, want, what);
    fflush(stdout);
}

static void let_check(void)
{
    if (screen) pump(700);
}

static void event_names(DWORD owner, char *ready, char *quit)
{
    sprintf(ready, "remoteglprobe-ready-%lu", (unsigned long)owner);
    sprintf(quit, "remoteglprobe-quit-%lu", (unsigned long)owner);
}

/**********************************************************************
 *          the renderer
 */
static int set_format(HDC hdc)
{
    PIXELFORMATDESCRIPTOR pfd = { sizeof(pfd), 1 };
    int pf;

    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.cStencilBits = 8;
    if (!(pf = ChoosePixelFormat(hdc, &pfd))) return 0;
    DescribePixelFormat(hdc, pf, sizeof(pfd), &pfd);
    if (!SetPixelFormat(hdc, pf, &pfd)) return 0;
    return pf;
}

/* Top half green, bottom half red, by clear + scissor. */
static void draw_pattern(int width, int height)
{
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST_);
    glClearColor(1, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST_);
    glScissor(0, height / 2, width, height - height / 2);  /* GL's y runs upwards */
    glClearColor(0, 1, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST_);
}

static void render_gl(HWND hwnd, int width, int height)
{
    unsigned char top[4] = {0}, bottom[4] = {0};
    char detail[128];
    HGLRC ctx = NULL;
    HDC hdc;
    int i;

    hdc = GetDC(hwnd);
    check(hdc != NULL, "renderer: GetDC on the other process's window", NULL);
    if (!hdc) return;
    check(set_format(hdc) != 0, "renderer: SetPixelFormat", NULL);
    if ((ctx = wglCreateContext(hdc)) && wglMakeCurrent(hdc, ctx))
    {
        check(1, "renderer: GL context current on the window", NULL);
        info("renderer: GL_RENDERER %s", (const char *)glGetString(GL_RENDERER));
        draw_pattern(width, height);
        glReadPixels(width / 2, height * 3 / 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, top);
        glReadPixels(width / 2, height / 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, bottom);
        snprintf(detail, sizeof(detail), "top %02x%02x%02x, bottom %02x%02x%02x",
                 top[0], top[1], top[2], bottom[0], bottom[1], bottom[2]);
        check(top[0] == 0 && top[1] == 0xff && top[2] == 0 && bottom[0] == 0xff && bottom[1] == 0 && bottom[2] == 0,
              "renderer: the pattern, read back", detail);
        for (i = 0; i < 3; i++)
        {
            draw_pattern(width, height);
            check(SwapBuffers(hdc), "renderer: SwapBuffers", NULL);
            Sleep(50);
        }
        glFinish();
    }
    else check(0, "renderer: GL context current on the window", NULL);

    wglMakeCurrent(NULL, NULL);
    if (ctx) wglDeleteContext(ctx);
    ReleaseDC(hwnd, hdc);
}

static void render_d3d11(HWND hwnd, int width, int height, HANDLE quit)
{
    static const float green[4] = { 0.0f, 1.0f, 0.0f, 1.0f };
    DXGI_SWAP_CHAIN_DESC desc;
    IDXGISwapChain *swapchain = NULL;
    ID3D11Device *device = NULL;
    ID3D11DeviceContext *context = NULL;
    ID3D11Texture2D *buffer = NULL;
    ID3D11RenderTargetView *view = NULL;
    char detail[64];
    HRESULT hr;
    int i;

    memset(&desc, 0, sizeof(desc));
    desc.BufferDesc.Width = width;
    desc.BufferDesc.Height = height;
    desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.OutputWindow = hwnd;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                       &desc, &swapchain, &device, NULL, &context);
    snprintf(detail, sizeof(detail), "hr %#lx", (unsigned long)hr);
    check(SUCCEEDED(hr), "renderer: D3D11 device and swap chain on the other process's window", detail);
    if (FAILED(hr)) return;

    hr = IDXGISwapChain_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&buffer);
    if (SUCCEEDED(hr)) hr = ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)buffer, NULL, &view);
    snprintf(detail, sizeof(detail), "hr %#lx", (unsigned long)hr);
    check(SUCCEEDED(hr), "renderer: render target view", detail);
    if (SUCCEEDED(hr))
    {
        for (i = 0; i < 3; i++)
        {
            ID3D11DeviceContext_ClearRenderTargetView(context, view, green);
            hr = IDXGISwapChain_Present(swapchain, 0, 0);
            snprintf(detail, sizeof(detail), "hr %#lx", (unsigned long)hr);
            check(SUCCEEDED(hr), "renderer: Present", detail);
            Sleep(50);
        }
    }
    /* The swap chain stays until the owner is done: releasing it may clear the window. */
    WaitForSingleObject(quit, 60000);

    if (view) ID3D11RenderTargetView_Release(view);
    if (buffer) ID3D11Texture2D_Release(buffer);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    IDXGISwapChain_Release(swapchain);
}

static int renderer(HWND hwnd, DWORD owner, int d3d11)
{
    char ready_name[64], quit_name[64], detail[64];
    HANDLE ready, quit;
    DWORD pid = 0;
    RECT rect;

    event_names(owner, ready_name, quit_name);
    ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, ready_name);
    quit = OpenEventA(SYNCHRONIZE, FALSE, quit_name);
    check(ready && quit, "renderer: the owner's events", NULL);
    if (!ready || !quit) return failures;

    GetWindowThreadProcessId(hwnd, &pid);
    snprintf(detail, sizeof(detail), "window pid %lu, ours %lu", (unsigned long)pid, (unsigned long)GetCurrentProcessId());
    check(pid == owner && pid != GetCurrentProcessId(), "renderer: the window is the other process's", detail);
    GetClientRect(hwnd, &rect);

    if (d3d11)
    {
        SetEvent(ready);  /* signalled before the wait inside */
        render_d3d11(hwnd, rect.right, rect.bottom, quit);
    }
    else
    {
        render_gl(hwnd, rect.right, rect.bottom);
        SetEvent(ready);
        WaitForSingleObject(quit, 60000);
    }
    return failures;
}

/**********************************************************************
 *          the owner
 */
static HWND create_cover(const RECT *over)
{
    WNDCLASSA wc = {0};

    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hbrBackground = CreateSolidBrush(RGB(255, 0, 255));
    wc.lpszClassName = "remoteglprobe-cover";
    RegisterClassA(&wc);
    return CreateWindowExA(WS_EX_TOPMOST, "remoteglprobe-cover", "remoteglprobe cover", WS_POPUP | WS_VISIBLE,
                           over->left - 20, over->top - 20, over->right - over->left + 40,
                           over->bottom - over->top + 40, NULL, NULL, wc.hInstance, NULL);
}

static void expect_frame(HWND child, int width, int height, int d3d11, const char *when)
{
    char what[128];

    if (d3d11)
    {
        snprintf(what, sizeof(what), "the child shows the frame %s (centre green)", when);
        expect_screen(child, width / 2, height / 2, 0x00ff00, what);
        return;
    }
    snprintf(what, sizeof(what), "the child shows the frame %s (top green)", when);
    expect_screen(child, width / 2, height / 4, 0x00ff00, what);
    snprintf(what, sizeof(what), "the child shows the frame %s (bottom red)", when);
    expect_screen(child, width / 2, height * 3 / 4, 0xff0000, what);
}

static int owner(const char *self, int d3d11)
{
    char ready_name[64], quit_name[64], cmd[MAX_PATH + 64], detail[64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE ready, quit;
    HWND top, child, cover;
    DWORD code = 1;
    WNDCLASSA wc = {0};
    RECT rect;
    const int cw = 240, ch = 160;

    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hbrBackground = GetStockObject(GRAY_BRUSH);
    wc.lpszClassName = "remoteglprobe-top";
    RegisterClassA(&wc);
    wc.lpfnWndProc = wndproc;
    wc.hbrBackground = NULL;
    wc.lpszClassName = "remoteglprobe-child";
    RegisterClassA(&wc);

    top = CreateWindowA("remoteglprobe-top", "remoteglprobe", WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_CLIPCHILDREN,
                        120, 120, 400, 300, NULL, NULL, wc.hInstance, NULL);
    child = CreateWindowA("remoteglprobe-child", NULL, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                          40, 40, cw, ch, top, NULL, wc.hInstance, NULL);
    check(top && child, "owner: a top-level window with a child", NULL);
    if (!top || !child) return failures;
    pump(500);

    event_names(GetCurrentProcessId(), ready_name, quit_name);
    ready = CreateEventA(NULL, TRUE, FALSE, ready_name);
    quit = CreateEventA(NULL, TRUE, FALSE, quit_name);

    snprintf(cmd, sizeof(cmd), "\"%s\" --render %llu %lu%s", self, (unsigned long long)(ULONG_PTR)child,
             (unsigned long)GetCurrentProcessId(), d3d11 ? " --d3d11" : "");
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi))
    {
        check(0, "owner: start the renderer", NULL);
        return failures;
    }

    check(wait_pumping(ready, 30000), "owner: the renderer presented", NULL);
    pump(500);  /* forwarded frames, if any, are handled here */
    expect_frame(child, cw, ch, d3d11, "after the renderer presented");
    let_check();

    /* Cover the window and uncover it, as switching to another program and back does. No new
     * frame comes: the last one has to stay. */
    GetWindowRect(top, &rect);
    cover = create_cover(&rect);
    pump(600);
    DestroyWindow(cover);
    pump(600);
    expect_frame(child, cw, ch, d3d11, "after being covered and uncovered");
    let_check();

    SetEvent(quit);
    WaitForSingleObject(pi.hProcess, 30000);
    GetExitCodeProcess(pi.hProcess, &code);
    snprintf(detail, sizeof(detail), "%lu failure(s)", (unsigned long)code);
    check(code == 0, "owner: the renderer's checks", detail);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    DestroyWindow(top);
    return failures;
}

int main(int argc, char **argv)
{
    int d3d11 = 0, i;
    char self[MAX_PATH];

    for (i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--screen")) screen = 1;
        else if (!strcmp(argv[i], "--d3d11")) d3d11 = 1;
    }
    if (argc >= 4 && !strcmp(argv[1], "--render"))
        return renderer((HWND)(ULONG_PTR)_strtoui64(argv[2], NULL, 10), strtoul(argv[3], NULL, 10), d3d11);

    GetModuleFileNameA(NULL, self, sizeof(self));
    return owner(self, d3d11);
}
