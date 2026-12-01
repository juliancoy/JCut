#include "joverlay.h"

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_vulkan.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <vulkan/vulkan.h>
#include <cmath>
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cstring>

namespace joverlay {
namespace {
GLFWwindow* gActiveWindow = nullptr;
bool gActiveTransparent = false;
bool gWindowModeChanged = false;
bool gSwapchainRebuild = false;

VkAllocationCallbacks* gAllocator = nullptr;
VkInstance gInstance = VK_NULL_HANDLE;
VkPhysicalDevice gPhysicalDevice = VK_NULL_HANDLE;
VkDevice gDevice = VK_NULL_HANDLE;
uint32_t gQueueFamily = UINT32_MAX;
VkQueue gQueue = VK_NULL_HANDLE;
VkDescriptorPool gDescriptorPool = VK_NULL_HANDLE;
VkPipelineCache gPipelineCache = VK_NULL_HANDLE;
ImGui_ImplVulkanH_Window gWindowData;
void checkVk(VkResult result);
struct TextureResource { VkImage image; VkDeviceMemory memory; VkImageView view; VkDescriptorSet set; };
std::vector<TextureResource> gTextures;
VkCommandPool gUploadPool = VK_NULL_HANDLE;

uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(gPhysicalDevice, &properties);
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
    return UINT32_MAX;
}

VkCommandBuffer beginUpload() {
    if (!gUploadPool) {
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.queueFamilyIndex = gQueueFamily;
        checkVk(vkCreateCommandPool(gDevice, &poolInfo, gAllocator, &gUploadPool));
    }
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = gUploadPool; alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; alloc.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    checkVk(vkAllocateCommandBuffers(gDevice, &alloc, &command));
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(command, &begin));
    return command;
}

void endUpload(VkCommandBuffer command) {
    checkVk(vkEndCommandBuffer(command));
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1; submit.pCommandBuffers = &command;
    checkVk(vkQueueSubmit(gQueue, 1, &submit, VK_NULL_HANDLE));
    checkVk(vkQueueWaitIdle(gQueue));
    vkResetCommandPool(gDevice, gUploadPool, 0);
}

void checkVk(VkResult result)
{
    if (result != VK_SUCCESS) {
        std::fprintf(stderr, "JOverlay Vulkan error: %d\n", result);
        if (result < 0) std::abort();
    }
}

bool setupVulkan(const char** extensions, uint32_t extensionCount)
{
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "JOverlay";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instanceInfo{};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &app;
    instanceInfo.enabledExtensionCount = extensionCount;
    instanceInfo.ppEnabledExtensionNames = extensions;
    if (vkCreateInstance(&instanceInfo, gAllocator, &gInstance) != VK_SUCCESS) return false;

    uint32_t gpuCount = 0;
    checkVk(vkEnumeratePhysicalDevices(gInstance, &gpuCount, nullptr));
    if (gpuCount == 0) return false;
    std::vector<VkPhysicalDevice> devices(gpuCount);
    checkVk(vkEnumeratePhysicalDevices(gInstance, &gpuCount, devices.data()));
    gPhysicalDevice = devices.front();

    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gPhysicalDevice, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(gPhysicalDevice, &familyCount, families.data());
    for (uint32_t i = 0; i < familyCount; ++i) {
        if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { gQueueFamily = i; break; }
    }
    if (gQueueFamily == UINT32_MAX) return false;

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = gQueueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    const char* deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo deviceInfo{};
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = 1;
    deviceInfo.ppEnabledExtensionNames = deviceExtensions;
    if (vkCreateDevice(gPhysicalDevice, &deviceInfo, gAllocator, &gDevice) != VK_SUCCESS) return false;
    vkGetDeviceQueue(gDevice, gQueueFamily, 0, &gQueue);

    VkDescriptorPoolSize poolSizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1024},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1024},
    };
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets = 2048;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = poolSizes;
    return vkCreateDescriptorPool(gDevice, &poolInfo, gAllocator, &gDescriptorPool) == VK_SUCCESS;
}

void cleanupVulkan()
{
    vkDeviceWaitIdle(gDevice);
    if (gUploadPool) vkDestroyCommandPool(gDevice, gUploadPool, gAllocator);
    gUploadPool = VK_NULL_HANDLE;
    ImGui_ImplVulkanH_DestroyWindow(gInstance, gDevice, &gWindowData, gAllocator);
    vkDestroyDescriptorPool(gDevice, gDescriptorPool, gAllocator);
    vkDestroyDevice(gDevice, gAllocator);
    vkDestroyInstance(gInstance, gAllocator);
}

