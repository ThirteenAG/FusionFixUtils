#pragma once
#ifndef ASI_OVERLAY
#include "Disabled.hpp"
#else
#include "Overlay.hpp"
#include "backends/imgui_impl_vulkan.h"
#include <array>
#include <cmath>

namespace asi_overlay
{
    // Build imgui_impl_vulkan.cpp with IMGUI_IMPL_VULKAN_NO_PROTOTYPES. Resolve device
    // commands with the game's device dispatch and instance commands with its instance loader.
    // Present on the graphics queue immediately before vkQueuePresentKHR, after transition
    // to PRESENT_SRC_KHR. Replace all present waits with the returned semaphore if nonzero.
    // Skip split queues, protected images and chains without COLOR_ATTACHMENT usage.
    class VulkanOverlay : public Overlay
    {
    public:
        struct Target
        {
            VkInstance instance;
            VkPhysicalDevice physical;
            VkDevice device;
            VkQueue queue;
            uint32_t family;
            VkSwapchainKHR chain;
            VkFormat format;
            VkExtent2D extent;
            std::span<const VkImage> images;
            PFN_vkVoidFunction (*load)(const char*, void*);
            void* user;
            VkImageUsageFlags usage{}; // VkSwapchainCreateInfoKHR::imageUsage
        };

        VkSemaphore Present(HWND hwnd, HMODULE module, const Target& t, uint32_t index,
            std::span<const VkSemaphore> waits, VkQueue presenting)
        {
            if (!hwnd || !t.device || !t.queue || !t.chain || !t.load || !t.extent.width || !t.extent.height ||
                index >= t.images.size() || t.queue != presenting) return VK_NULL_HANDLE;
            if (context && (window != hwnd || device != t.device)) ShutdownRenderer();
            if (!Initialize(hwnd, module)) return VK_NULL_HANDLE;
            device = t.device;
            Scope scope(*this);
            if (copy && (!WantsPicture() || !(t.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)))
            {
                QueueWaitIdle(queue);
                ReleasePicture();
            }
            if (!IsOpen()) return VK_NULL_HANDLE;
            if (started && (chain != t.chain || queue != t.queue || format != t.format ||
                extent.width != t.extent.width || extent.height != t.extent.height || frames.size() != t.images.size() ||
                frames[index].image != t.images[index])) Release();
            if (!started && !Start(t))
            {
                Release();
                return VK_NULL_HANDLE;
            }
            RECT area{};
            if (!GetClientRect(hwnd, &area) || !area.right || !area.bottom) return VK_NULL_HANDLE;
            auto& frame = frames[index];
            if (!Draw(t, frame, waits))
            {
                Release();
                return VK_NULL_HANDLE;
            }
            return frame.done;
        }

        // Before vkDestroySwapchainKHR, while the queue is still valid and externally synchronized.
        void BeforeReset()
        {
            if (!context) return;
            Scope scope(*this);
            Release();
        }

        // Before vkDestroyDevice, even after device loss.
        void ShutdownRenderer()
        {
            if (!context) return;
            Scope scope(*this);
            SetOpen(false);
            Release();
            if (scope.previous == context) scope.previous = nullptr;
            Shutdown();
            device = VK_NULL_HANDLE;
        }

    private:
        struct Frame
        {
            VkImage image{};
            VkImageView view{};
            VkFramebuffer target{};
            VkCommandBuffer cmd{};
            VkFence fence{};
            VkSemaphore done{};
        };
        std::vector<Frame> frames;
        std::vector<VkFence> buffers;
        size_t next = 0;
        VkDevice device{};
        VkQueue queue{};
        VkSwapchainKHR chain{};
        VkExtent2D extent{};
        VkFormat format{};
        VkCommandPool pool{};
        VkRenderPass pass{};
        bool started = false;

