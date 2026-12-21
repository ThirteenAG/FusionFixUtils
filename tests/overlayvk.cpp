#define NOMINMAX
#define VK_USE_PLATFORM_WIN32_KHR
#include "../overlay/OverlayVulkan.hpp"
#include "check.h"
#include "overlaypicture.h"

namespace
{
    std::atomic<int> errors{};
    VKAPI_ATTR VkBool32 VKAPI_CALL Error(VkDebugUtilsMessageSeverityFlagBitsEXT, VkDebugUtilsMessageTypeFlagsEXT,
        const VkDebugUtilsMessengerCallbackDataEXT* data, void*)
    {
        ++errors;
        std::printf("  %s\n", data->pMessage);
        return VK_FALSE;
    }

    struct Vulkan
    {
        HWND hwnd = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 960, 540, nullptr, nullptr, nullptr, nullptr);
        HMODULE dll = LoadLibraryW(L"vulkan-1.dll");
        PFN_vkGetInstanceProcAddr get{};
        VkInstance instance{};
        VkDebugUtilsMessengerEXT messenger{};
        VkSurfaceKHR surface{};
        VkPhysicalDevice physical{};
        uint32_t family{};
        VkDevice device{};
        VkQueue queue{};
        VkCommandPool pool{};
        VkCommandBuffer cmd{};
        VkSemaphore ready{}, rendered{}, copied{};
        VkBuffer buffer{};
        VkDeviceMemory memory{};
        VkSwapchainKHR chain{};
        VkExtent2D extent{};
        std::vector<VkImage> images;
        asi_overlay::VulkanOverlay overlay;
        PFN_vkDestroyInstance DestroyInstance{};
        PFN_vkCreateWin32SurfaceKHR CreateWin32SurfaceKHR{};
        PFN_vkDestroySurfaceKHR DestroySurfaceKHR{};
        PFN_vkEnumeratePhysicalDevices EnumeratePhysicalDevices{};
        PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties{};
        PFN_vkGetPhysicalDeviceSurfaceSupportKHR GetPhysicalDeviceSurfaceSupportKHR{};
        PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR{};
        PFN_vkGetPhysicalDeviceSurfaceFormatsKHR GetPhysicalDeviceSurfaceFormatsKHR{};
        PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties{};
        PFN_vkCreateDevice CreateDevice{};
        PFN_vkGetDeviceProcAddr GetDeviceProcAddr{};
        PFN_vkDestroyDevice DestroyDevice{};
        PFN_vkGetDeviceQueue GetDeviceQueue{};
        PFN_vkCreateSwapchainKHR CreateSwapchainKHR{};
        PFN_vkDestroySwapchainKHR DestroySwapchainKHR{};
        PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR{};
        PFN_vkCreateCommandPool CreateCommandPool{};
        PFN_vkDestroyCommandPool DestroyCommandPool{};
        PFN_vkAllocateCommandBuffers AllocateCommandBuffers{};
        PFN_vkCreateSemaphore CreateSemaphore{};
        PFN_vkDestroySemaphore DestroySemaphore{};
        PFN_vkCreateBuffer CreateBuffer{};
        PFN_vkDestroyBuffer DestroyBuffer{};
        PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements{};
        PFN_vkAllocateMemory AllocateMemory{};
        PFN_vkFreeMemory FreeMemory{};
        PFN_vkBindBufferMemory BindBufferMemory{};
        PFN_vkMapMemory MapMemory{};
        PFN_vkUnmapMemory UnmapMemory{};
        PFN_vkAcquireNextImageKHR AcquireNextImageKHR{};
        PFN_vkResetCommandBuffer ResetCommandBuffer{};
        PFN_vkBeginCommandBuffer BeginCommandBuffer{};
        PFN_vkCmdPipelineBarrier CmdPipelineBarrier{};
        PFN_vkCmdClearColorImage CmdClearColorImage{};
        PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage{};
        PFN_vkCmdCopyImageToBuffer CmdCopyImageToBuffer{};
        PFN_vkEndCommandBuffer EndCommandBuffer{};
        PFN_vkQueueSubmit QueueSubmit{};
        PFN_vkQueuePresentKHR QueuePresentKHR{};
        PFN_vkQueueWaitIdle QueueWaitIdle{};

        static inline PFN_vkQueueSubmit submitOriginal{};
        static inline PFN_vkBeginCommandBuffer beginOriginal{};
        static inline unsigned submissions{}, recordings{};

