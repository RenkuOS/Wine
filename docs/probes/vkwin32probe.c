/* vkwin32probe: Vulkan in Win32 windows through winerenku.drv (step E of VULKAN-PLAN.md,
 * gates V1 and V6).
 *
 * A Windows program, built with a Windows compiler and the Khronos Vulkan headers:
 *   x86_64-w64-mingw32-gcc -O1 -Wall -I<Vulkan-Headers>/include -o vkwin32probe.exe vkwin32probe.c -lgdi32 -luser32
 * vulkan-1.dll is loaded at run time, so no import library is needed. Run under Wine on RenkuOS,
 * with screencheck (screencheck.cpp) reading what it prints:
 *   wine vkwin32probe.exe --screen | ./screencheck
 * Without --screen only the checks Vulkan itself can make are run.
 *
 * The driver shows a Vulkan surface's frames in a native view of its own, which Mesa hands
 * each frame; nothing Win32 can read sees them, so for those the probe prints the screen point
 * and the colour it expects ("SCREEN x y rrggbb what") and screencheck reads the screen.
 *
 * Checks, on the first device (lavapipe), drawing with transfer commands only (green, with a
 * red bottom half; blue):
 *   - the instance offers VK_KHR_win32_surface, and not the host's VK_RENKU_surface;
 *   - a surface for a top-level window: presentation support, its extent (the client area),
 *     formats and present modes; a FIFO swapchain; colours, orientation and placement on
 *     screen; FIFO pacing (60 presents against the display's refresh rate);
 *   - a surface for a child window inside a top-level one painted with GDI (a plug-in editor's
 *     shape): the frame is at the child's place, and the parent's GDI drawing around it;
 *   - a resize: a present reports VK_SUBOPTIMAL_KHR, the surface reports the new size, and a
 *     swapchain recreated with oldSwapchain fills the new size;
 *   - a minimize and restore: the frame is back with a present after the restore;
 *   - the window destroyed before its swapchain: a present fails with an error rather than
 *     crashing, and the swapchain and surface can still be destroyed.
 * PASS/FAIL per check; the exit status is the number of failures. Opens two windows for about
 * five seconds. The screen must show the desktop, as for screencheck. */

#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <windows.h>
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <string.h>

#define GLOBAL_FUNCS \
    X(vkCreateInstance) \
    X(vkEnumerateInstanceExtensionProperties)

#define INSTANCE_FUNCS \
    X(vkCreateDevice) \
    X(vkCreateWin32SurfaceKHR) \
    X(vkDestroyInstance) \
    X(vkDestroySurfaceKHR) \
    X(vkEnumerateDeviceExtensionProperties) \
    X(vkEnumeratePhysicalDevices) \
    X(vkGetDeviceProcAddr) \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) \
    X(vkGetPhysicalDeviceWin32PresentationSupportKHR)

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
    case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
    default: sprintf(buf, "VkResult %d", r); return buf;
    }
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

/* After the expectations are printed: gives screencheck time to read the screen before
 * anything changes. */
static void let_check(void)
{
    if (screen) pump(700);
}

static HWND create_toplevel(const char *class, const char *title, int w, int h)
{
    RECT rect = { 0, 0, w, h };
    HWND hwnd;

    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    hwnd = CreateWindowA(class, title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 120, 120,
                         rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, NULL, NULL);
    pump(400);
    return hwnd;
}