        PFN_vkGetPhysicalDeviceQueueFamilyProperties GetPhysicalDeviceQueueFamilyProperties{};
        PFN_vkCreateRenderPass CreateRenderPass{};
        PFN_vkCreateCommandPool CreateCommandPool{};
        PFN_vkAllocateCommandBuffers AllocateCommandBuffers{};
        PFN_vkCreateImageView CreateImageView{};
        PFN_vkCreateFramebuffer CreateFramebuffer{};
        PFN_vkCreateFence CreateFence{};
        PFN_vkCreateSemaphore CreateSemaphore{};
        PFN_vkWaitForFences WaitForFences{};
        PFN_vkResetFences ResetFences{};
        PFN_vkResetCommandBuffer ResetCommandBuffer{};
        PFN_vkBeginCommandBuffer BeginCommandBuffer{};
        PFN_vkCmdBeginRenderPass CmdBeginRenderPass{};
        PFN_vkCmdEndRenderPass CmdEndRenderPass{};
        PFN_vkEndCommandBuffer EndCommandBuffer{};
        PFN_vkQueueSubmit QueueSubmit{};
        PFN_vkQueueWaitIdle QueueWaitIdle{};
        PFN_vkDestroyCommandPool DestroyCommandPool{};
        PFN_vkDestroyFramebuffer DestroyFramebuffer{};
        PFN_vkDestroyImageView DestroyImageView{};
        PFN_vkDestroyFence DestroyFence{};
        PFN_vkDestroySemaphore DestroySemaphore{};
        PFN_vkDestroyRenderPass DestroyRenderPass{};