        static VkResult VKAPI_CALL CountSubmit(VkQueue q, uint32_t count, const VkSubmitInfo* info, VkFence fence)
        {
            ++submissions;
            return submitOriginal(q, count, info, fence);
        }

        static VkResult VKAPI_CALL CountBegin(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info)
        {
            ++recordings;
            return beginOriginal(cmd, info);
        }

        static PFN_vkVoidFunction Load(const char* name, void* user)
        {
            auto& v = *static_cast<Vulkan*>(user);
            if (!strcmp(name, "vkQueueSubmit")) return PFN_vkVoidFunction(CountSubmit);
            if (!strcmp(name, "vkBeginCommandBuffer")) return PFN_vkVoidFunction(CountBegin);
            if (auto proc = v.GetDeviceProcAddr(v.device, name)) return proc;
            return v.get(v.instance, name);
        }

        bool Start()
        {
            if (!dll) return false;
            get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(dll, "vkGetInstanceProcAddr"));
            if (!get) return false;
            auto layers = PFN_vkEnumerateInstanceLayerProperties(get(nullptr, "vkEnumerateInstanceLayerProperties"));
            auto extensions = PFN_vkEnumerateInstanceExtensionProperties(get(nullptr, "vkEnumerateInstanceExtensionProperties"));
            auto create = PFN_vkCreateInstance(get(nullptr, "vkCreateInstance"));
            uint32_t count = 0;
            REQUIRE(!layers(&count, nullptr));
            std::vector<VkLayerProperties> list(count);
            REQUIRE(!layers(&count, list.data()));
            const char* layer = "VK_LAYER_KHRONOS_validation";
            bool validate = std::any_of(list.begin(), list.end(), [&](auto& l) { return !strcmp(l.layerName, layer); });
            auto has = [&](const char* provider, const char* name)
            {
                uint32_t n = 0;
                REQUIRE(!extensions(provider, &n, nullptr));
                std::vector<VkExtensionProperties> exts(n);
                REQUIRE(!extensions(provider, &n, exts.data()));
                return std::any_of(exts.begin(), exts.end(), [&](auto& e) { return !strcmp(e.extensionName, name); });
            };
            if (!has(nullptr, "VK_KHR_win32_surface")) return false;
            std::vector<const char*> names{ "VK_KHR_surface", "VK_KHR_win32_surface" };
            bool sync = validate && has(layer, "VK_EXT_validation_features");
            if (validate) names.push_back("VK_EXT_debug_utils");
            if (sync) names.push_back("VK_EXT_validation_features");
            std::printf("  Vulkan validation %s, synchronization %s\n", validate ? "on" : "unavailable", sync ? "on" : "off");
            VkValidationFeatureEnableEXT feature = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
            VkValidationFeaturesEXT features{ VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT, nullptr, 1, &feature };
            VkInstanceCreateInfo ci{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, sync ? &features : nullptr, 0,
                nullptr, uint32_t(validate), &layer, uint32_t(names.size()), names.data() };
            auto result = create(&ci, nullptr, &instance);
            if (result == VK_ERROR_INCOMPATIBLE_DRIVER) return false;
            REQUIRE(!result);
#define INSTANCE(name) REQUIRE((name = PFN_vk##name(get(instance, "vk" #name))) != nullptr)
            INSTANCE(DestroyInstance);
            INSTANCE(CreateWin32SurfaceKHR);
            INSTANCE(DestroySurfaceKHR);
            INSTANCE(EnumeratePhysicalDevices);
            INSTANCE(GetPhysicalDeviceQueueFamilyProperties);
            INSTANCE(GetPhysicalDeviceSurfaceSupportKHR);
            INSTANCE(GetPhysicalDeviceSurfaceCapabilitiesKHR);
            INSTANCE(GetPhysicalDeviceSurfaceFormatsKHR);
            INSTANCE(GetPhysicalDeviceMemoryProperties);
            INSTANCE(CreateDevice);
            INSTANCE(GetDeviceProcAddr);
#undef INSTANCE
            if (validate)
            {
                auto debug = PFN_vkCreateDebugUtilsMessengerEXT(get(instance, "vkCreateDebugUtilsMessengerEXT"));
                REQUIRE(debug);
                VkDebugUtilsMessengerCreateInfoEXT info{ VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT, nullptr,
                    0, VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, 7, Error };
                REQUIRE(!debug(instance, &info, nullptr, &messenger));
            }
            VkWin32SurfaceCreateInfoKHR win{ VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, nullptr, 0, GetModuleHandleW(nullptr), hwnd };
            REQUIRE(!CreateWin32SurfaceKHR(instance, &win, nullptr, &surface));
            REQUIRE(!EnumeratePhysicalDevices(instance, &count, nullptr));
            std::vector<VkPhysicalDevice> devices(count);
            REQUIRE(!EnumeratePhysicalDevices(instance, &count, devices.data()));
            for (auto gpu : devices)
            {
                GetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
                std::vector<VkQueueFamilyProperties> props(count);
                GetPhysicalDeviceQueueFamilyProperties(gpu, &count, props.data());
                for (family = 0; family < count; ++family)
                {
                    VkBool32 present{};
                    REQUIRE(!GetPhysicalDeviceSurfaceSupportKHR(gpu, family, surface, &present));
                    if (present && (props[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                    {
                        physical = gpu;
                        return true;
                    }
                }
            }
            return false;
        }

        void Open()
        {
            float priority = 1;
            VkDeviceQueueCreateInfo q{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, family, 1, &priority };
            const char* swap = "VK_KHR_swapchain";
            VkDeviceCreateInfo info{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &q, 0, nullptr, 1, &swap };
            REQUIRE(!CreateDevice(physical, &info, nullptr, &device));
#define DEVICE(name) REQUIRE((name = PFN_vk##name(GetDeviceProcAddr(device, "vk" #name))) != nullptr)
            DEVICE(DestroyDevice);
            DEVICE(GetDeviceQueue);
            DEVICE(CreateSwapchainKHR);
            DEVICE(DestroySwapchainKHR);
            DEVICE(GetSwapchainImagesKHR);
            DEVICE(CreateCommandPool);
            DEVICE(DestroyCommandPool);
            DEVICE(AllocateCommandBuffers);
            DEVICE(CreateSemaphore);
            DEVICE(DestroySemaphore);
            DEVICE(CreateBuffer);
            DEVICE(DestroyBuffer);
            DEVICE(GetBufferMemoryRequirements);
            DEVICE(AllocateMemory);
            DEVICE(FreeMemory);
            DEVICE(BindBufferMemory);
            DEVICE(MapMemory);
            DEVICE(UnmapMemory);
            DEVICE(AcquireNextImageKHR);
            DEVICE(ResetCommandBuffer);
            DEVICE(BeginCommandBuffer);
            DEVICE(CmdPipelineBarrier);
            DEVICE(CmdClearColorImage);
            DEVICE(CmdCopyBufferToImage);
            DEVICE(CmdCopyImageToBuffer);
            DEVICE(EndCommandBuffer);
            DEVICE(QueueSubmit);
            DEVICE(QueuePresentKHR);
            DEVICE(QueueWaitIdle);
#undef DEVICE
            submitOriginal = QueueSubmit;
            beginOriginal = BeginCommandBuffer;
            GetDeviceQueue(device, family, 0, &queue);
            VkCommandPoolCreateInfo cp{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, family };
            REQUIRE(!CreateCommandPool(device, &cp, nullptr, &pool));
            VkCommandBufferAllocateInfo alloc{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
            REQUIRE(!AllocateCommandBuffers(device, &alloc, &cmd));
            VkSemaphoreCreateInfo sem{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
            for (auto p : { &ready, &rendered, &copied }) REQUIRE(!CreateSemaphore(device, &sem, nullptr, p));
        }

        void Close()
        {
            overlay.ShutdownRenderer();
            DestroyCommandPool(device, pool, nullptr);
            for (auto s : { ready, rendered, copied }) DestroySemaphore(device, s, nullptr);
            DestroyDevice(device, nullptr);
            device = nullptr;
        }

        ~Vulkan()
        {
            if (device && DestroyDevice) Close();
            if (surface) DestroySurfaceKHR(instance, surface, nullptr);
            if (messenger) PFN_vkDestroyDebugUtilsMessengerEXT(get(instance, "vkDestroyDebugUtilsMessengerEXT"))(instance, messenger, nullptr);
            if (instance && DestroyInstance) DestroyInstance(instance, nullptr);
            if (dll) FreeLibrary(dll);
            DestroyWindow(hwnd);
        }

        void Begin()
        {
            REQUIRE(!ResetCommandBuffer(cmd, 0));
            VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            REQUIRE(!BeginCommandBuffer(cmd, &begin));
        }

        void Submit(VkSemaphore wait, VkSemaphore signal)
        {
            REQUIRE(!EndCommandBuffer(cmd));
            VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
            VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &wait, &stage, 1, &cmd, 1, &signal };
            REQUIRE(!QueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
            REQUIRE(!QueueWaitIdle(queue));
        }

        size_t Frame(VkFormat format, bool open, overlay_picture::Image* image = nullptr, VkImageUsageFlags usage = 0)
        {
            uint32_t i{};
            auto acquire = AcquireNextImageKHR(device, chain, UINT64_MAX, ready, VK_NULL_HANDLE, &i);
            REQUIRE(acquire == VK_SUCCESS || acquire == VK_SUBOPTIMAL_KHR);
            Begin();
            VkImageMemoryBarrier barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                VK_QUEUE_FAMILY_IGNORED, images[i], { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            auto transition = [&]
            {
                CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                    0, 0, nullptr, 0, nullptr, 1, &barrier);
            };
            transition();
            VkClearColorValue black{};
            bool rgba = format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB;
            if (image)
            {
                void* data{};
                REQUIRE(!MapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &data));
                auto pixels = static_cast<unsigned*>(data);
                for (unsigned j = 0; j < extent.width * extent.height; ++j)
                    pixels[j] = j % extent.width < extent.width / 2 ? (rgba ? 0xc8 : 0xc80000) : 0xc800;
                UnmapMemory(device, memory);
                VkBufferImageCopy upload{ 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, {}, { extent.width, extent.height, 1 } };
                CmdCopyBufferToImage(cmd, buffer, images[i], barrier.newLayout, 1, &upload);
            }
            else CmdClearColorImage(cmd, images[i], barrier.newLayout, &black, 1, &barrier.subresourceRange);
            barrier.oldLayout = barrier.newLayout;
            barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = 0;
            transition();
            Submit(ready, rendered);

            asi_overlay::VulkanOverlay::Target target{ instance, physical, device, queue, family, chain, format, extent, images, Load, this, usage };
            if (!image) overlay.SetOpen(open);
            submissions = recordings = 0;
            CHECK(!overlay.Present(hwnd, GetModuleHandleW(nullptr), target, i, { &rendered, 1 }, VK_NULL_HANDLE));
            CHECK(!submissions && !recordings);
            auto done = overlay.Present(hwnd, GetModuleHandleW(nullptr), target, i, { &rendered, 1 }, queue);
            CHECK(bool(done) == open);
            CHECK(bool(submissions) == open && bool(recordings) == open);
            Begin();
            barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcAccessMask = 0;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            transition();
            VkBufferImageCopy copy{ 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, {}, { extent.width, extent.height, 1 } };
            CmdCopyImageToBuffer(cmd, images[i], barrier.newLayout, buffer, 1, &copy);
            std::swap(barrier.oldLayout, barrier.newLayout);
            std::swap(barrier.srcAccessMask, barrier.dstAccessMask);
            transition();
            VkMemoryBarrier host{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
            CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
            Submit(done ? done : rendered, copied);
            VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &copied, 1, &chain, &i };
            auto result = QueuePresentKHR(queue, &present);
            REQUIRE(result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR);
            REQUIRE(!QueueWaitIdle(queue));
            void* ptr{};
            REQUIRE(!MapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &ptr));
            auto pixels = static_cast<unsigned*>(ptr);
            size_t drawn = std::count_if(pixels, pixels + extent.width * extent.height, [](unsigned c) { return c & 0xffffff; });
            if (image)
            {
                image->assign(pixels, pixels + extent.width * extent.height);
                if (rgba)
                    for (auto& c : *image) c = ((c & 255) << 16) | (c & 0xff00) | ((c >> 16) & 255);
            }
            UnmapMemory(device, memory);
            return drawn;
        }

        void Run(bool resize, bool srgb, bool pictures = false)
        {
            SetWindowPos(hwnd, nullptr, 0, 0, pictures ? 1280 : resize ? 800 : 960, pictures ? 720 : resize ? 600 : 540, SWP_NOZORDER | SWP_NOACTIVATE);
            VkSurfaceCapabilitiesKHR caps{};
            REQUIRE(!GetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps));
            extent = caps.currentExtent;
            uint32_t count{};
            REQUIRE(!GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr));
            std::vector<VkSurfaceFormatKHR> formats(count);
            REQUIRE(!GetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data()));
            auto found = std::find_if(formats.begin(), formats.end(), [&](auto f)
            {
                return srgb ? (f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB)
                    : (f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM);
            });
            if (srgb && found == formats.end())
            {
                std::printf("  No sRGB surface format, skipping format change\n");
                return;
            }
            REQUIRE(found != formats.end());
            count = caps.minImageCount + uint32_t(resize);
            if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
            VkSwapchainCreateInfoKHR ci{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, nullptr, 0, surface, count,
                found->format, found->colorSpace, extent, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, caps.currentTransform,
                VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_PRESENT_MODE_FIFO_KHR, VK_TRUE };
            REQUIRE(!CreateSwapchainKHR(device, &ci, nullptr, &chain));
            REQUIRE(!GetSwapchainImagesKHR(device, chain, &count, nullptr));
            images.resize(count);
            REQUIRE(!GetSwapchainImagesKHR(device, chain, &count, images.data()));
            VkBufferCreateInfo read{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, extent.width * extent.height * 4u,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE };
            REQUIRE(!CreateBuffer(device, &read, nullptr, &buffer));
            VkMemoryRequirements req{};
            GetBufferMemoryRequirements(device, buffer, &req);
            VkPhysicalDeviceMemoryProperties props{};
            GetPhysicalDeviceMemoryProperties(physical, &props);
            unsigned type = 0;
            constexpr auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            while (type < props.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
                (props.memoryTypes[type].propertyFlags & flags) != flags)) ++type;
            REQUIRE(type < props.memoryTypeCount);
            VkMemoryAllocateInfo alloc{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, type };
            REQUIRE(!AllocateMemory(device, &alloc, nullptr, &memory));
            REQUIRE(!BindBufferMemory(device, buffer, memory, 0));
            if (pictures)
            {
                REQUIRE(extent.width == overlay_picture::Width && extent.height == overlay_picture::Height);
                auto usage = ci.imageUsage;
                auto frame = [&]
                {
                    overlay_picture::Image image;
                    Frame(found->format, overlay.IsOpen(), &image, usage);
                    return image;
                };
                overlay_picture::Check(overlay, srgb ? "vk-srgb" : "vk", frame);
                overlay.framed = true;
                frame();
                usage &= ~VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                auto fallback = frame();
                CHECK(overlay.picture == ImTextureID_Invalid);
                CHECK(std::none_of(fallback.begin(), fallback.end(), [](unsigned c) { return (c & 0xffffff) == 0xc80000; }));
                usage = ci.imageUsage;
                frame();
                overlay.BeforeReset();
                frame();
                overlay.SetOpen(false);
                frame();
                CHECK(overlay.picture == ImTextureID_Invalid);
                overlay.framed = false;
            }
            else
            {
                if (!resize) CHECK(Frame(found->format, false) == 0);
                Frame(found->format, true);
                for (unsigned i = 0; i <= count; ++i) CHECK(Frame(found->format, true) > 10000);
                if (srgb) CHECK(Frame(found->format, false) == 0);
            }
            overlay.BeforeReset();
            DestroyBuffer(device, buffer, nullptr);
            FreeMemory(device, memory, nullptr);
            DestroySwapchainKHR(device, chain, nullptr);
        }
    };
}

TEST_CASE("overlay: Vulkan present waits, resize, format and device changes")
{
    errors = 0;
    {
        Vulkan v;
        if (!v.Start())
        {
            std::printf("  No Vulkan graphics/present device, skipping\n");
            return;
        }
        v.Open();
        v.Run(false, false);
        v.Run(true, false);
        v.Run(true, true);
        v.Close();
        CHECK(!v.overlay.context);
        v.Open();
        v.Run(false, false);
        v.Close();
    }
    CHECK(errors == 0);
}

void overlay_picture::VulkanFrames()
{
    errors = 0;
    {
        Vulkan v;
        if (!v.Start())
        {
            std::printf("  no Vulkan graphics/present device, skipped\n");
            return;
        }
        v.Open();
        v.Run(false, false, true);
        v.Run(true, true, true);
        v.Close();
    }
    CHECK(errors == 0);
}
