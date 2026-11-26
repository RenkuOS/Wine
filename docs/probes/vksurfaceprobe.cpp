/* vksurfaceprobe: does Vulkan present into a native view (VK_RENKU_surface)?
 *
 * g++ -O1 -Wall vksurfaceprobe.cpp -o vksurfaceprobe -lbe -lvulkan
 *
 * Opens a window with a plain BView, makes a VK_RENKU_surface for it and a swapchain on the
 * first device (lavapipe), and draws with transfer commands only: the image is cleared to
 * green, and a red buffer is copied into its bottom half. The pixels are read back from the
 * screen with BScreen::GetBitmap, as glviewprobe does, so orientation and colour order are
 * checked. Then:
 *   - FIFO: 60 presents take about a second at the screen's refresh rate;
 *   - while another thread holds the window's lock, a present gives up after about 100 ms,
 *     drops its frame and succeeds, rather than hanging;
 *   - IMMEDIATE: 60 presents are not paced;
 *   - the window is minimized (the frame leaves the screen) and restored, and the last frame
 *     is back with nothing presented in between: app_server redraws the view from its view
 *     bitmap by itself;
 *   - the window is resized: a present reports VK_SUBOPTIMAL_KHR, the surface reports the new
 *     size, a swapchain recreated with oldSwapchain draws blue, and the added area is blue;
 *   - the swapchain and surface are destroyed, and the view no longer shows the frame.
 * PASS/FAIL per check; exit status = failures. Opens one window for about six seconds. The
 * screen must show the desktop: with the screensaver running every pixel reads 000000. */

#include <Application.h>
#include <Bitmap.h>
#include <OS.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>

#define VK_USE_PLATFORM_RENKU 1
#include <vulkan/vulkan.h>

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

static BPoint on_screen(BWindow *window, BView *view, BPoint p)
{
    window->Lock();
    BPoint s = view->ConvertToScreen(p);
    window->Unlock();
    return s;
}