static void resize_client(HWND hwnd, int w, int h)
{
    RECT rect = { 0, 0, w, h };
    AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(hwnd, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER);
    pump(400);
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

static VkResult make_swapchain(struct vk *vk, struct chain *c, VkPresentModeKHR mode)
{
    VkSwapchainCreateInfoKHR info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    VkSwapchainKHR old = c->swapchain;
    VkSurfaceCapabilitiesKHR caps;
    VkResult r;

    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->pdev, c->surface, &caps);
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
    info.presentMode = mode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;

    r = vkCreateSwapchainKHR(vk->device, &info, NULL, &c->swapchain);
    if (old) vkDestroySwapchainKHR(vk->device, old, NULL);
    if (r != VK_SUCCESS)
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
 * acquire's error, or the present's result. */
static VkResult frame(struct vk *vk, struct chain *c, float r, float g, float b, int split)
{
    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    VkClearColorValue color = { { r, g, b, 1.0f } };
    VkResult res, acquired;
    uint32_t index;
    VkImage image;

    /* Acquired with the fence: the image is free once it signals. */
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
    res = vkQueuePresentKHR(vk->queue, &present);
    /* The semaphore is free again, and the command buffer, once the queue is idle. */
    vkQueueWaitIdle(vk->queue);
    return res == VK_SUCCESS ? acquired : res;
}

static int has_extension(const VkExtensionProperties *exts, uint32_t count, const char *name)
{
    uint32_t i;
    for (i = 0; i < count; i++) if (!strcmp(exts[i].extensionName, name)) return 1;
    return 0;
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

static void check_split(HWND hwnd, VkExtent2D e, const char *when)
{
    char what[128];
    sprintf(what, "%s: top half green", when);
    expect_screen(hwnd, e.width / 2, e.height / 4, 0x00ff00, what);
    sprintf(what, "%s: bottom half red", when);
    expect_screen(hwnd, e.width / 2, e.height * 3 / 4, 0xff0000, what);
    sprintf(what, "%s: top-left corner green", when);
    expect_screen(hwnd, 2, 2, 0x00ff00, what);
    sprintf(what, "%s: bottom-right corner red", when);
    expect_screen(hwnd, e.width - 3, e.height - 3, 0xff0000, what);
    let_check();
}

int main(int argc, char **argv)
{
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    static const char *inst_exts[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
    static const char *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    VkExtensionProperties exts[512];
    VkPhysicalDevice pdevs[8];
    VkPhysicalDeviceProperties props;
    VkQueueFamilyProperties families[16];
    VkSurfaceCapabilitiesKHR caps;
    VkSurfaceFormatKHR formats[64];
    VkPresentModeKHR modes[16];
    struct vk vk;
    struct chain top, child;
    WNDCLASSA wc;
    HMODULE vulkan;
    HWND hwnd, parent, panel;
    uint32_t count, i;
    VkBool32 supported;
    VkResult r;
    char detail[256];
    int found, hz, frames;
    LARGE_INTEGER freq, t0, t1;
    DEVMODEA mode;
    double seconds, want;

    screen = argc > 1 && !strcmp(argv[1], "--screen");
    memset(&vk, 0, sizeof(vk));
    setvbuf(stdout, NULL, _IONBF, 0);

    /* The loader and instance. */
    vulkan = LoadLibraryA("vulkan-1.dll");
    check(vulkan != NULL, "vulkan-1.dll loads", NULL);
    if (!vulkan) return failures;
    vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)GetProcAddress(vulkan, "vkGetInstanceProcAddr");
#define X(f) f = (PFN_##f)vkGetInstanceProcAddr(NULL, #f);
    GLOBAL_FUNCS
#undef X

    count = 512;
    r = vkEnumerateInstanceExtensionProperties(NULL, &count, exts);
    check(r == VK_SUCCESS, "instance extensions", result_name(r));
    check(has_extension(exts, count, VK_KHR_SURFACE_EXTENSION_NAME), "instance offers VK_KHR_surface", NULL);
    check(has_extension(exts, count, VK_KHR_WIN32_SURFACE_EXTENSION_NAME), "instance offers VK_KHR_win32_surface", NULL);
    check(!has_extension(exts, count, "VK_RENKU_surface"), "the host's VK_RENKU_surface stays hidden", NULL);

    app.pApplicationName = "vkwin32probe";
    app.apiVersion = VK_API_VERSION_1_1;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = inst_exts;
    r = vkCreateInstance(&ici, NULL, &vk.instance);
    check(r == VK_SUCCESS, "vkCreateInstance with VK_KHR_win32_surface", result_name(r));
    if (r != VK_SUCCESS || !load_instance(&vk)) return failures + 1;

    /* The device. */
    count = 8;
    r = vkEnumeratePhysicalDevices(vk.instance, &count, pdevs);
    check(r == VK_SUCCESS && count > 0, "a physical device", result_name(r));
    if (!count) return failures;
    vk.pdev = pdevs[0];
    vkGetPhysicalDeviceProperties(vk.pdev, &props);
    printf("      device: %s\n", props.deviceName);
    count = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(vk.pdev, &count, families);
    for (vk.family = 0; vk.family < count; vk.family++)
        if (families[vk.family].queueFlags & VK_QUEUE_GRAPHICS_BIT) break;
    check(vk.family < count, "a graphics queue family", NULL);
    check(vkGetPhysicalDeviceWin32PresentationSupportKHR(vk.pdev, vk.family),
          "vkGetPhysicalDeviceWin32PresentationSupportKHR", NULL);
    count = 512;
    vkEnumerateDeviceExtensionProperties(vk.pdev, NULL, &count, exts);
    check(has_extension(exts, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME), "device offers VK_KHR_swapchain", NULL);
    {
        float priority = 1.0f;
        VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
        VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        VkSemaphoreCreateInfo sci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };

        qci.queueFamilyIndex = vk.family;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = dev_exts;
        r = vkCreateDevice(vk.pdev, &dci, NULL, &vk.device);
        check(r == VK_SUCCESS, "vkCreateDevice with VK_KHR_swapchain", result_name(r));
        if (r != VK_SUCCESS || !load_device(&vk)) return failures + 1;
        vkGetDeviceQueue(vk.device, vk.family, 0, &vk.queue);
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = vk.family;
        vkCreateCommandPool(vk.device, &pci, NULL, &vk.pool);
        cai.commandPool = vk.pool;
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        vkAllocateCommandBuffers(vk.device, &cai, &vk.cmd);
        vkCreateSemaphore(vk.device, &sci, NULL, &vk.rendered);
        vkCreateFence(vk.device, &fci, NULL, &vk.fence);
        check(make_red_buffer(&vk), "a host buffer for the red half", NULL);
    }

    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = vk_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.lpszClassName = "vkwin32probe";
    RegisterClassA(&wc);
    wc.lpfnWndProc = DefWindowProcA;
    wc.hbrBackground = CreateSolidBrush(RGB(255, 255, 0));
    wc.lpszClassName = "vkwin32probe_parent";
    RegisterClassA(&wc);

    /* A top-level window. */
    hwnd = create_toplevel("vkwin32probe", "vkwin32probe", 320, 240);
    r = make_surface(&vk, &top, hwnd);
    check(r == VK_SUCCESS, "vkCreateWin32SurfaceKHR for a top-level window", result_name(r));
    if (r != VK_SUCCESS) return failures;
    supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(vk.pdev, vk.family, top.surface, &supported);
    check(supported, "the queue family presents to the surface", NULL);
    r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk.pdev, top.surface, &caps);
    sprintf(detail, "%s, %ux%u, images %u..%u", result_name(r), caps.currentExtent.width, caps.currentExtent.height,
            caps.minImageCount, caps.maxImageCount);
    check(r == VK_SUCCESS && caps.currentExtent.width == 320 && caps.currentExtent.height == 240,
          "the surface's extent is the client area", detail);
    count = 64;
    vkGetPhysicalDeviceSurfaceFormatsKHR(vk.pdev, top.surface, &count, formats);
    for (i = found = 0; i < count; i++)
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) found = 1;
    sprintf(detail, "%u formats", count);
    check(found, "B8G8R8A8_UNORM, SRGB_NONLINEAR", detail);
    count = 16;
    vkGetPhysicalDeviceSurfacePresentModesKHR(vk.pdev, top.surface, &count, modes);
    for (i = found = 0; i < count; i++) if (modes[i] == VK_PRESENT_MODE_FIFO_KHR) found = 1;
    sprintf(detail, "%u modes", count);
    check(found, "FIFO present mode", detail);

    r = make_swapchain(&vk, &top, VK_PRESENT_MODE_FIFO_KHR);
    sprintf(detail, "%s, %u images", result_name(r), top.count);
    check(r == VK_SUCCESS, "a FIFO swapchain", detail);
    if (r != VK_SUCCESS) return failures;
    r = frame(&vk, &top, 0, 1, 0, 1);
    check(r == VK_SUCCESS, "present: green, red bottom half", result_name(r));
    pump(300);
    check_split(hwnd, top.extent, "top-level");

    /* FIFO pacing. */
    memset(&mode, 0, sizeof(mode));
    mode.dmSize = sizeof(mode);
    hz = EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ?
         mode.dmDisplayFrequency : 60;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    for (frames = 0; frames < 60; frames++)
        if ((r = frame(&vk, &top, 0, 1, 0, 1)) != VK_SUCCESS) break;
    QueryPerformanceCounter(&t1);
    seconds = (double)(t1.QuadPart - t0.QuadPart) / freq.QuadPart;
    want = 60.0 / hz;
    sprintf(detail, "%d presents in %.3f s at %d Hz (%.3f s expected), %s", frames, seconds, hz, want, result_name(r));
    check(frames == 60 && seconds > want * 0.8 && seconds < want * 1.5, "FIFO paces presents to the refresh rate", detail);

    /* A child window in a top-level one painted with GDI: a plug-in editor's shape. */
    parent = create_toplevel("vkwin32probe_parent", "vkwin32probe parent", 300, 200);
    panel = CreateWindowA("vkwin32probe", "", WS_CHILD | WS_VISIBLE, 50, 40, 160, 100, parent, NULL, NULL, NULL);
    pump(300);
    r = make_surface(&vk, &child, panel);
    check(r == VK_SUCCESS, "vkCreateWin32SurfaceKHR for a child window", result_name(r));
    if (r == VK_SUCCESS)
    {
        r = make_swapchain(&vk, &child, VK_PRESENT_MODE_FIFO_KHR);
        sprintf(detail, "%s, %ux%u", result_name(r), child.extent.width, child.extent.height);
        check(r == VK_SUCCESS && child.extent.width == 160 && child.extent.height == 100,
              "a swapchain the child's size", detail);
        if (r == VK_SUCCESS)
        {
            r = frame(&vk, &child, 0, 0, 1, 0);
            check(r == VK_SUCCESS, "present to the child: blue", result_name(r));
            pump(300);
            expect_screen(panel, 80, 50, 0x0000ff, "child: blue at its centre");
            expect_screen(panel, 2, 2, 0x0000ff, "child: blue at its top-left corner");
            expect_screen(panel, 157, 97, 0x0000ff, "child: blue at its bottom-right corner");
            expect_screen(parent, 20, 20, 0xffff00, "parent: its GDI yellow above-left of the child");
            expect_screen(parent, 230, 90, 0xffff00, "parent: its GDI yellow right of the child");
            expect_screen(parent, 120, 170, 0xffff00, "parent: its GDI yellow below the child");
            let_check();
        }
    }

    /* A resize of the top-level window. */
    resize_client(hwnd, 400, 300);
    r = frame(&vk, &top, 0, 1, 0, 1);
    check(r == VK_SUBOPTIMAL_KHR || r == VK_ERROR_OUT_OF_DATE_KHR, "after a resize, the swapchain is suboptimal",
          result_name(r));
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk.pdev, top.surface, &caps);
    sprintf(detail, "%ux%u", caps.currentExtent.width, caps.currentExtent.height);
    check(caps.currentExtent.width == 400 && caps.currentExtent.height == 300, "the surface reports the new size", detail);
    vkDeviceWaitIdle(vk.device);
    r = make_swapchain(&vk, &top, VK_PRESENT_MODE_FIFO_KHR);
    sprintf(detail, "%s, %ux%u", result_name(r), top.extent.width, top.extent.height);
    check(r == VK_SUCCESS && top.extent.width == 400, "a swapchain recreated with oldSwapchain", detail);
    r = frame(&vk, &top, 0, 1, 0, 1);
    check(r == VK_SUCCESS, "present at the new size", result_name(r));
    pump(300);
    check_split(hwnd, top.extent, "resized");

    /* Minimize and restore. */
    ShowWindow(hwnd, SW_MINIMIZE);
    pump(500);
    ShowWindow(hwnd, SW_RESTORE);
    pump(500);
    r = frame(&vk, &top, 0, 1, 0, 1);
    check(r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR, "present after a minimize and restore", result_name(r));
    pump(300);
    check_split(hwnd, top.extent, "restored");

    /* The window goes first, its swapchain and surface after. */
    if (child.swapchain)
    {
        DestroyWindow(parent);
        pump(300);
        r = frame(&vk, &child, 0, 0, 1, 0);
        check(r < 0, "present after the window is destroyed fails", result_name(r));
        destroy_chain(&vk, &child);
        check(1, "swapchain and surface destroyed after their window", NULL);
    }

    destroy_chain(&vk, &top);
    check(1, "swapchain and surface destroyed", NULL);
    pump(200);
    DestroyWindow(hwnd);
    pump(200);

    vkDestroyBuffer(vk.device, vk.red, NULL);
    vkFreeMemory(vk.device, vk.red_mem, NULL);
    vkDestroyFence(vk.device, vk.fence, NULL);
    vkDestroySemaphore(vk.device, vk.rendered, NULL);
    vkDestroyCommandPool(vk.device, vk.pool, NULL);
    vkDestroyDevice(vk.device, NULL);
    vkDestroyInstance(vk.instance, NULL);
    check(1, "device and instance destroyed", NULL);

    printf("%d failure(s)\n", failures);
    return failures;
}