void cleanupTextures()
{
    for (const auto& texture : gTextures) {
        ImGui_ImplVulkan_RemoveTexture(texture.set);
        vkDestroyImageView(gDevice, texture.view, gAllocator);
        vkDestroyImage(gDevice, texture.image, gAllocator);
        vkFreeMemory(gDevice, texture.memory, gAllocator);
    }
    gTextures.clear();
}

bool renderFrame(ImDrawData* drawData, const ImVec4& clear)
{
    VkSemaphore imageAcquired = gWindowData.FrameSemaphores[gWindowData.SemaphoreIndex].ImageAcquiredSemaphore;
    VkSemaphore renderComplete = gWindowData.FrameSemaphores[gWindowData.SemaphoreIndex].RenderCompleteSemaphore;
    VkResult result = vkAcquireNextImageKHR(gDevice, gWindowData.Swapchain, UINT64_MAX, imageAcquired,
                                             VK_NULL_HANDLE, &gWindowData.FrameIndex);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        gSwapchainRebuild = true;
        return false;
    }
    if (result == VK_SUBOPTIMAL_KHR) gSwapchainRebuild = true;
    else checkVk(result);
    ImGui_ImplVulkanH_Frame* frame = &gWindowData.Frames[gWindowData.FrameIndex];
    checkVk(vkWaitForFences(gDevice, 1, &frame->Fence, VK_TRUE, UINT64_MAX));
    checkVk(vkResetFences(gDevice, 1, &frame->Fence));
    checkVk(vkResetCommandPool(gDevice, frame->CommandPool, 0));
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkVk(vkBeginCommandBuffer(frame->CommandBuffer, &begin));
    VkClearValue clearValue{{clear.x, clear.y, clear.z, clear.w}};
    VkRenderPassBeginInfo pass{};
    pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    pass.renderPass = gWindowData.RenderPass;
    pass.framebuffer = frame->Framebuffer;
    pass.renderArea.extent = {static_cast<uint32_t>(gWindowData.Width), static_cast<uint32_t>(gWindowData.Height)};
    pass.clearValueCount = 1;
    pass.pClearValues = &clearValue;
    vkCmdBeginRenderPass(frame->CommandBuffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(drawData, frame->CommandBuffer);
    vkCmdEndRenderPass(frame->CommandBuffer);
    checkVk(vkEndCommandBuffer(frame->CommandBuffer));
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &imageAcquired;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &frame->CommandBuffer;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &renderComplete;
    checkVk(vkQueueSubmit(gQueue, 1, &submit, frame->Fence));
    return true;
}

void presentFrame()
{
    VkSemaphore renderComplete = gWindowData.FrameSemaphores[gWindowData.SemaphoreIndex].RenderCompleteSemaphore;
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &renderComplete;
    info.swapchainCount = 1;
    info.pSwapchains = &gWindowData.Swapchain;
    info.pImageIndices = &gWindowData.FrameIndex;
    const VkResult result = vkQueuePresentKHR(gQueue, &info);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR)
        gSwapchainRebuild = true;
    else
        checkVk(result);
    gWindowData.SemaphoreIndex = (gWindowData.SemaphoreIndex + 1) % gWindowData.SemaphoreCount;
}

} // namespace

