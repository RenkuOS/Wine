/* vkstallprobe: Vulkan surfaces of windows whose native looper is stuck (winerenku.drv).
 *
 * A Windows program, built like vkwin32probe.c:
 *   x86_64-w64-mingw32-gcc -O1 -Wall -I<Vulkan-Headers>/include -o vkstallprobe.exe vkstallprobe.c -lgdi32 -luser32
 * Run under Wine on RenkuOS, with loopstall (loopstall.cpp) and screencheck (screencheck.cpp)
 * reading what it prints:
 *   wine vkstallprobe.exe --screen | ./loopstall | ./screencheck
 * For the driver's warning to show as well: WINEDEBUG=warn+renkudrv.
 *
 * winerenku.drv puts a Vulkan surface's view in its window by asking the window's looper and
 * waiting up to a second for the answer (be_vk_view_attach, be_window.cpp). A looper that does
 * not answer in time leaves two cases that other probes never reach:
 *   - the retried attach: the view is not taken as being in the window, and the next update
 *     of the client surface, before every present, asks again;
 *   - the dropped message: the surface, or the whole window, goes while the attach is still
 *     waiting on the looper's port; the looper then finds no view with that id and must do
 *     nothing with it.
 * Here loopstall suspends the window's looper thread (STALL lines) for a few seconds, which
 * stands for a looper stuck in a slow handler. The probe knows when the stall begins and ends
 * by the file loopstall creates and deletes.
 *
 * Checks, on the first device (lavapipe):
 *   A. A surface made while the looper is stuck: making it waits out the attach's timeout;
 *      presents while stuck succeed (Mesa drops the frames of a view in no window); once the
 *      looper runs again, a present is quick and its frame is on the screen at the client
 *      area (green, red bottom half): the attach was asked again and taken.
 *   B. Surface, swapchain and window destroyed, in that order, while the looper is stuck.
 *   C. Window destroyed, then swapchain and surface, while the looper is stuck.
 *   After B and C the looper runs the messages left for views that have gone. Then a new
 *   window's surface still presents (blue on screen), and the process is still alive to say so.
 * PASS/FAIL per check; the exit status is the number of failures. Opens four windows over
 * about thirty seconds. The screen must show the desktop, as for screencheck. */

#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <string.h>

#define GLOBAL_FUNCS \
    X(vkCreateInstance)

#define INSTANCE_FUNCS \
    X(vkCreateDevice) \
    X(vkCreateWin32SurfaceKHR) \
    X(vkDestroyInstance) \
    X(vkDestroySurfaceKHR) \
    X(vkEnumeratePhysicalDevices) \
    X(vkGetDeviceProcAddr) \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)

#define DEVICE_FUNCS \
    X(vkAcquireNextImageKHR) \
    X(vkAllocateCommandBuffers) \
    X(vkAllocateMemory) \
    X(vkBeginCommandBuffer) \
    X(vkBindBufferMemory) \
    X(vkCmdClearColorImage) \
    X(vkCmdCopyBufferToImage) \
    X(vkCmdPipelineBarrier) \
    X(vkCreateBuffer) \
    X(vkCreateCommandPool) \
    X(vkCreateFence) \
    X(vkCreateSemaphore) \
    X(vkCreateSwapchainKHR) \
    X(vkDestroyBuffer) \
    X(vkDestroyCommandPool) \
    X(vkDestroyDevice) \
    X(vkDestroyFence) \
    X(vkDestroySemaphore) \
    X(vkDestroySwapchainKHR) \
    X(vkDeviceWaitIdle) \
    X(vkEndCommandBuffer) \
    X(vkFreeMemory) \
    X(vkGetBufferMemoryRequirements) \
    X(vkGetDeviceQueue) \
    X(vkGetSwapchainImagesKHR) \
    X(vkMapMemory) \
    X(vkQueuePresentKHR) \
    X(vkQueueSubmit) \
    X(vkQueueWaitIdle) \
    X(vkResetCommandBuffer) \
    X(vkResetFences) \
    X(vkUnmapMemory) \
    X(vkWaitForFences)

static PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr;
#define X(f) static PFN_##f f;
GLOBAL_FUNCS
INSTANCE_FUNCS
DEVICE_FUNCS
#undef X

static int failures, screen;

static void check(int ok, const char *what, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what, detail && *detail ? ": " : "", detail ? detail : "");
    if (!ok) failures++;
    fflush(stdout);
}

static const char *result_name(VkResult r)
{
    static char buf[32];
    switch (r)
    {
    case VK_SUCCESS: return "VK_SUCCESS";
    case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
    default: sprintf(buf, "VkResult %d", r); return buf;
    }
}

static double now(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER t;
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / freq.QuadPart;
}

static LRESULT CALLBACK vk_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) return 1;  /* Vulkan owns the client area */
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

static HWND create_toplevel(const char *title, int w, int h)
{
    RECT rect = { 0, 0, w, h };
    HWND hwnd;

    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA("vkstallprobe", title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 120, 120,
                         rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, NULL, NULL);
    pump(400);
    return hwnd;
}

/* The stall file: its DOS name, to wait on, and its Unix name, for loopstall. */
static char stall_dos[MAX_PATH], stall_unix[1024];

static int stall_file_exists(void)
{
    return GetFileAttributesA(stall_dos) != INVALID_FILE_ATTRIBUTES;
}

/* Asks loopstall to suspend the looper of the window titled title for ms milliseconds, and
 * waits until it has. */
static int stall(const char *title, int ms)
{
    DWORD end = GetTickCount() + 5000;

    DeleteFileA(stall_dos);
    printf("STALL %d %s %s\n", ms, stall_unix, title);
    fflush(stdout);
    while (!stall_file_exists())
    {
        if ((LONG)(GetTickCount() - end) >= 0) return 0;
        Sleep(10);
    }
    return 1;
}

/* Waits until loopstall has resumed the looper; then gives it time to run what queued up. */
static int wait_resumed(void)
{
    DWORD end = GetTickCount() + 15000;

    while (stall_file_exists())
    {
        if ((LONG)(GetTickCount() - end) >= 0) return 0;
        Sleep(10);
    }
    pump(500);
    return 1;
}

struct vk
{
    VkInstance instance;
    VkPhysicalDevice pdev;
    VkDevice device;
    uint32_t family;
    VkQueue queue;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkSemaphore rendered;
    VkFence fence;
    VkBuffer red;
    VkDeviceMemory red_mem;
};

struct chain
{
    HWND hwnd;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkExtent2D extent;
    uint32_t count;
    VkImage images[8];
};

static uint32_t memory_type(struct vk *vk, uint32_t bits, VkMemoryPropertyFlags flags)
{
    VkPhysicalDeviceMemoryProperties props;
    uint32_t i;

    vkGetPhysicalDeviceMemoryProperties(vk->pdev, &props);
    for (i = 0; i < props.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

/* A host buffer of opaque red, B8G8R8A8, big enough for half of a 1024x1024 image. */
static int make_red_buffer(struct vk *vk)
{
    const VkDeviceSize size = 1024 * 512 * 4;
    VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    VkMemoryAllocateInfo alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    VkMemoryRequirements reqs;
    uint32_t *p;
    VkDeviceSize i;

    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateBuffer(vk->device, &info, NULL, &vk->red) != VK_SUCCESS) return 0;
    vkGetBufferMemoryRequirements(vk->device, vk->red, &reqs);
    alloc.allocationSize = reqs.size;
    alloc.memoryTypeIndex = memory_type(vk, reqs.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX) return 0;
    if (vkAllocateMemory(vk->device, &alloc, NULL, &vk->red_mem) != VK_SUCCESS) return 0;
    vkBindBufferMemory(vk->device, vk->red, vk->red_mem, 0);
    if (vkMapMemory(vk->device, vk->red_mem, 0, size, 0, (void **)&p) != VK_SUCCESS) return 0;
    for (i = 0; i < size / 4; i++) p[i] = 0xffff0000;  /* A R G B as a uint32: B, G, R, A bytes */
    vkUnmapMemory(vk->device, vk->red_mem);
    return 1;
}

static VkResult make_surface(struct vk *vk, struct chain *c, HWND hwnd)
{
    VkWin32SurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };

    memset(c, 0, sizeof(*c));
    c->hwnd = hwnd;
    info.hinstance = GetModuleHandleA(NULL);
    info.hwnd = hwnd;
    return vkCreateWin32SurfaceKHR(vk->instance, &info, NULL, &c->surface);
}

