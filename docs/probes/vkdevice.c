/* vkdevice.c — does each Vulkan device have what DXVK and vkd3d-proton require?
 *
 * Checks every feature and extension DXVK v3.1.1 marks as required
 * (src/dxvk/dxvk_device_info.cpp, ENABLE_* with "true") and vkd3d-proton
 * v3.1's list (README, "Drivers"), against what the driver reports.
 * VK_KHR_swapchain is listed on its own: it needs a window system, not the
 * driver alone. PASS/FAIL per check; exit status = failures on the first device.
 *
 * cc vkdevice.c -o vkdevice -lvulkan
 */
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

static void check(int ok, const char *who, const char *what)
{
    printf("%s %-12s %s\n", ok ? "PASS" : "FAIL", who, what);
    if (!ok) fails++;
}

static int has_ext(const VkExtensionProperties *e, uint32_t n, const char *name)
{
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(e[i].extensionName, name)) return 1;
    return 0;
}

int main(void)
{
    VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "vkdevice", .apiVersion = VK_API_VERSION_1_3 };
    VkInstanceCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &ai };
    VkInstance inst;
    VkResult r = vkCreateInstance(&ci, NULL, &inst);
    if (r != VK_SUCCESS) { printf("vkCreateInstance failed: %d\n", r); return 100; }

    uint32_t ndev = 0;
    vkEnumeratePhysicalDevices(inst, &ndev, NULL);
    printf("physical devices: %u\n", ndev);
    if (!ndev) return 101;
    VkPhysicalDevice *devs = calloc(ndev, sizeof(*devs));
    vkEnumeratePhysicalDevices(inst, &ndev, devs);

    int first_fails = -1;
    for (uint32_t d = 0; d < ndev; d++) {
        fails = 0;
        VkPhysicalDevice pd = devs[d];

        VkPhysicalDeviceVulkan12Properties p12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES };
        VkPhysicalDeviceProperties2 p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &p12 };
        vkGetPhysicalDeviceProperties2(pd, &p2);
        printf("\n=== [%u] %s, Vulkan %u.%u.%u, driver %s %s ===\n", d, p2.properties.deviceName,
            VK_VERSION_MAJOR(p2.properties.apiVersion), VK_VERSION_MINOR(p2.properties.apiVersion),
            VK_VERSION_PATCH(p2.properties.apiVersion), p12.driverName, p12.driverInfo);

        uint32_t next = 0;
        vkEnumerateDeviceExtensionProperties(pd, NULL, &next, NULL);
        VkExtensionProperties *ext = calloc(next ? next : 1, sizeof(*ext));
        vkEnumerateDeviceExtensionProperties(pd, NULL, &next, ext);
        printf("device extensions: %u\n", next);

        VkPhysicalDeviceRobustness2FeaturesEXT rb2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_EXT };
        VkPhysicalDeviceDepthClipEnableFeaturesEXT dce = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT };
        VkPhysicalDeviceMaintenance5FeaturesKHR m5 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES_KHR };
        VkPhysicalDeviceMaintenance6FeaturesKHR m6 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_6_FEATURES_KHR };
        VkPhysicalDeviceVulkan13Features v13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
        VkPhysicalDeviceVulkan12Features v12 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
        VkPhysicalDeviceVulkan11Features v11 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES };
        VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        /* Chain only the extension structs whose extension the device has. */
        void *chain = &v11;
        v11.pNext = &v12; v12.pNext = &v13; v13.pNext = NULL;
        void **tail = &v13.pNext;
#define LINK(s, name) if (has_ext(ext, next, name)) { *tail = &s; tail = &s.pNext; }
        LINK(rb2, VK_EXT_ROBUSTNESS_2_EXTENSION_NAME)
        LINK(dce, VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME)
        LINK(m5, VK_KHR_MAINTENANCE_5_EXTENSION_NAME)
        LINK(m6, VK_KHR_MAINTENANCE_6_EXTENSION_NAME)
        f2.pNext = chain;
        vkGetPhysicalDeviceFeatures2(pd, &f2);
        VkPhysicalDeviceFeatures *c = &f2.features;

        check(p2.properties.apiVersion >= VK_API_VERSION_1_3, "both", "Vulkan 1.3 or newer");