static unsigned int view_pixel(BWindow *window, BView *view, BPoint p)
{
    return screen_pixel(on_screen(window, view, p));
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

static void view_size(BWindow *window, BView *view, uint32_t *w, uint32_t *h)
{
    window->Lock();
    BRect b = view->Bounds();
    window->Unlock();
    *w = b.IntegerWidth() + 1;
    *h = b.IntegerHeight() + 1;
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
    VkSemaphore acquired, rendered;
    VkFence fence;
    VkBuffer red;
    VkDeviceMemory red_mem;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkExtent2D extent;
    uint32_t image_count;
    VkImage images[8];
};

static uint32_t memory_type(struct vk *vk, uint32_t bits, VkMemoryPropertyFlags flags)
{
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(vk->pdev, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

/* A host buffer of opaque red, B8G8R8A8, big enough for half of a 1024x1024 image. */
static bool make_red_buffer(struct vk *vk)
{
    const VkDeviceSize size = 1024 * 512 * 4;
    VkBufferCreateInfo info = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (vkCreateBuffer(vk->device, &info, NULL, &vk->red) != VK_SUCCESS) return false;

    VkMemoryRequirements reqs;
    vkGetBufferMemoryRequirements(vk->device, vk->red, &reqs);
    VkMemoryAllocateInfo alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    alloc.allocationSize = reqs.size;
    alloc.memoryTypeIndex = memory_type(vk, reqs.memoryTypeBits,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (alloc.memoryTypeIndex == UINT32_MAX) return false;
    if (vkAllocateMemory(vk->device, &alloc, NULL, &vk->red_mem) != VK_SUCCESS) return false;
    vkBindBufferMemory(vk->device, vk->red, vk->red_mem, 0);

    uint32_t *p;
    if (vkMapMemory(vk->device, vk->red_mem, 0, size, 0, (void **)&p) != VK_SUCCESS) return false;
    for (VkDeviceSize i = 0; i < size / 4; i++) p[i] = 0xffff0000;  /* A R G B as a uint32: B,G,R,A bytes */
    vkUnmapMemory(vk->device, vk->red_mem);
    return true;
}

static VkResult make_swapchain(struct vk *vk, VkPresentModeKHR mode, VkSwapchainKHR old)
{
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->pdev, vk->surface, &caps);

    VkSwapchainCreateInfoKHR info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    info.surface = vk->surface;
    info.minImageCount = caps.minImageCount + 1;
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

    VkResult r = vkCreateSwapchainKHR(vk->device, &info, NULL, &vk->swapchain);
    if (r != VK_SUCCESS) return r;
    vk->extent = caps.currentExtent;
    vk->image_count = 8;
    return vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->image_count, vk->images);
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

/* One frame: the whole image in `top`, and the bottom half red if `split`. Returns the
 * present's result. */
static VkResult frame(struct vk *vk, float r, float g, float b, bool split)
{
    uint32_t index;
    VkResult res = vkAcquireNextImageKHR(vk->device, vk->swapchain, 2000000000ull, vk->acquired,
                                         VK_NULL_HANDLE, &index);
    if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) return res;

    vkWaitForFences(vk->device, 1, &vk->fence, VK_TRUE, UINT64_MAX);
    vkResetFences(vk->device, 1, &vk->fence);
    vkResetCommandBuffer(vk->cmd, 0);

    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(vk->cmd, &begin);
    VkImage image = vk->images[index];
    barrier(vk->cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue color = { { r, g, b, 1.0f } };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    if (split)
    {
        barrier(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy copy = {};
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageOffset.y = vk->extent.height / 2;
        copy.imageExtent.width = vk->extent.width;
        copy.imageExtent.height = vk->extent.height - vk->extent.height / 2;
        copy.imageExtent.depth = 1;
        vkCmdCopyBufferToImage(vk->cmd, vk->red, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    }
    barrier(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vkEndCommandBuffer(vk->cmd);

    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &vk->acquired;
    submit.pWaitDstStageMask = &stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &vk->cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &vk->rendered;
    vkQueueSubmit(vk->queue, 1, &submit, vk->fence);

    VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &vk->rendered;
    present.swapchainCount = 1;
    present.pSwapchains = &vk->swapchain;
    present.pImageIndices = &index;
    return vkQueuePresentKHR(vk->queue, &present);
}

static int32 hold_window_lock(void *arg)
{
    BWindow *window = (BWindow *)arg;
    window->Lock();
    usleep(600000);
    window->Unlock();
    return 0;
}

static bool has_extension(const VkExtensionProperties *exts, uint32_t count, const char *name)
{
    for (uint32_t i = 0; i < count; i++)
        if (!strcmp(exts[i].extensionName, name)) return true;
    return false;
}

static int32 test_thread(void *arg)
{
    struct vk vkd = {};
    struct vk *vk = &vkd;
    char line[200];
    VkResult r;

    BWindow *window = new BWindow(BRect(100, 100, 299, 299), "vksurfaceprobe", B_TITLED_WINDOW,
                                  B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS);
    BView *view = new BView(window->Bounds(), "vulkan", B_FOLLOW_ALL_SIDES, B_WILL_DRAW);
    window->AddChild(view);
    window->Show();
    usleep(300000);

    /* The instance. */
    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &count, NULL);
    VkExtensionProperties *exts = new VkExtensionProperties[count];
    vkEnumerateInstanceExtensionProperties(NULL, &count, exts);
    check(has_extension(exts, count, VK_KHR_SURFACE_EXTENSION_NAME), "instance offers VK_KHR_surface");
    check(has_extension(exts, count, VK_RENKU_SURFACE_EXTENSION_NAME), "instance offers VK_RENKU_surface");
    delete[] exts;

    const char *inst_exts[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_RENKU_SURFACE_EXTENSION_NAME };
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    app.pApplicationName = "vksurfaceprobe";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo inst_info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    inst_info.pApplicationInfo = &app;
    inst_info.enabledExtensionCount = 2;
    inst_info.ppEnabledExtensionNames = inst_exts;
    r = vkCreateInstance(&inst_info, NULL, &vk->instance);
    snprintf(line, sizeof(line), "vkCreateInstance with the surface extensions: %d", r);
    check(r == VK_SUCCESS, line);
    if (r != VK_SUCCESS) goto done;

    {
        VkSurfaceCreateInfoRENKU info = { VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_RENKU };
        info.pView = view;
        r = vkCreateSurfaceRENKU(vk->instance, &info, NULL, &vk->surface);
        snprintf(line, sizeof(line), "vkCreateSurfaceRENKU: %d", r);
        check(r == VK_SUCCESS, line);
        if (r != VK_SUCCESS) goto done;
    }

    /* The device: the first one, with a queue that presents. */
    count = 1;
    vkEnumeratePhysicalDevices(vk->instance, &count, &vk->pdev);
    check(count == 1, "a physical device");
    if (count != 1) goto done;
    {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(vk->pdev, &props);
        printf("      device: %s\n", props.deviceName);

        VkBool32 supported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(vk->pdev, 0, vk->surface, &supported);
        check(supported, "queue family 0 can present to the surface");

        vkEnumerateDeviceExtensionProperties(vk->pdev, NULL, &count, NULL);
        VkExtensionProperties *dexts = new VkExtensionProperties[count];
        vkEnumerateDeviceExtensionProperties(vk->pdev, NULL, &count, dexts);
        bool swapchain = has_extension(dexts, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        delete[] dexts;
        check(swapchain, "device offers VK_KHR_swapchain");
        if (!swapchain) goto done;

        float priority = 1.0f;
        VkDeviceQueueCreateInfo queue = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
        queue.queueFamilyIndex = vk->family = 0;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        const char *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
        VkDeviceCreateInfo dev_info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        dev_info.queueCreateInfoCount = 1;
        dev_info.pQueueCreateInfos = &queue;
        dev_info.enabledExtensionCount = 1;
        dev_info.ppEnabledExtensionNames = dev_exts;
        r = vkCreateDevice(vk->pdev, &dev_info, NULL, &vk->device);
        check(r == VK_SUCCESS, "vkCreateDevice with VK_KHR_swapchain");
        if (r != VK_SUCCESS) goto done;
        vkGetDeviceQueue(vk->device, 0, 0, &vk->queue);
    }

    /* What the surface reports. */
    {
        VkSurfaceCapabilitiesKHR caps;
        uint32_t w, h;
        r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->pdev, vk->surface, &caps);
        view_size(window, view, &w, &h);
        snprintf(line, sizeof(line), "surface extent %ux%u, view %ux%u, images %u..%u",
                 caps.currentExtent.width, caps.currentExtent.height, w, h,
                 caps.minImageCount, caps.maxImageCount);
        check(r == VK_SUCCESS && caps.currentExtent.width == w && caps.currentExtent.height == h, line);

        VkSurfaceFormatKHR formats[16];
        count = 16;
        vkGetPhysicalDeviceSurfaceFormatsKHR(vk->pdev, vk->surface, &count, formats);
        bool bgra = false;
        for (uint32_t i = 0; i < count; i++)
            if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM) bgra = true;
        snprintf(line, sizeof(line), "%u surface formats, B8G8R8A8_UNORM among them", count);
        check(bgra, line);

        VkPresentModeKHR modes[8];
        count = 8;
        vkGetPhysicalDeviceSurfacePresentModesKHR(vk->pdev, vk->surface, &count, modes);
        bool fifo = false;
        printf("      present modes:");
        for (uint32_t i = 0; i < count; i++)
        {
            printf(" %d", modes[i]);
            if (modes[i] == VK_PRESENT_MODE_FIFO_KHR) fifo = true;
        }
        printf("\n");
        check(fifo, "FIFO present mode");
    }

    /* Objects for drawing. */
    {
        VkCommandPoolCreateInfo pool = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = 0;
        vkCreateCommandPool(vk->device, &pool, NULL, &vk->pool);
        VkCommandBufferAllocateInfo alloc = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        alloc.commandPool = vk->pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        vkAllocateCommandBuffers(vk->device, &alloc, &vk->cmd);
        VkSemaphoreCreateInfo sem = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        vkCreateSemaphore(vk->device, &sem, NULL, &vk->acquired);
        vkCreateSemaphore(vk->device, &sem, NULL, &vk->rendered);
        VkFenceCreateInfo fence = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(vk->device, &fence, NULL, &vk->fence);
        check(make_red_buffer(vk), "a red staging buffer");
    }

    r = make_swapchain(vk, VK_PRESENT_MODE_FIFO_KHR, VK_NULL_HANDLE);
    snprintf(line, sizeof(line), "FIFO swapchain %ux%u with %u images: %d", vk->extent.width,
             vk->extent.height, vk->image_count, r);
    check(r == VK_SUCCESS, line);
    if (r != VK_SUCCESS) goto done;

    /* The first frame: green on top, red below. */
    r = frame(vk, 0.0f, 1.0f, 0.0f, true);
    snprintf(line, sizeof(line), "first present: %d", r);
    check(r == VK_SUCCESS, line);
    usleep(300000);
    {
        uint32_t w = vk->extent.width, h = vk->extent.height;
        expect_pixel(window, view, BPoint(w / 2, h / 4), 0x00ff00, "top half green");
        expect_pixel(window, view, BPoint(w / 2, 3 * h / 4), 0xff0000, "bottom half red");
        expect_pixel(window, view, BPoint(1, 1), 0x00ff00, "top-left corner green");
        expect_pixel(window, view, BPoint(w - 2, h - 2), 0xff0000, "bottom-right corner red");
    }

    /* FIFO pacing. */
    {
        BScreen screen;
        display_mode mode;
        double hz = 0;
        if (screen.GetMode(&mode) == B_OK && mode.timing.h_total && mode.timing.v_total)
            hz = mode.timing.pixel_clock * 1000.0 / ((double)mode.timing.h_total * mode.timing.v_total);
        bigtime_t start = system_time();
        int presented = 0;
        for (int i = 0; i < 60; i++)
            if (frame(vk, 0.0f, 1.0f, 0.0f, true) == VK_SUCCESS) presented++;
        double seconds = (system_time() - start) / 1e6;
        double expect = hz >= 10 && hz <= 1000 ? 60 / hz : 1.0;
        snprintf(line, sizeof(line), "FIFO: %d presents in %.3f s (%.1f a second; screen mode %.2f Hz)",
                 presented, seconds, presented / seconds, hz);
        check(presented == 60 && seconds > 0.8 * expect && seconds < 1.5 * expect, line);
    }

    /* A busy window: another thread holds its lock. The present gives up waiting for it,
     * drops the frame and returns, rather than hanging. */
    {
        thread_id holder = spawn_thread(hold_window_lock, "holds the window lock", B_NORMAL_PRIORITY, window);
        resume_thread(holder);
        usleep(50000);
        bigtime_t start = system_time();
        r = frame(vk, 0.0f, 0.0f, 1.0f, false);
        double ms = (system_time() - start) / 1e3;
        status_t ignored;
        wait_for_thread(holder, &ignored);
        snprintf(line, sizeof(line), "present while another thread holds the window lock for 600 ms: %d after %.0f ms",
                 r, ms);
        check(r == VK_SUCCESS && ms >= 80 && ms < 400, line);
        usleep(200000);
        expect_pixel(window, view, BPoint(vk->extent.width / 2, vk->extent.height / 4), 0x00ff00,
                     "that frame was dropped, the one before is shown");
    }

    /* IMMEDIATE: not paced. */
    vkDeviceWaitIdle(vk->device);
    {
        VkSwapchainKHR old = vk->swapchain;
        r = make_swapchain(vk, VK_PRESENT_MODE_IMMEDIATE_KHR, old);
        vkDestroySwapchainKHR(vk->device, old, NULL);
        check(r == VK_SUCCESS, "IMMEDIATE swapchain");
        if (r != VK_SUCCESS) goto done;
        bigtime_t start = system_time();
        int presented = 0;
        for (int i = 0; i < 60; i++)
            if (frame(vk, 0.0f, 1.0f, 0.0f, true) == VK_SUCCESS) presented++;
        double seconds = (system_time() - start) / 1e6;
        snprintf(line, sizeof(line), "IMMEDIATE: %d presents in %.3f s (%.1f a second)", presented,
                 seconds, presented / seconds);
        check(presented == 60 && seconds < 0.7, line);
        vkDeviceWaitIdle(vk->device);
        old = vk->swapchain;
        r = make_swapchain(vk, VK_PRESENT_MODE_FIFO_KHR, old);
        vkDestroySwapchainKHR(vk->device, old, NULL);
        check(r == VK_SUCCESS, "back to a FIFO swapchain");
        if (r != VK_SUCCESS) goto done;
        frame(vk, 0.0f, 1.0f, 0.0f, true);
        usleep(200000);
    }

    /* Minimize and restore: app_server redraws the frame without a present. */
    {
        BPoint s = on_screen(window, view, BPoint(vk->extent.width / 2, vk->extent.height / 4));
        window->Lock();
        window->Minimize(true);
        window->Unlock();
        usleep(400000);
        unsigned int got = screen_pixel(s);
        snprintf(line, sizeof(line), "minimized: screen (%.0f,%.0f) no longer green: %06x", s.x, s.y, got);
        check(got != 0x00ff00, line);
    }
    window->Lock();
    window->Minimize(false);
    window->Activate();
    window->Unlock();
    usleep(400000);
    {
        uint32_t w = vk->extent.width, h = vk->extent.height;
        expect_pixel(window, view, BPoint(w / 2, h / 4), 0x00ff00, "after restore, top half green");
        expect_pixel(window, view, BPoint(w / 2, 3 * h / 4), 0xff0000, "after restore, bottom half red");
    }

    /* Resize. */
    window->Lock();
    window->ResizeTo(299, 259);
    window->Unlock();
    usleep(300000);
    r = frame(vk, 0.0f, 1.0f, 0.0f, true);
    snprintf(line, sizeof(line), "present after the resize: %d, want VK_SUBOPTIMAL_KHR (%d)", r,
             VK_SUBOPTIMAL_KHR);
    check(r == VK_SUBOPTIMAL_KHR, line);
    vkDeviceWaitIdle(vk->device);
    {
        VkSwapchainKHR old = vk->swapchain;
        r = make_swapchain(vk, VK_PRESENT_MODE_FIFO_KHR, old);
        vkDestroySwapchainKHR(vk->device, old, NULL);
        snprintf(line, sizeof(line), "recreated swapchain %ux%u: %d", vk->extent.width,
                 vk->extent.height, r);
        check(r == VK_SUCCESS && vk->extent.width == 300 && vk->extent.height == 260, line);
        if (r != VK_SUCCESS) goto done;
    }
    r = frame(vk, 0.0f, 0.0f, 1.0f, false);
    snprintf(line, sizeof(line), "present after recreating: %d", r);
    check(r == VK_SUCCESS, line);
    usleep(300000);
    expect_pixel(window, view, BPoint(290, 250), 0x0000ff, "after resize, added area blue");
    expect_pixel(window, view, BPoint(10, 10), 0x0000ff, "after resize, top-left blue");

    /* Teardown: the surface's destruction takes the frame off the view. */
    vkDeviceWaitIdle(vk->device);
    vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
    vk->swapchain = VK_NULL_HANDLE;
    usleep(200000);
    expect_pixel(window, view, BPoint(10, 10), 0x0000ff, "swapchain destroyed, last frame still shown");
    vkDestroySurfaceKHR(vk->instance, vk->surface, NULL);
    vk->surface = VK_NULL_HANDLE;
    usleep(300000);
    {
        unsigned int got = view_pixel(window, view, BPoint(10, 10));
        snprintf(line, sizeof(line), "surface destroyed, view no longer blue: %06x", got);
        check(got != 0x0000ff, line);
    }

done:
    if (vk->device)
    {
        vkDeviceWaitIdle(vk->device);
        if (vk->swapchain) vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
        if (vk->red) vkDestroyBuffer(vk->device, vk->red, NULL);
        if (vk->red_mem) vkFreeMemory(vk->device, vk->red_mem, NULL);
        if (vk->fence) vkDestroyFence(vk->device, vk->fence, NULL);
        if (vk->acquired) vkDestroySemaphore(vk->device, vk->acquired, NULL);
        if (vk->rendered) vkDestroySemaphore(vk->device, vk->rendered, NULL);
        if (vk->pool) vkDestroyCommandPool(vk->device, vk->pool, NULL);
        vkDestroyDevice(vk->device, NULL);
    }
    if (vk->instance)
    {
        if (vk->surface) vkDestroySurfaceKHR(vk->instance, vk->surface, NULL);
        vkDestroyInstance(vk->instance, NULL);
    }

    window->Lock();
    window->Quit();
    be_app->PostMessage(B_QUIT_REQUESTED);
    return 0;
}

class App : public BApplication
{
public:
    App() : BApplication("application/x-vnd.renku-vksurfaceprobe") {}
    void ReadyToRun()
    {
        resume_thread(spawn_thread(test_thread, "vksurfaceprobe test", B_NORMAL_PRIORITY, NULL));
    }
};

int main(void)
{
    App app;
    app.Run();
    printf("vksurfaceprobe: %d failure(s)\n", failures);
    return failures;
}
