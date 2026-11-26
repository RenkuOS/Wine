/* vkmoveprobe: is a VK_RENKU_surface ever reported lost while its view moves between windows?
 *
 * g++ -O1 -Wall vkmoveprobe.cpp -o vkmoveprobe -lbe -lvulkan
 *
 * winerenku.drv moves a Vulkan surface's view from one BWindow to another, or out of every
 * window, while the program may be asking for the surface's size on another thread. The view
 * outlives the surface, so the surface is never lost, and Mesa's RenkuOS back end must not
 * say it is: an application takes VK_ERROR_SURFACE_LOST_KHR as final.
 *
 * Two windows and a plain BView with a surface on the first device. For about three seconds
 * one thread asks vkGetPhysicalDeviceSurfaceCapabilitiesKHR as fast as it can, while the main
 * thread moves the view: into window A, out, into window B, out, and so on. Checks: no
 * VK_ERROR_SURFACE_LOST_KHR (nor any other error), and some answers with the view's size.
 * PASS/FAIL per check; exit status = failures. Opens two windows for about three seconds.
 *
 * To run it on the stack from before the extension's number was registered (loader 1.4.369
 * REVISION 2, Mesa 26.3.1 REVISION 4, which use the provisional structure type), build it
 * with -DSURFACE_CREATE_INFO_STYPE=1000733000. */

#include <Application.h>
#include <OS.h>
#include <View.h>
#include <Window.h>

#define VK_USE_PLATFORM_RENKU
#include <vulkan/vulkan.h>

#include <stdio.h>

static int failures;

static void check(bool ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) failures++;
}

struct query
{
    VkPhysicalDevice device;
    VkSurfaceKHR surface;
    volatile bool stop;
    int ok, sized, unknown, lost, other;
};

static int32 query_thread(void *data)
{
    struct query *q = (struct query *)data;
    VkSurfaceCapabilitiesKHR caps;

    while (!q->stop)
    {
        VkResult res = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(q->device, q->surface, &caps);
        if (res == VK_SUCCESS)
        {
            q->ok++;
            if (caps.currentExtent.width == UINT32_MAX) q->unknown++;
            else if (caps.currentExtent.width == 200 && caps.currentExtent.height == 150) q->sized++;
        }
        else if (res == VK_ERROR_SURFACE_LOST_KHR) q->lost++;
        else q->other++;
    }
    return 0;
}

static void put(BWindow *window, BView *view)
{
    window->Lock();
    window->ChildAt(0)->AddChild(view);
    window->Unlock();
}

static void take(BView *view)
{
    BWindow *window = view->Window();
    if (!window) return;
    window->Lock();
    view->RemoveSelf();
    window->Unlock();
}

int main()
{
    BApplication app("application/x-vnd.renku-vkmoveprobe");
    VkApplicationInfo app_info = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    const char *extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_RENKU_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo instance_info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
#ifdef SURFACE_CREATE_INFO_STYPE
    VkSurfaceCreateInfoRENKU surface_info = {(VkStructureType)SURFACE_CREATE_INFO_STYPE};
#else
    VkSurfaceCreateInfoRENKU surface_info = {VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_RENKU};
#endif
    VkInstance instance;
    struct query q = {};
    uint32_t count = 1;
    status_t status;

    app_info.apiVersion = VK_API_VERSION_1_3;
    instance_info.pApplicationInfo = &app_info;
    instance_info.enabledExtensionCount = 2;
    instance_info.ppEnabledExtensionNames = extensions;
    if (vkCreateInstance(&instance_info, NULL, &instance) != VK_SUCCESS)
    {
        check(false, "an instance with VK_RENKU_surface");
        return failures;
    }
    vkEnumeratePhysicalDevices(instance, &count, &q.device);

    BWindow *a = new BWindow(BRect(100, 100, 399, 299), "vkmoveprobe A", B_TITLED_WINDOW, 0);
    BWindow *b = new BWindow(BRect(450, 100, 749, 299), "vkmoveprobe B", B_TITLED_WINDOW, 0);
    a->AddChild(new BView(a->Bounds(), "top", B_FOLLOW_ALL, 0));
    b->AddChild(new BView(b->Bounds(), "top", B_FOLLOW_ALL, 0));
    a->Show();
    b->Show();
    BView *view = new BView(BRect(10, 10, 209, 159), "vulkan", B_FOLLOW_NONE, B_WILL_DRAW);

    surface_info.pView = view;
    check(vkCreateSurfaceRENKU(instance, &surface_info, NULL, &q.surface) == VK_SUCCESS, "a surface for the view");

    thread_id thread = spawn_thread(query_thread, "query", B_NORMAL_PRIORITY, &q);
    resume_thread(thread);
    bigtime_t end = system_time() + 3000000;
    int moves = 0;
    while (system_time() < end)
    {
        put(a, view); snooze(500);
        take(view); snooze(500);
        put(b, view); snooze(500);
        take(view); snooze(500);
        moves += 4;
    }
    q.stop = true;
    wait_for_thread(thread, &status);

    printf("INFO %d moves; %d answers: %d with the view's size, %d size unknown, %d lost, %d other errors\n",
           moves, q.ok + q.lost + q.other, q.sized, q.unknown, q.lost, q.other);
    check(q.lost == 0, "never VK_ERROR_SURFACE_LOST_KHR while the view moves");
    check(q.other == 0, "no other error");
    check(q.sized > 0, "answers with the view's size (200x150)");

    vkDestroySurfaceKHR(instance, q.surface, NULL);
    vkDestroyInstance(instance, NULL);
    delete view;
    a->Lock(); a->Quit();
    b->Lock(); b->Quit();
    printf("%d failure(s)\n", failures);
    return failures;
}
