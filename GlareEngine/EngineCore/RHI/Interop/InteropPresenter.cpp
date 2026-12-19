#define NOMINMAX
#define VK_USE_PLATFORM_WIN32_KHR
#include "InteropPresenter.h"

#include <vulkan/vulkan.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace GlareEngine::RHI
{
    namespace
    {
        using Microsoft::WRL::ComPtr;
        constexpr auto SourceFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        constexpr auto ResourceHandle = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
        constexpr auto FenceHandle = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;

        void Check(long result, const char* operation)
        {
            if (result != 0)
                throw std::runtime_error(std::string(operation) + " failed (" + std::to_string(result) + ")");
        }

        template<class T, class F, class... Args>
        std::vector<T> Enumerate(F query, Args... args)
        {
            uint32_t count = 0;
            Check(query(args..., &count, nullptr), "Query Vulkan object count");
            std::vector<T> result(count);
            Check(query(args..., &count, result.data()), "Enumerate Vulkan objects");
            result.resize(count);
            return result;
        }

        struct SharedHandle
        {
            HANDLE Value = nullptr;
            SharedHandle(ID3D12Device* device, ID3D12DeviceChild* resource)
            {
                Check(device->CreateSharedHandle(resource, nullptr, GENERIC_ALL, nullptr, &Value),
                    "CreateSharedHandle");
            }
            ~SharedHandle() { CloseHandle(Value); }
        };

        struct Frame
        {
            ComPtr<ID3D12Resource> RenderTarget;
            VkImage Image{};
            VkDeviceMemory Memory{};
            VkSemaphore Acquired{};
            VkCommandBuffer Commands{};
            uint64_t LastUse = 0;
        };
    }

    struct InteropPresenter::Impl
    {
        ComPtr<ID3D12Device> DxDevice;
        ComPtr<ID3D12CommandQueue> DxQueue;
        ComPtr<ID3D12Fence> DxFence;
        VkInstance Instance{};
        VkPhysicalDevice Adapter{};
        VkSurfaceKHR Surface{};
        uint32_t Family{};
        VkDevice Device{};
        VkQueue Queue{};
        VkCommandPool Pool{};
        VkSemaphore Timeline{};
        uint64_t Counter = 0;
        std::array<Frame, 3> Frames{};
        VkExtent2D SourceSize{};

        VkSwapchainKHR Chain{};
        VkExtent2D Size{};
        VkFormat Format{};
        std::vector<VkImage> Images;
        std::vector<VkSemaphore> Ready;
        bool VSync = false;
        bool Stale = true;

        ~Impl()
        {
            if (Device)
            {
                vkDeviceWaitIdle(Device);
                ReleaseChain();
                ReleaseTargets();
                for (auto& frame : Frames)
                    vkDestroySemaphore(Device, frame.Acquired, nullptr);
                vkDestroySemaphore(Device, Timeline, nullptr);
                vkDestroyCommandPool(Device, Pool, nullptr);
                vkDestroyDevice(Device, nullptr);
            }
            if (Surface)
                vkDestroySurfaceKHR(Instance, Surface, nullptr);
            if (Instance)
                vkDestroyInstance(Instance, nullptr);
        }

        void CreateDevice(HWND window)
        {
            VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
            app.apiVersion = VK_API_VERSION_1_2;
            const char* extensions[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
            VkInstanceCreateInfo instance{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
            instance.pApplicationInfo = &app;
            instance.enabledExtensionCount = static_cast<uint32_t>(std::size(extensions));
            instance.ppEnabledExtensionNames = extensions;
            Check(vkCreateInstance(&instance, nullptr, &Instance), "vkCreateInstance");

            VkWin32SurfaceCreateInfoKHR surface{ VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
            surface.hinstance = GetModuleHandleW(nullptr);
            surface.hwnd = window;
            Check(vkCreateWin32SurfaceKHR(Instance, &surface, nullptr, &Surface), "vkCreateWin32SurfaceKHR");

            LUID luid = DxDevice->GetAdapterLuid();
            for (auto physical : Enumerate<VkPhysicalDevice>(vkEnumeratePhysicalDevices, Instance))
            {
                VkPhysicalDeviceIDProperties id{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES };
                VkPhysicalDeviceProperties2 props{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id };
                vkGetPhysicalDeviceProperties2(physical, &props);
                if (props.properties.apiVersion >= VK_API_VERSION_1_2 && id.deviceLUIDValid &&
                    std::memcmp(&luid, id.deviceLUID, sizeof(luid)) == 0)
                {
                    Adapter = physical;
                    break;
                }
            }
            if (!Adapter)
                throw std::runtime_error("The D3D12 adapter has no matching Vulkan 1.2 device");

            uint32_t count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(Adapter, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(Adapter, &count, families.data());
            for (Family = 0; Family < count; ++Family)
            {
                VkBool32 supported = false;
                Check(vkGetPhysicalDeviceSurfaceSupportKHR(Adapter, Family, Surface, &supported),
                    "vkGetPhysicalDeviceSurfaceSupportKHR");
                if (supported && (families[Family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
                    break;
            }
            if (Family == count)
                throw std::runtime_error("Vulkan interop requires a graphics queue with presentation support");

            float priority = 1;
            VkDeviceQueueCreateInfo queue{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
            queue.queueFamilyIndex = Family;
            queue.queueCount = 1;
            queue.pQueuePriorities = &priority;
            const char* required[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
                VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME };
            VkPhysicalDeviceTimelineSemaphoreFeatures timeline{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES };
            timeline.timelineSemaphore = true;
            VkDeviceCreateInfo device{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &timeline };
            device.queueCreateInfoCount = 1;
            device.pQueueCreateInfos = &queue;
            device.enabledExtensionCount = static_cast<uint32_t>(std::size(required));
            device.ppEnabledExtensionNames = required;
            Check(vkCreateDevice(Adapter, &device, nullptr, &Device), "vkCreateDevice (Win32 interop)");
            vkGetDeviceQueue(Device, Family, 0, &Queue);

            VkCommandPoolCreateInfo pool{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
            pool.queueFamilyIndex = Family;
            pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
            Check(vkCreateCommandPool(Device, &pool, nullptr, &Pool), "vkCreateCommandPool");
            VkCommandBufferAllocateInfo command{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
            command.commandPool = Pool;
            command.commandBufferCount = 1;
            VkSemaphoreCreateInfo binary{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
            for (auto& frame : Frames)
            {
                Check(vkAllocateCommandBuffers(Device, &command, &frame.Commands), "vkAllocateCommandBuffers");
                Check(vkCreateSemaphore(Device, &binary, nullptr, &frame.Acquired), "vkCreateSemaphore");
            }
        }

        void ShareFence()
        {
            VkSemaphoreTypeCreateInfo type{ VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO };
            type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            VkPhysicalDeviceExternalSemaphoreInfo query{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO, &type };
            query.handleType = FenceHandle;
            VkExternalSemaphoreProperties props{ VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES };
            vkGetPhysicalDeviceExternalSemaphoreProperties(Adapter, &query, &props);
            if (!(props.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT))
                throw std::runtime_error("Vulkan cannot import D3D12 fences as timeline semaphores");

            Check(DxDevice->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&DxFence)), "CreateFence");
            SharedHandle handle(DxDevice.Get(), DxFence.Get());
            VkSemaphoreCreateInfo semaphore{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type };
            Check(vkCreateSemaphore(Device, &semaphore, nullptr, &Timeline), "vkCreateSemaphore (timeline)");
            auto importFence = reinterpret_cast<PFN_vkImportSemaphoreWin32HandleKHR>(
                vkGetDeviceProcAddr(Device, "vkImportSemaphoreWin32HandleKHR"));
            if (!importFence)
                throw std::runtime_error("vkImportSemaphoreWin32HandleKHR unavailable");
            VkImportSemaphoreWin32HandleInfoKHR info{ VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR };
            info.semaphore = Timeline;
            info.handleType = FenceHandle;
            info.handle = handle.Value;
            Check(importFence(Device, &info), "vkImportSemaphoreWin32HandleKHR");
        }

        void ReleaseTargets()
        {
            for (auto& frame : Frames)
            {
                vkDestroyImage(Device, frame.Image, nullptr);
                vkFreeMemory(Device, frame.Memory, nullptr);
                frame.Image = {};
                frame.Memory = {};
                frame.RenderTarget.Reset();
            }
        }

        void CreateTargets(uint32_t width, uint32_t height)
        {
            SourceSize = { width, height };
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            heap.CreationNodeMask = heap.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = desc.DepthOrArraySize = 1;
            desc.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

            VkExternalMemoryImageCreateInfo external{ VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
            external.handleTypes = ResourceHandle;
            VkImageCreateInfo image{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &external };
            image.imageType = VK_IMAGE_TYPE_2D;
            image.format = SourceFormat;
            image.extent = { width, height, 1 };
            image.mipLevels = image.arrayLayers = 1;
            image.samples = VK_SAMPLE_COUNT_1_BIT;
            image.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            VkPhysicalDeviceExternalImageFormatInfo resource{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO };
            resource.handleType = ResourceHandle;
            VkPhysicalDeviceImageFormatInfo2 query{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &resource };
            query.type = image.imageType;
            query.format = image.format;
            query.usage = image.usage;
            VkExternalImageFormatProperties support{ VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES };
            VkImageFormatProperties2 properties{ VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &support };
            Check(vkGetPhysicalDeviceImageFormatProperties2(Adapter, &query, &properties), "Query D3D12 texture support");
            if (!(support.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT))
                throw std::runtime_error("D3D12 RGB10A2 texture import is unavailable");
            auto memoryProperties = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
                vkGetDeviceProcAddr(Device, "vkGetMemoryWin32HandlePropertiesKHR"));
            if (!memoryProperties)
                throw std::runtime_error("vkGetMemoryWin32HandlePropertiesKHR unavailable");

            for (auto& frame : Frames)
            {
                Check(DxDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON,
                    nullptr, IID_PPV_ARGS(&frame.RenderTarget)), "CreateCommittedResource (interop)");
                SharedHandle handle(DxDevice.Get(), frame.RenderTarget.Get());
                Check(vkCreateImage(Device, &image, nullptr, &frame.Image), "vkCreateImage (interop)");
                VkMemoryRequirements req{};
                vkGetImageMemoryRequirements(Device, frame.Image, &req);
                VkMemoryWin32HandlePropertiesKHR memory{ VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR };
                Check(memoryProperties(Device, ResourceHandle, handle.Value, &memory), "vkGetMemoryWin32HandlePropertiesKHR");
                const uint32_t bits = req.memoryTypeBits & memory.memoryTypeBits;
                if (!bits)
                    throw std::runtime_error("No Vulkan memory type matches the D3D12 render target");

                VkMemoryDedicatedAllocateInfo dedicated{ VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
                dedicated.image = frame.Image;
                VkImportMemoryWin32HandleInfoKHR import{ VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dedicated };
                import.handleType = ResourceHandle;
                import.handle = handle.Value;
                VkMemoryAllocateInfo allocation{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import };
                allocation.allocationSize = req.size;
                allocation.memoryTypeIndex = std::countr_zero(bits);
                Check(vkAllocateMemory(Device, &allocation, nullptr, &frame.Memory), "vkAllocateMemory (interop)");
                Check(vkBindImageMemory(Device, frame.Image, frame.Memory, 0), "vkBindImageMemory (interop)");
            }
        }

        void ReleaseChain()
        {
            for (auto semaphore : Ready)
                vkDestroySemaphore(Device, semaphore, nullptr);
            Ready.clear();
            Images.clear();
            vkDestroySwapchainKHR(Device, Chain, nullptr);
            Chain = {};
        }

        bool CreateChain(bool vsync)
        {
            VkSurfaceCapabilitiesKHR caps{};
            Check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(Adapter, Surface, &caps), "Query surface capabilities");
            Size = caps.currentExtent;
            if (Size.width == UINT32_MAX)
                Size = { std::clamp(SourceSize.width, caps.minImageExtent.width, caps.maxImageExtent.width),
                    std::clamp(SourceSize.height, caps.minImageExtent.height, caps.maxImageExtent.height) };
            if (!Size.width || !Size.height)
                return false;
            if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
                throw std::runtime_error("The Vulkan surface cannot be used as a transfer destination");

            Check(vkDeviceWaitIdle(Device), "vkDeviceWaitIdle");
            ReleaseChain();
            auto formats = Enumerate<VkSurfaceFormatKHR>(vkGetPhysicalDeviceSurfaceFormatsKHR, Adapter, Surface);
            Format = VK_FORMAT_UNDEFINED;
            for (auto surfaceFormat : formats)
            {
                if (surfaceFormat.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                    continue;
                if (surfaceFormat.format == SourceFormat)
                {
                    Format = SourceFormat;
                    break;
                }
                if (surfaceFormat.format == VK_FORMAT_B8G8R8A8_UNORM || surfaceFormat.format == VK_FORMAT_R8G8B8A8_UNORM)
                    Format = surfaceFormat.format;
            }
            if (Format == VK_FORMAT_UNDEFINED)
                throw std::runtime_error("No Vulkan SDR surface format available");
            if (NeedsBlit())
            {
                VkFormatProperties src{}, dst{};
                vkGetPhysicalDeviceFormatProperties(Adapter, SourceFormat, &src);
                vkGetPhysicalDeviceFormatProperties(Adapter, Format, &dst);
                if (!(src.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
                    !(dst.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT))
                    throw std::runtime_error("Vulkan presentation requires unsupported format conversion");
            }

            VkSwapchainCreateInfoKHR chain{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
            chain.surface = Surface;
            chain.minImageCount = std::max(3u, caps.minImageCount);
            if (caps.maxImageCount)
                chain.minImageCount = std::min(chain.minImageCount, caps.maxImageCount);
            chain.imageFormat = Format;
            chain.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
            chain.imageExtent = Size;
            chain.imageArrayLayers = 1;
            chain.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            chain.preTransform = caps.currentTransform;
            chain.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
            chain.clipped = VK_TRUE;
            chain.presentMode = VK_PRESENT_MODE_FIFO_KHR;
            if (!vsync)
            {
                auto modes = Enumerate<VkPresentModeKHR>(vkGetPhysicalDeviceSurfacePresentModesKHR, Adapter, Surface);
                if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end())
                    chain.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
                else if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end())
                    chain.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
            }
            Check(vkCreateSwapchainKHR(Device, &chain, nullptr, &Chain), "vkCreateSwapchainKHR");
            Images = Enumerate<VkImage>(vkGetSwapchainImagesKHR, Device, Chain);
            // A present wait semaphore is reusable only after its image has been acquired again.
            Ready.resize(Images.size());
            VkSemaphoreCreateInfo binary{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
            for (auto& semaphore : Ready)
                Check(vkCreateSemaphore(Device, &binary, nullptr, &semaphore), "vkCreateSemaphore (present)");
            VSync = vsync;
            Stale = false;
            return true;
        }

        bool NeedsBlit() const
        {
            return Format != SourceFormat || Size.width != SourceSize.width || Size.height != SourceSize.height;
        }

        void Record(Frame& frame, VkImage output)
        {
            const auto cmd = frame.Commands;
            VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            Check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");

            // D3D12 COMMON maps to GENERAL at each external ownership handoff.
            VkImageMemoryBarrier barriers[2]{};
            auto& src = barriers[0];
            auto& dst = barriers[1];
            src.sType = dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            src.image = frame.Image;
            src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
            src.dstQueueFamilyIndex = Family;
            src.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            dst.image = output;
            dst.srcQueueFamilyIndex = dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            dst.subresourceRange = src.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                0, nullptr, 0, nullptr, 2, barriers);

            VkImageSubresourceLayers layers{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            if (NeedsBlit())
            {
                VkImageBlit blit{};
                blit.srcSubresource = blit.dstSubresource = layers;
                blit.srcOffsets[1] = { int32_t(SourceSize.width), int32_t(SourceSize.height), 1 };
                blit.dstOffsets[1] = { int32_t(Size.width), int32_t(Size.height), 1 };
                vkCmdBlitImage(cmd, src.image, src.newLayout, dst.image, dst.newLayout, 1, &blit, VK_FILTER_NEAREST);
            }
            else
            {
                VkImageCopy copy{ layers, {}, layers, {}, { Size.width, Size.height, 1 } };
                vkCmdCopyImage(cmd, src.image, src.newLayout, dst.image, dst.newLayout, 1, &copy);
            }

            std::swap(src.srcQueueFamilyIndex, src.dstQueueFamilyIndex);
            std::swap(src.srcAccessMask, src.dstAccessMask);
            std::swap(src.oldLayout, src.newLayout);
            std::swap(dst.srcAccessMask, dst.dstAccessMask);
            dst.oldLayout = dst.newLayout;
            dst.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
                0, nullptr, 0, nullptr, 2, barriers);
            Check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
        }

        void Present(Frame& frame, bool vsync)
        {
            if ((Stale || vsync != VSync) && !CreateChain(vsync))
                return;
            if (frame.LastUse)
            {
                VkSemaphoreWaitInfo wait{ VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO };
                wait.semaphoreCount = 1;
                wait.pSemaphores = &Timeline;
                wait.pValues = &frame.LastUse;
                Check(vkWaitSemaphores(Device, &wait, UINT64_MAX), "vkWaitSemaphores");
            }
            uint32_t image = 0;
            VkResult acquired = vkAcquireNextImageKHR(Device, Chain, UINT64_MAX, frame.Acquired, nullptr, &image);
            if (acquired == VK_ERROR_OUT_OF_DATE_KHR)
            {
                Stale = true;
                return;
            }
            Stale = acquired == VK_SUBOPTIMAL_KHR;
            if (!Stale)
                Check(acquired, "vkAcquireNextImageKHR");
            Record(frame, Images[image]);

            // Odd values hand the texture to Vulkan. Even values release it back to D3D12.
            Check(DxQueue->Signal(DxFence.Get(), ++Counter), "Signal D3D12 frame");
            const VkSemaphore waits[] = { Timeline, frame.Acquired };
            const VkSemaphore signals[] = { Timeline, Ready[image] };
            const uint64_t waitValues[] = { Counter, 0 };
            const uint64_t signalValues[] = { ++Counter, 0 };
            const VkPipelineStageFlags stages[] = { VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT };
            VkTimelineSemaphoreSubmitInfo values{ VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO };
            values.waitSemaphoreValueCount = values.signalSemaphoreValueCount = 2;
            values.pWaitSemaphoreValues = waitValues;
            values.pSignalSemaphoreValues = signalValues;
            VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO, &values };
            submit.waitSemaphoreCount = submit.signalSemaphoreCount = 2;
            submit.pWaitSemaphores = waits;
            submit.pWaitDstStageMask = stages;
            submit.pSignalSemaphores = signals;
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &frame.Commands;
            Check(vkQueueSubmit(Queue, 1, &submit, nullptr), "vkQueueSubmit (interop)");
            frame.LastUse = Counter;
            Check(DxQueue->Wait(DxFence.Get(), Counter), "Wait for Vulkan presentation transfer");

            VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
            present.waitSemaphoreCount = present.swapchainCount = 1;
            present.pWaitSemaphores = &Ready[image];
            present.pSwapchains = &Chain;
            present.pImageIndices = &image;
            VkResult result = vkQueuePresentKHR(Queue, &present);
            if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
                Stale = true;
            else
                Check(result, "vkQueuePresentKHR");
        }
    };

    InteropPresenter::InteropPresenter() = default;
    InteropPresenter::~InteropPresenter() = default;

    void InteropPresenter::Initialize(HWND window, ID3D12Device* device, ID3D12CommandQueue* queue,
        uint32_t width, uint32_t height)
    {
        auto impl = std::make_unique<Impl>();
        impl->DxDevice = device;
        impl->DxQueue = queue;
        impl->CreateDevice(window);
        impl->ShareFence();
        impl->CreateTargets(width, height);
        m_Impl = std::move(impl);
    }

    void InteropPresenter::Resize(uint32_t width, uint32_t height)
    {
        if (!width || !height)
            return;
        Check(vkDeviceWaitIdle(m_Impl->Device), "vkDeviceWaitIdle (resize)");
        m_Impl->ReleaseTargets();
        m_Impl->CreateTargets(width, height);
        m_Impl->Stale = true;
    }

    ID3D12Resource* InteropPresenter::GetBuffer(uint32_t index)
    {
        return m_Impl->Frames.at(index).RenderTarget.Get();
    }

    void InteropPresenter::Present(uint32_t index, bool vsync)
    {
        m_Impl->Present(m_Impl->Frames.at(index), vsync);
    }
}