        bool Start(const Target& t)
        {
#define ASI_VK_LOAD(name) if (!(name = reinterpret_cast<PFN_vk##name>(t.load("vk" #name, t.user)))) return false
            ASI_VK_LOAD(GetPhysicalDeviceQueueFamilyProperties);
            ASI_VK_LOAD(CreateRenderPass);
            ASI_VK_LOAD(CreateCommandPool);
            ASI_VK_LOAD(AllocateCommandBuffers);
            ASI_VK_LOAD(CreateImageView);
            ASI_VK_LOAD(CreateFramebuffer);
            ASI_VK_LOAD(CreateFence);
            ASI_VK_LOAD(CreateSemaphore);
            ASI_VK_LOAD(WaitForFences);
            ASI_VK_LOAD(ResetFences);
            ASI_VK_LOAD(ResetCommandBuffer);
            ASI_VK_LOAD(BeginCommandBuffer);
            ASI_VK_LOAD(CmdBeginRenderPass);
            ASI_VK_LOAD(CmdEndRenderPass);
            ASI_VK_LOAD(EndCommandBuffer);
            ASI_VK_LOAD(QueueSubmit);
            ASI_VK_LOAD(QueueWaitIdle);
            ASI_VK_LOAD(DestroyCommandPool);
            ASI_VK_LOAD(DestroyFramebuffer);
            ASI_VK_LOAD(DestroyImageView);
            ASI_VK_LOAD(DestroyFence);
            ASI_VK_LOAD(DestroySemaphore);
            ASI_VK_LOAD(DestroyRenderPass);
#undef ASI_VK_LOAD
            uint32_t count = 0;
            GetPhysicalDeviceQueueFamilyProperties(t.physical, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            GetPhysicalDeviceQueueFamilyProperties(t.physical, &count, families.data());
            if (t.family >= count || !(families[t.family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) return false;
            if (!ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_0, t.load, t.user)) return false;
            queue = t.queue;
            chain = t.chain;
            extent = t.extent;
            format = t.format;
            VkAttachmentDescription color{ 0, format, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_LOAD,
                VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR };
            VkAttachmentReference ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
            VkSubpassDescription sub{};
            sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            sub.colorAttachmentCount = 1;
            sub.pColorAttachments = &ref;
            VkSubpassDependency dependency{ VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT };
            VkRenderPassCreateInfo rp{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 1, &color, 1, &sub, 1, &dependency };
            VkCommandPoolCreateInfo cp{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
                VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, t.family };
            if (CreateRenderPass(device, &rp, nullptr, &pass) || CreateCommandPool(device, &cp, nullptr, &pool)) return false;
            frames.resize(t.images.size());
            for (size_t i = 0; i < frames.size(); ++i)
            {
                auto& f = frames[i];
                f.image = t.images[i];
                VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, f.image,
                    VK_IMAGE_VIEW_TYPE_2D, format, {}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
                VkFramebufferCreateInfo fb{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, pass,
                    1, &f.view, extent.width, extent.height, 1 };
                VkCommandBufferAllocateInfo alloc{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
                    pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
                VkFenceCreateInfo fence{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, VK_FENCE_CREATE_SIGNALED_BIT };
                VkSemaphoreCreateInfo sem{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
                if (CreateImageView(device, &view, nullptr, &f.view) || CreateFramebuffer(device, &fb, nullptr, &f.target) ||
                    AllocateCommandBuffers(device, &alloc, &f.cmd) || CreateFence(device, &fence, nullptr, &f.fence) ||
                    CreateSemaphore(device, &sem, nullptr, &f.done)) return false;
            }
            ImGui_ImplVulkan_InitInfo info{};
            info.ApiVersion = VK_API_VERSION_1_0;
            info.Instance = t.instance;
            info.PhysicalDevice = t.physical;
            info.Device = device;
            info.Queue = queue;
            info.QueueFamily = t.family;
            info.DescriptorPoolSize = 64;
            info.MinImageCount = 2;
            info.ImageCount = std::max(2u, uint32_t(frames.size()));
            buffers.resize(info.ImageCount);
            info.PipelineInfoMain.RenderPass = pass;
            return started = ImGui_ImplVulkan_Init(&info);
        }

        static void Linearize(ImDrawData* data)
        {
            static const auto table = []
            {
                std::array<unsigned, 256> values{};
                for (unsigned i = 0; i < 256; ++i)
                {
                    float c = i / 255.f;
                    values[i] = unsigned(0.5f + 255 * (c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f)));
                }
                return values;
            }();
            for (auto list : data->CmdLists)
                for (auto& vertex : list->VtxBuffer)
                {
                    auto c = vertex.col;
                    vertex.col = (c & 0xff000000u) | table[c & 255] | (table[(c >> 8) & 255] << 8) | (table[(c >> 16) & 255] << 16);
                }
        }

        VkImage copy{};
        VkDeviceMemory memory{};
        VkImageView copyView{};
        VkDescriptorSet descriptor{};
        VkExtent3D size{};
        bool scale{};
        PFN_vkDestroyImage DestroyImage{};
        PFN_vkFreeMemory FreeMemory{};
        PFN_vkCmdPipelineBarrier CmdPipelineBarrier{};
        PFN_vkCmdBlitImage CmdBlitImage{};
        PFN_vkCmdCopyImage CmdCopyImage{};

        void ReleasePicture()
        {
            if (descriptor) ImGui_ImplVulkan_RemoveTexture(descriptor);
            if (copyView) DestroyImageView(device, copyView, nullptr);
            if (copy) DestroyImage(device, copy, nullptr);
            if (memory) FreeMemory(device, memory, nullptr);
            descriptor = VK_NULL_HANDLE;
            copyView = VK_NULL_HANDLE;
            copy = VK_NULL_HANDLE;
            memory = VK_NULL_HANDLE;
            picture = ImTextureID_Invalid;
        }

        bool CreatePicture(const Target& t)
        {
#define ASI_VK_PICTURE(name) reinterpret_cast<PFN_vk##name>(t.load("vk" #name, t.user))
            auto properties = ASI_VK_PICTURE(GetPhysicalDeviceFormatProperties);
            auto types = ASI_VK_PICTURE(GetPhysicalDeviceMemoryProperties);
            auto create = ASI_VK_PICTURE(CreateImage);
            auto requirements = ASI_VK_PICTURE(GetImageMemoryRequirements);
            auto allocate = ASI_VK_PICTURE(AllocateMemory);
            auto bind = ASI_VK_PICTURE(BindImageMemory);
            DestroyImage = ASI_VK_PICTURE(DestroyImage);
            FreeMemory = ASI_VK_PICTURE(FreeMemory);
            CmdPipelineBarrier = ASI_VK_PICTURE(CmdPipelineBarrier);
            CmdBlitImage = ASI_VK_PICTURE(CmdBlitImage);
            CmdCopyImage = ASI_VK_PICTURE(CmdCopyImage);
#undef ASI_VK_PICTURE
            if (!properties || !types || !create || !requirements || !allocate || !bind ||
                !DestroyImage || !FreeMemory || !CmdPipelineBarrier || !CmdCopyImage) return false;
            VkFormatProperties props{};
            properties(t.physical, format, &props);
            constexpr auto sampling = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
            if ((props.optimalTilingFeatures & sampling) != sampling) return false;
            constexpr auto blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
            scale = CmdBlitImage && (props.optimalTilingFeatures & blit) == blit;
            size = { extent.width, extent.height, 1 };
            if (scale) size = { std::max(1u, extent.width / 2), std::max(1u, extent.height / 2), 1 };
            VkImageCreateInfo image{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D, format,
                size, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT };
            if (create(device, &image, nullptr, &copy)) return false;
            VkMemoryRequirements req{};
            requirements(device, copy, &req);
            VkPhysicalDeviceMemoryProperties heaps{};
            types(t.physical, &heaps);
            uint32_t type = 0;
            while (type < heaps.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
                !(heaps.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))) ++type;
            if (type == heaps.memoryTypeCount) return false;
            VkMemoryAllocateInfo alloc{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, type };
            if (allocate(device, &alloc, nullptr, &memory) || bind(device, copy, memory, 0)) return false;
            VkImageViewCreateInfo view{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, copy,
                VK_IMAGE_VIEW_TYPE_2D, format, {}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
            view.components.a = VK_COMPONENT_SWIZZLE_ONE;
            if (CreateImageView(device, &view, nullptr, &copyView)) return false;
            descriptor = ImGui_ImplVulkan_AddTexture(copyView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            return descriptor != VK_NULL_HANDLE;
        }

        void CopyPicture(const Target& t, Frame& f)
        {
            if (!copy && !CreatePicture(t)) return ReleasePicture();
            // The previous draw must finish sampling before this queue overwrites the copy.
            VkImageMemoryBarrier barriers[]{
                { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                    VK_QUEUE_FAMILY_IGNORED, f.image, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } },
                { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                    VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                    VK_QUEUE_FAMILY_IGNORED, copy, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } }
            };
            CmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0, 0, nullptr, 0, nullptr, 2, barriers);
            VkImageSubresourceLayers layer{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            if (scale)
            {
                VkImageBlit region{ layer, { {}, { int(extent.width), int(extent.height), 1 } },
                    layer, { {}, { int(size.width), int(size.height), 1 } } };
                CmdBlitImage(f.cmd, f.image, barriers[0].newLayout, copy, barriers[1].newLayout, 1, &region, VK_FILTER_LINEAR);
            }
            else
            {
                VkImageCopy region{ layer, {}, layer, {}, size };
                CmdCopyImage(f.cmd, f.image, barriers[0].newLayout, copy, barriers[1].newLayout, 1, &region);
            }
            for (auto& b : barriers)
            {
                std::swap(b.oldLayout, b.newLayout);
                std::swap(b.srcAccessMask, b.dstAccessMask);
            }
            barriers[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            barriers[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            CmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                0, 0, nullptr, 0, nullptr, 2, barriers);
            picture = ImTextureID(descriptor);
        }

        bool Draw(const Target& t, Frame& f, std::span<const VkSemaphore> waits)
        {
            // ImGui cycles vertex buffers in submission order, independent of acquisition order.
            auto& prior = buffers[next];
            if (WaitForFences(device, 1, &f.fence, VK_TRUE, UINT64_MAX) ||
                (prior && prior != f.fence && WaitForFences(device, 1, &prior, VK_TRUE, UINT64_MAX))) return false;
            VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
            if (ResetCommandBuffer(f.cmd, 0) || BeginCommandBuffer(f.cmd, &begin)) return false;
            if (WantsPicture() && (t.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) CopyPicture(t, f);
            ImGui_ImplVulkan_NewFrame();
            NewFrame(float(extent.width), float(extent.height), true);
            auto data = ImGui::GetDrawData();
            if (format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_A8B8G8R8_SRGB_PACK32)
                Linearize(data);
            VkRenderPassBeginInfo render{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, pass, f.target, { {}, extent } };
            CmdBeginRenderPass(f.cmd, &render, VK_SUBPASS_CONTENTS_INLINE);
            ImGui_ImplVulkan_RenderDrawData(data, f.cmd);
            CmdEndRenderPass(f.cmd);
            if (EndCommandBuffer(f.cmd) || ResetFences(device, 1, &f.fence)) return false;
            std::vector<VkPipelineStageFlags> stages(waits.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, uint32_t(waits.size()), waits.data(),
                stages.data(), 1, &f.cmd, 1, &f.done };
            if (QueueSubmit(queue, 1, &submit, f.fence)) return false;
            prior = f.fence;
            next = (next + 1) % buffers.size();
            return true;
        }

        void Release()
        {
            if (started)
            {
                QueueWaitIdle(queue);
                ReleasePicture();
                ImGui_ImplVulkan_Shutdown();
            }
            if (pool) DestroyCommandPool(device, pool, nullptr);
            for (auto& f : frames)
            {
                if (f.target) DestroyFramebuffer(device, f.target, nullptr);
                if (f.view) DestroyImageView(device, f.view, nullptr);
                if (f.fence) DestroyFence(device, f.fence, nullptr);
                if (f.done) DestroySemaphore(device, f.done, nullptr);
            }
            if (pass) DestroyRenderPass(device, pass, nullptr);
            frames.clear();
            buffers.clear();
            next = 0;
            pool = VK_NULL_HANDLE;
            pass = VK_NULL_HANDLE;
            started = false;
        }
    };
}
#endif