Texture loadTexture(const std::string& path)
{
    int width = 0, height = 0, channels = 0;
    stbi_uc* pixels = stbi_load(path.c_str(), &width, &height, &channels, 4);
    if (!pixels || width <= 0 || height <= 0 || !gDevice) { stbi_image_free(pixels); return {}; }
    const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * 4;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory bufferMemory = VK_NULL_HANDLE;
    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = size; bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    checkVk(vkCreateBuffer(gDevice, &bufferInfo, gAllocator, &buffer));
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(gDevice, buffer, &requirements);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memoryType(requirements.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    checkVk(vkAllocateMemory(gDevice, &allocation, gAllocator, &bufferMemory));
    checkVk(vkBindBufferMemory(gDevice, buffer, bufferMemory, 0));
    void* mapped = nullptr;
    checkVk(vkMapMemory(gDevice, bufferMemory, 0, size, 0, &mapped));
    std::memcpy(mapped, pixels, static_cast<std::size_t>(size));
    vkUnmapMemory(gDevice, bufferMemory);
    stbi_image_free(pixels);

    TextureResource resource{};
    VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imageInfo.imageType = VK_IMAGE_TYPE_2D; imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.extent = {static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1};
    imageInfo.mipLevels = 1; imageInfo.arrayLayers = 1; imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    checkVk(vkCreateImage(gDevice, &imageInfo, gAllocator, &resource.image));
    vkGetImageMemoryRequirements(gDevice, resource.image, &requirements);
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    checkVk(vkAllocateMemory(gDevice, &allocation, gAllocator, &resource.memory));
    checkVk(vkBindImageMemory(gDevice, resource.image, resource.memory, 0));

    VkCommandBuffer command = beginUpload();
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcAccessMask = 0; barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.image = resource.image; barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = imageInfo.extent;
    vkCmdCopyBufferToImage(command, buffer, resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &barrier);
    endUpload(command);
    vkDestroyBuffer(gDevice, buffer, gAllocator);
    vkFreeMemory(gDevice, bufferMemory, gAllocator);
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = resource.image; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = imageInfo.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    checkVk(vkCreateImageView(gDevice, &view, gAllocator, &resource.view));
    resource.set = ImGui_ImplVulkan_AddTexture(resource.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    gTextures.push_back(resource);
    return {reinterpret_cast<void*>(resource.set), width, height};
}

int runVulkanWindow(const WindowOptions& options, const FrameCallback& callback)
{
#ifdef __linux__
    if (std::getenv("WAYLAND_DISPLAY"))
        glfwInitHint(GLFW_PLATFORM, GLFW_PLATFORM_WAYLAND);
#endif
    if (!glfwInit() || !glfwVulkanSupported()) return 2;
#ifdef __linux__
    std::fprintf(stderr, "JOverlay: GLFW platform=%s\n",
        glfwGetPlatform() == GLFW_PLATFORM_WAYLAND ? "Wayland" :
        glfwGetPlatform() == GLFW_PLATFORM_X11 ? "X11" : "other");
#endif
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_TRUE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, options.transparent ? GLFW_TRUE : GLFW_FALSE);
    glfwWindowHint(GLFW_FLOATING, options.alwaysOnTop ? GLFW_TRUE : GLFW_FALSE);
    GLFWmonitor* monitor = options.fullscreen ? glfwGetPrimaryMonitor() : nullptr;
    const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr;
    const int width = mode ? mode->width : options.width;
    const int height = mode ? mode->height : options.height;
    GLFWwindow* window = glfwCreateWindow(width, height, options.title.c_str(), monitor, nullptr);
    if (!window) { glfwTerminate(); return 2; }
    gActiveWindow = window;
    gActiveTransparent = options.transparent;
    gWindowModeChanged = false;
    gSwapchainRebuild = false;
#ifdef GLFW_MOUSE_PASSTHROUGH
    if (options.clickThrough) glfwSetWindowAttrib(window, GLFW_MOUSE_PASSTHROUGH, GLFW_TRUE);
#else
    (void)options.clickThrough;
#endif

    uint32_t extensionCount = 0;
    const char** extensions = glfwGetRequiredInstanceExtensions(&extensionCount);
    if (!setupVulkan(extensions, extensionCount)) return 3;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    checkVk(glfwCreateWindowSurface(gInstance, window, gAllocator, &surface));
    VkBool32 present = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(gPhysicalDevice, gQueueFamily, surface, &present);
    if (!present) return 3;
    int framebufferWidth = 0, framebufferHeight = 0;
    glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
    gWindowData.Surface = surface;
    const VkFormat formats[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    gWindowData.SurfaceFormat = ImGui_ImplVulkanH_SelectSurfaceFormat(
        gPhysicalDevice, surface, formats, 2, VK_COLORSPACE_SRGB_NONLINEAR_KHR);
    const VkPresentModeKHR presentModes[] = {VK_PRESENT_MODE_FIFO_KHR};
    gWindowData.PresentMode = ImGui_ImplVulkanH_SelectPresentMode(
        gPhysicalDevice, surface, presentModes, 1);
    ImGui_ImplVulkanH_CreateOrResizeWindow(gInstance, gPhysicalDevice, gDevice, &gWindowData,
        gQueueFamily, gAllocator, framebufferWidth, framebufferHeight, 2, 0);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::StyleColorsDark();
    ImGui_ImplGlfw_InitForVulkan(window, true);
    ImGui_ImplVulkan_InitInfo init{};
    init.Instance = gInstance;
    init.PhysicalDevice = gPhysicalDevice;
    init.Device = gDevice;
    init.QueueFamily = gQueueFamily;
    init.Queue = gQueue;
    init.PipelineCache = gPipelineCache;
    init.DescriptorPool = gDescriptorPool;
    init.MinImageCount = 2;
    init.ImageCount = gWindowData.ImageCount;
    init.PipelineInfoMain.RenderPass = gWindowData.RenderPass;
    init.PipelineInfoMain.Subpass = 0;
    init.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    init.CheckVkResultFn = checkVk;
    if (!ImGui_ImplVulkan_Init(&init)) return 3;
    std::filesystem::path fontPath = "assets/fonts/Roboto-Medium.ttf";
#ifdef __linux__
    std::error_code executableError;
    const std::filesystem::path executable =
        std::filesystem::read_symlink("/proc/self/exe", executableError);
    if (!executableError) {
        const auto executableFont =
            executable.parent_path() / "assets/fonts/Roboto-Medium.ttf";
        if (std::filesystem::exists(executableFont)) fontPath = executableFont;
    }
#endif
    if (std::filesystem::exists(fontPath)) {
        ImGui::GetIO().Fonts->AddFontFromFileTTF(fontPath.c_str(), 26.0f);
    } else {
        ImGui::GetIO().Fonts->AddFontDefault();
    }
#ifdef __linux__
    const std::filesystem::path cjkFonts[] = {
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJKsc-Regular.otf"};
    for (const auto& cjkFont : cjkFonts) {
        if (!std::filesystem::exists(cjkFont)) continue;
        ImFontConfig merge;
        merge.MergeMode = true;
        merge.PixelSnapH = true;
        ImGui::GetIO().Fonts->AddFontFromFileTTF(cjkFont.c_str(), 26.0f, &merge,
            ImGui::GetIO().Fonts->GetGlyphRangesChineseSimplifiedCommon());
        break;
    }
#endif

    const auto started = std::chrono::steady_clock::now();
    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
            glfwWaitEventsTimeout(0.1);
            continue;
        }
        glfwGetFramebufferSize(window, &framebufferWidth, &framebufferHeight);
        if (framebufferWidth > 0 && framebufferHeight > 0 &&
            (gSwapchainRebuild || gWindowData.Width != framebufferWidth ||
             gWindowData.Height != framebufferHeight)) {
            vkDeviceWaitIdle(gDevice);
            ImGui_ImplVulkan_SetMinImageCount(2);
            ImGui_ImplVulkanH_CreateOrResizeWindow(gInstance, gPhysicalDevice, gDevice, &gWindowData,
                gQueueFamily, gAllocator, framebufferWidth, framebufferHeight, 2, 0);
            gSwapchainRebuild = false;
        }
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        callback(elapsed, framebufferWidth, framebufferHeight);
        ImGui::Render();
        const ImVec4 clear = options.transparent ? ImVec4(0, 0, 0, 0) : ImVec4(0.025f, 0.035f, 0.055f, 1);
        if (renderFrame(ImGui::GetDrawData(), clear)) presentFrame();
    }
    vkDeviceWaitIdle(gDevice);
    cleanupTextures();
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    cleanupVulkan();
    gActiveWindow = nullptr;
    glfwDestroyWindow(window);
    glfwTerminate();
    return gWindowModeChanged ? WindowModeChanged : 0;
}

void setWordsOnlyWindowMode(bool enabled)
{
    if (!gActiveWindow) return;
    glfwSetWindowAttrib(gActiveWindow, GLFW_FLOATING, enabled ? GLFW_TRUE : GLFW_FALSE);
    glfwSetWindowAttrib(gActiveWindow, GLFW_DECORATED, GLFW_TRUE);
    glfwSetWindowAttrib(gActiveWindow, GLFW_RESIZABLE, GLFW_TRUE);
    // JTranslate keeps an alpha-capable surface in both modes and paints an
    // opaque root in normal mode. No compositor surface recreation is needed.
    (void)gActiveTransparent;
}

void requestWindowClose()
{
    if (gActiveWindow) glfwSetWindowShouldClose(gActiveWindow, GLFW_TRUE);
}

void drawSubtitle(ImDrawList* draw, const ImVec2& display, const std::string& text,
                  const Style& style, float progress,
                  const std::vector<std::string>& highlightedTerms)
{
    if (!draw || text.empty()) return;
    ImFont* font = ImGui::GetFont();
    const float maxWidth = std::min(style.boxWidth, display.x - 32.0f);
    const ImVec2 measured = font->CalcTextSizeA(style.fontPixels, FLT_MAX, maxWidth, text.c_str());
    const float centerX = style.centerX >= 0.0f ? style.centerX : display.x * 0.5f;
    const float top = style.centerY >= 0.0f
        ? style.centerY - measured.y * 0.5f - style.paddingY
        : display.y - style.bottomMargin - measured.y - style.paddingY * 2.0f;
    const ImVec2 min(centerX - measured.x * 0.5f - style.paddingX, top);
    const ImVec2 max(min.x + measured.x + style.paddingX * 2.0f,
                     min.y + measured.y + style.paddingY * 2.0f);
    draw->AddRectFilled(ImVec2(min.x + 4, min.y + 5), ImVec2(max.x + 4, max.y + 5),
                        style.shadowColor, style.cornerRadius);
    draw->AddRectFilled(min, max, style.backgroundColor, style.cornerRadius);
    const ImVec2 origin(min.x + style.paddingX, min.y + style.paddingY);
    if (highlightedTerms.empty()) {
        draw->AddText(font, style.fontPixels, origin, style.textColor, text.c_str(), nullptr, maxWidth);
    } else {
        std::string folded = text;
        for (char& character : folded) {
            const unsigned char byte = static_cast<unsigned char>(character);
            if (byte < 128) character = static_cast<char>(std::tolower(byte));
        }
        std::vector<bool> highlighted(text.size(), false);
        for (std::string term : highlightedTerms) {
            for (char& character : term) {
                const unsigned char byte = static_cast<unsigned char>(character);
                if (byte < 128) character = static_cast<char>(std::tolower(byte));
            }
            if (term.empty()) continue;
            for (std::size_t position = 0;
                 (position = folded.find(term, position)) != std::string::npos;
                 position += term.size()) {
                std::fill(highlighted.begin() + static_cast<std::ptrdiff_t>(position),
                          highlighted.begin() + static_cast<std::ptrdiff_t>(
                              std::min(text.size(), position + term.size())), true);
            }
        }
        float x = origin.x;
        float y = origin.y;
        const float lineHeight = style.fontPixels * 1.15f;
        for (std::size_t position = 0; position < text.size();) {
            std::size_t next = position + 1;
            while (next < text.size() &&
                   (static_cast<unsigned char>(text[next]) & 0xc0) == 0x80) ++next;
            const ImVec2 size = font->CalcTextSizeA(style.fontPixels, FLT_MAX, 0.0f,
                                                     text.data() + position, text.data() + next);
            if (x > origin.x && x + size.x > origin.x + maxWidth) {
                x = origin.x;
                y += lineHeight;
                if (text[position] == ' ') { position = next; continue; }
            }
            draw->AddText(font, style.fontPixels, ImVec2(x, y),
                          highlighted[position] ? style.highlightTextColor : style.textColor,
                          text.data() + position, text.data() + next);
            x += size.x;
            position = next;
        }
    }
    if (progress >= 0.0f) {
        const float x = min.x + (max.x - min.x) * std::clamp(progress, 0.0f, 1.0f);
        draw->AddRectFilled(ImVec2(min.x, max.y - 4), ImVec2(x, max.y), style.highlightTextColor, 2.0f);
    }
}

bool loadTrack(const std::string& path, Track* track, std::string* error)
{
    if (!track) return false;
    std::ifstream input(path);
    if (!input) { if (error) *error = "Could not open track: " + path; return false; }
    try {
        nlohmann::json json = nlohmann::json::parse(input);
        track->title = json.value("title", "Untitled");
        track->artist = json.value("artist", "");
        track->audioPath = json.value("audio", "");
        track->cues.clear();
        for (const auto& item : json.at("cues")) {
            track->cues.push_back({item.at("start").get<double>(), item.at("end").get<double>(),
                                   item.at("text").get<std::string>()});
        }
        std::sort(track->cues.begin(), track->cues.end(),
                  [](const Cue& a, const Cue& b) { return a.startSeconds < b.startSeconds; });
        return true;
    } catch (const std::exception& exception) {
        if (error) *error = exception.what();
        return false;
    }
}

const Cue* activeCue(const Track& track, double seconds)
{
    auto found = std::find_if(track.cues.begin(), track.cues.end(), [seconds](const Cue& cue) {
        return seconds >= cue.startSeconds && seconds < cue.endSeconds;
    });
    return found == track.cues.end() ? nullptr : &*found;
}

} // namespace joverlay