static VkResult make_swapchain(struct vk *vk, struct chain *c)
{
    VkSwapchainCreateInfoKHR info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    VkSurfaceCapabilitiesKHR caps;
    VkResult r;

    if ((r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->pdev, c->surface, &caps))) return r;
    info.surface = c->surface;
    info.minImageCount = caps.minImageCount + 1;
    if (caps.maxImageCount && info.minImageCount > caps.maxImageCount) info.minImageCount = caps.maxImageCount;
    info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    info.imageExtent = caps.currentExtent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;

    if ((r = vkCreateSwapchainKHR(vk->device, &info, NULL, &c->swapchain)))
    {
        c->swapchain = VK_NULL_HANDLE;
        return r;
    }
    c->extent = caps.currentExtent;
    c->count = 8;
    return vkGetSwapchainImagesKHR(vk->device, c->swapchain, &c->count, c->images);
}

static void destroy_chain(struct vk *vk, struct chain *c)
{
    vkDeviceWaitIdle(vk->device);
    if (c->swapchain) vkDestroySwapchainKHR(vk->device, c->swapchain, NULL);
    if (c->surface) vkDestroySurfaceKHR(vk->instance, c->surface, NULL);
    c->swapchain = VK_NULL_HANDLE;
    c->surface = VK_NULL_HANDLE;
}

static void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };

    b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = to == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);
}

/* One frame: the whole image in r, g, b, and the bottom half red if split. Returns the
 * acquire's error, or the present's result; *seconds is how long the present took. */