#define F(s, name) check(s.name, "DXVK", #s "." #name)
#define C(name) check(c->name, "DXVK", "core." #name)
        C(depthBiasClamp); C(depthClamp); C(dualSrcBlend); C(fillModeNonSolid);
        C(fragmentStoresAndAtomics); C(fullDrawIndexUint32); C(geometryShader);
        C(imageCubeArray); C(independentBlend); C(multiDrawIndirect); C(multiViewport);
        C(occlusionQueryPrecise); C(robustBufferAccess); C(sampleRateShading);
        C(samplerAnisotropy); C(shaderClipDistance); C(shaderCullDistance);
        C(shaderImageGatherExtended); C(shaderInt16); C(shaderInt64);
        C(shaderSampledImageArrayDynamicIndexing); C(textureCompressionBC);
        F(v11, shaderDrawParameters); F(v11, storageBuffer16BitAccess);
        F(v12, bufferDeviceAddress); F(v12, descriptorIndexing); F(v12, storageBuffer8BitAccess);
        F(v12, descriptorBindingSampledImageUpdateAfterBind);
        F(v12, descriptorBindingUpdateUnusedWhilePending); F(v12, descriptorBindingPartiallyBound);
        F(v12, hostQueryReset); F(v12, runtimeDescriptorArray); F(v12, samplerMirrorClampToEdge);
        F(v12, scalarBlockLayout); F(v12, shaderInt8); F(v12, timelineSemaphore);
        F(v12, uniformBufferStandardLayout); F(v12, vulkanMemoryModel);
        F(v13, inlineUniformBlock); F(v13, computeFullSubgroups); F(v13, dynamicRendering);
        F(v13, maintenance4); F(v13, shaderDemoteToHelperInvocation);
        F(v13, shaderZeroInitializeWorkgroupMemory); F(v13, subgroupSizeControl);
        F(v13, synchronization2);

#define E(who, name) check(has_ext(ext, next, name), who, name)
        E("DXVK", VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME); F(dce, depthClipEnable);
        E("both", VK_EXT_ROBUSTNESS_2_EXTENSION_NAME); F(rb2, robustBufferAccess2); F(rb2, nullDescriptor);
        E("DXVK", VK_KHR_LOAD_STORE_OP_NONE_EXTENSION_NAME);
        E("DXVK", VK_KHR_MAINTENANCE_5_EXTENSION_NAME); F(m5, maintenance5);
        E("DXVK", VK_KHR_MAINTENANCE_6_EXTENSION_NAME); F(m6, maintenance6);

        E("vkd3d-proton", VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME);
        /* "Descriptor indexing with at least 1000000 UpdateAfterBind descriptors
         * for all types except UniformBuffer." */
#define L(name) do { char b[128]; snprintf(b, sizeof(b), "%s = %u (>= 1000000)", #name, p12.name); \
        check(p12.name >= 1000000, "vkd3d-proton", b); } while (0)
        L(maxUpdateAfterBindDescriptorsInAllPools);
        L(maxDescriptorSetUpdateAfterBindSamplers);
        L(maxDescriptorSetUpdateAfterBindSampledImages);
        L(maxDescriptorSetUpdateAfterBindStorageImages);
        L(maxDescriptorSetUpdateAfterBindStorageBuffers);

        printf("recommended for vkd3d-proton: %s=%d %s=%d %s=%d\n",
            VK_EXT_IMAGE_VIEW_MIN_LOD_EXTENSION_NAME, has_ext(ext, next, VK_EXT_IMAGE_VIEW_MIN_LOD_EXTENSION_NAME),
            VK_EXT_MUTABLE_DESCRIPTOR_TYPE_EXTENSION_NAME, has_ext(ext, next, VK_EXT_MUTABLE_DESCRIPTOR_TYPE_EXTENSION_NAME),
            VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME, has_ext(ext, next, VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME));
        printf("%s: %s (DXVK requires it; needs a window system)\n", VK_KHR_SWAPCHAIN_EXTENSION_NAME,
            has_ext(ext, next, VK_KHR_SWAPCHAIN_EXTENSION_NAME) ? "present" : "ABSENT");
        printf("failures on device %u: %d\n", d, fails);
        if (first_fails < 0) first_fails = fails;
        free(ext);
    }
    vkDestroyInstance(inst, NULL);
    free(devs);
    return first_fails;
}