static VkResult frame(struct vk *vk, struct chain *c, float r, float g, float b, int split, double *seconds)
{
    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VkClearColorValue color = { { r, g, b, 1.0f } };
    VkResult res, acquired;
    uint32_t index;
    VkImage image;
    double t0;

    if (seconds) *seconds = 0;
    acquired = vkAcquireNextImageKHR(vk->device, c->swapchain, 2000000000ull, VK_NULL_HANDLE, vk->fence, &index);
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) return acquired;
    vkWaitForFences(vk->device, 1, &vk->fence, VK_TRUE, UINT64_MAX);
    vkResetFences(vk->device, 1, &vk->fence);
    vkResetCommandBuffer(vk->cmd, 0);

    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(vk->cmd, &begin);
    image = c->images[index];
    barrier(vk->cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdClearColorImage(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    if (split)
    {
        VkBufferImageCopy copy;
        memset(&copy, 0, sizeof(copy));
        barrier(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageOffset.y = c->extent.height / 2;
        copy.imageExtent.width = c->extent.width;
        copy.imageExtent.height = c->extent.height - c->extent.height / 2;
        copy.imageExtent.depth = 1;
        vkCmdCopyBufferToImage(vk->cmd, vk->red, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    }
    barrier(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vkEndCommandBuffer(vk->cmd);

    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &vk->cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &vk->rendered;
    vkQueueSubmit(vk->queue, 1, &submit, VK_NULL_HANDLE);

    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &vk->rendered;
    present.swapchainCount = 1;
    present.pSwapchains = &c->swapchain;
    present.pImageIndices = &index;
    t0 = now();
    res = vkQueuePresentKHR(vk->queue, &present);
    if (seconds) *seconds = now() - t0;
    vkQueueWaitIdle(vk->queue);
    return res == VK_SUCCESS ? acquired : res;
}

static int load_instance(struct vk *vk)
{
#define X(f) if (!(f = (PFN_##f)vkGetInstanceProcAddr(vk->instance, #f))) { printf("      no %s\n", #f); return 0; }
    INSTANCE_FUNCS
#undef X
    return 1;
}

static int load_device(struct vk *vk)
{
#define X(f) if (!(f = (PFN_##f)vkGetDeviceProcAddr(vk->device, #f))) { printf("      no %s\n", #f); return 0; }
    DEVICE_FUNCS
#undef X
    return 1;
}

static int setup(struct vk *vk)
{
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    static const char *inst_exts[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
    static const char *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    float priority = 1.0f;
    VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkPhysicalDeviceProperties props;
    VkQueueFamilyProperties families[16];
    VkPhysicalDevice pdevs[8];
    HMODULE vulkan;
    uint32_t count;
    VkResult r;

    if (!(vulkan = LoadLibraryA("vulkan-1.dll"))) { check(0, "vulkan-1.dll loads", NULL); return 0; }
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)GetProcAddress(vulkan, "vkGetInstanceProcAddr");
#define X(f) f = (PFN_##f)vkGetInstanceProcAddr(NULL, #f);
    GLOBAL_FUNCS
#undef X

    app.pApplicationName = "vkstallprobe";
    app.apiVersion = VK_API_VERSION_1_1;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = inst_exts;
    r = vkCreateInstance(&ici, NULL, &vk->instance);
    check(r == VK_SUCCESS, "vkCreateInstance with VK_KHR_win32_surface", result_name(r));
    if (r != VK_SUCCESS || !load_instance(vk)) return 0;

    count = 8;
    r = vkEnumeratePhysicalDevices(vk->instance, &count, pdevs);
    if (r != VK_SUCCESS || !count) { check(0, "a physical device", result_name(r)); return 0; }
    vk->pdev = pdevs[0];
    vkGetPhysicalDeviceProperties(vk->pdev, &props);
    printf("      device: %s\n", props.deviceName);
    count = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(vk->pdev, &count, families);
    for (vk->family = 0; vk->family < count; vk->family++)
        if (families[vk->family].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    if (vk->family == count) { check(0, "a graphics queue family", NULL); return 0; }

    qci.queueFamilyIndex = vk->family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = dev_exts;
    r = vkCreateDevice(vk->pdev, &dci, NULL, &vk->device);
    check(r == VK_SUCCESS, "vkCreateDevice with VK_KHR_swapchain", result_name(r));
    if (r != VK_SUCCESS || !load_device(vk)) return 0;
    vkGetDeviceQueue(vk->device, vk->family, 0, &vk->queue);
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = vk->family;
    vkCreateCommandPool(vk->device, &pci, NULL, &vk->pool);
    cai.commandPool = vk->pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    vkAllocateCommandBuffers(vk->device, &cai, &vk->cmd);
    vkCreateSemaphore(vk->device, &sci, NULL, &vk->rendered);
    vkCreateFence(vk->device, &fci, NULL, &vk->fence);
    if (!make_red_buffer(vk)) { check(0, "a host buffer for the red half", NULL); return 0; }
    return 1;
}

/* The stall file's names, in the prefix's temporary directory. */
static int setup_stall_file(void)
{
    char *(CDECL *get_unix_name)(const WCHAR *);
    WCHAR dosW[MAX_PATH];
    char *unix_name;

    GetTempPathA(sizeof(stall_dos) - 40, stall_dos);
    sprintf(stall_dos + strlen(stall_dos), "vkstallprobe-%lu.stalled", GetCurrentProcessId());
    MultiByteToWideChar(CP_ACP, 0, stall_dos, -1, dosW, MAX_PATH);
    get_unix_name = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "wine_get_unix_file_name");
    if (!get_unix_name || !(unix_name = get_unix_name(dosW))) return 0;
    if (strlen(unix_name) >= sizeof(stall_unix) || strchr(unix_name, ' '))
    {
        printf("      the temporary directory's Unix path is too long or has a space: %s\n", unix_name);
        return 0;
    }
    strcpy(stall_unix, unix_name);
    HeapFree(GetProcessHeap(), 0, unix_name);
    printf("      stall file %s\n", stall_unix);
    return 1;
}

int main(int argc, char **argv)
{
    struct vk vk;
    struct chain c;
    WNDCLASSA wc;
    HWND hwnd;
    VkResult r, worst;
    char detail[256];
    double t0, took, longest;
    int presents, bad, stalled;

    screen = argc > 1 && !strcmp(argv[1], "--screen");
    memset(&vk, 0, sizeof(vk));
    setvbuf(stdout, NULL, _IONBF, 0);

    if (!setup(&vk)) return failures + 1;
    check(setup_stall_file(), "a stall file for loopstall", NULL);
    if (failures) return failures;

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = vk_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.lpszClassName = "vkstallprobe";
    RegisterClassA(&wc);

    /* A. The retried attach. */
    hwnd = create_toplevel("vkstallprobe A", 320, 240);
    stalled = stall("vkstallprobe A", 3000);
    check(stalled, "A: the window's looper is stuck (loopstall)", NULL);
    if (!stalled) return failures;
    t0 = now();
    r = make_surface(&vk, &c, hwnd);
    took = now() - t0;
    sprintf(detail, "%s, %.2f s", result_name(r), took);
    check(r == VK_SUCCESS, "A: a surface made while the looper is stuck", detail);
    if (r != VK_SUCCESS) return failures;
    check(took >= 0.9, "A: making it waited out the attach's timeout (about a second)", detail);
    r = make_swapchain(&vk, &c);
    sprintf(detail, "%s, %ux%u", result_name(r), c.extent.width, c.extent.height);
    check(r == VK_SUCCESS && c.extent.width == 320 && c.extent.height == 240,
          "A: a swapchain the client area's size while stuck", detail);
    if (r != VK_SUCCESS) return failures;
    presents = bad = 0;
    longest = 0;
    worst = VK_SUCCESS;
    while (stall_file_exists())
    {
        r = frame(&vk, &c, 0, 0, 1, 0, &took);
        presents++;
        if (took > longest) longest = took;
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { bad++; worst = r; }
    }
    sprintf(detail, "%d presents, %d failed (%s), the longest %.2f s", presents, bad, result_name(worst), longest);
    check(presents > 0 && !bad, "A: presents while the looper is stuck succeed", detail);
    check(wait_resumed(), "A: the looper runs again", NULL);
    r = frame(&vk, &c, 0, 1, 0, 1, &took);
    sprintf(detail, "%s, %.3f s", result_name(r), took);
    check(r == VK_SUCCESS, "A: a present after the stall", detail);
    check(took < 0.5, "A: it no longer waits for the looper", detail);
    r = frame(&vk, &c, 0, 1, 0, 1, &took);
    sprintf(detail, "%s, %.3f s", result_name(r), took);
    check(r == VK_SUCCESS, "A: another present after the stall", detail);
    pump(300);
    expect_screen(hwnd, c.extent.width / 2, c.extent.height / 4, 0x00ff00, "A: after the stall, top half green");
    expect_screen(hwnd, c.extent.width / 2, c.extent.height * 3 / 4, 0xff0000, "A: after the stall, bottom half red");
    expect_screen(hwnd, 2, 2, 0x00ff00, "A: after the stall, top-left corner green");
    expect_screen(hwnd, c.extent.width - 3, c.extent.height - 3, 0xff0000, "A: after the stall, bottom-right corner red");
    let_check();
    destroy_chain(&vk, &c);
    DestroyWindow(hwnd);
    pump(300);

    /* B. Surface, swapchain and window destroyed while the looper is stuck, surface first. */
    hwnd = create_toplevel("vkstallprobe B", 320, 240);
    stalled = stall("vkstallprobe B", 7000);
    check(stalled, "B: the window's looper is stuck (loopstall)", NULL);
    if (!stalled) return failures;
    r = make_surface(&vk, &c, hwnd);
    check(r == VK_SUCCESS, "B: a surface made while the looper is stuck", result_name(r));
    if (r == VK_SUCCESS)
    {
        r = make_swapchain(&vk, &c);
        check(r == VK_SUCCESS, "B: a swapchain while stuck", result_name(r));
        destroy_chain(&vk, &c);
    }
    DestroyWindow(hwnd);
    check(stall_file_exists(), "B: surface and window destroyed before the looper runs again", NULL);
    check(wait_resumed(), "B: the looper runs again, with messages for a view that has gone", NULL);

    /* C. The window destroyed first, then its swapchain and surface, while the looper is stuck. */
    hwnd = create_toplevel("vkstallprobe C", 320, 240);
    stalled = stall("vkstallprobe C", 7000);
    check(stalled, "C: the window's looper is stuck (loopstall)", NULL);
    if (!stalled) return failures;
    r = make_surface(&vk, &c, hwnd);
    check(r == VK_SUCCESS, "C: a surface made while the looper is stuck", result_name(r));
    if (r == VK_SUCCESS)
    {
        r = make_swapchain(&vk, &c);
        check(r == VK_SUCCESS, "C: a swapchain while stuck", result_name(r));
        DestroyWindow(hwnd);
        if (c.swapchain)
        {
            r = frame(&vk, &c, 0, 0, 1, 0, NULL);
            check(r < 0, "C: a present after the window is destroyed fails", result_name(r));
        }
        destroy_chain(&vk, &c);
    }
    else DestroyWindow(hwnd);
    check(stall_file_exists(), "C: window, swapchain and surface destroyed before the looper runs again", NULL);
    check(wait_resumed(), "C: the looper runs again, with messages for a view that has gone", NULL);

    /* After B and C: a new window's Vulkan surface still works. */
    hwnd = create_toplevel("vkstallprobe D", 320, 240);
    r = make_surface(&vk, &c, hwnd);
    check(r == VK_SUCCESS, "D: a surface on a new window afterwards", result_name(r));
    if (r == VK_SUCCESS)
    {
        r = make_swapchain(&vk, &c);
        check(r == VK_SUCCESS, "D: a swapchain", result_name(r));
        if (r == VK_SUCCESS)
        {
            r = frame(&vk, &c, 0, 0, 1, 0, &took);
            sprintf(detail, "%s, %.3f s", result_name(r), took);
            check(r == VK_SUCCESS && took < 0.5, "D: a quick present: blue", detail);
            pump(300);
            expect_screen(hwnd, c.extent.width / 2, c.extent.height / 2, 0x0000ff, "D: blue at its centre");
            expect_screen(hwnd, 2, 2, 0x0000ff, "D: blue at its top-left corner");
            let_check();
        }
        destroy_chain(&vk, &c);
    }
    DestroyWindow(hwnd);
    pump(200);

    vkDestroyBuffer(vk.device, vk.red, NULL);
    vkFreeMemory(vk.device, vk.red_mem, NULL);
    vkDestroyFence(vk.device, vk.fence, NULL);
    vkDestroySemaphore(vk.device, vk.rendered, NULL);
    vkDestroyCommandPool(vk.device, vk.pool, NULL);
    vkDestroyDevice(vk.device, NULL);
    vkDestroyInstance(vk.instance, NULL);
    check(1, "the process is still alive; device and instance destroyed", NULL);

    printf("%d failure(s)\n", failures);
    return failures;
}
