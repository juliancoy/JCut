#include "gpu_export_pipeline.h"
#include "editor_grading_core.h"
#include "standalone_timeline_renderer.h"
#include "vulkan_compositor_core.h"
#include "vulkan_hardware_frame_import_core.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unistd.h>
#include <vector>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/hwcontext.h>
#if JCUT_HAS_CUDA_DRIVER
#include <cuda.h>
#include <libavutil/hwcontext_cuda.h>
#endif
}

namespace jcut::standalone_render {
#if JCUT_HAS_CUDA_DRIVER
namespace {
void check(VkResult r, const char *operation) {
  if (r != VK_SUCCESS)
    throw std::runtime_error(std::string(operation) + ": Vulkan " +
                             std::to_string(r));
}
void cudaCheck(CUresult r, const char *operation) {
  if (r != CUDA_SUCCESS) {
    const char *message = nullptr;
    cuGetErrorString(r, &message);
    throw std::runtime_error(std::string(operation) + ": " +
                             (message ? message : "CUDA failure"));
  }
}
struct CudaScope {
  explicit CudaScope(CUcontext context) {
    cudaCheck(cuCtxPushCurrent(context), "push encoder CUDA context");
  }
  ~CudaScope() {
    CUcontext old;
    cuCtxPopCurrent(&old);
  }
};
struct Push {
  std::array<float, 4> geometryA, geometryB, rotationA, rotationB;
  std::array<int, 4> overlayA, overlayB;
  int width, height;
  float mix;
  int reserved = 0;
};
static_assert(sizeof(Push) == 112);
} // namespace
struct GpuExportPipeline::Impl {
  vulkan::VulkanCompositorCore context;
  render_detail::OffscreenVulkanFrame owner;
  vulkan_import::VulkanHardwareFrameImportCore imports[2];
  core::SizeI size;
  VkDevice device = VK_NULL_HANDLE;
  VkCommandPool commands = VK_NULL_HANDLE;
  VkCommandBuffer command = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  VkImage image = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  VkDeviceMemory imageMemory = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
  VkDescriptorPool descriptors = VK_NULL_HANDLE;
  VkDescriptorSetLayout layouts[2]{};
  VkDescriptorSet sets[2]{};
  VkPipelineLayout pipelineLayouts[2]{};
  VkPipeline pipelines[2]{};
  struct Buffer {
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    VkDeviceSize allocation{};
    void *mapped = nullptr;
  } overlays[2], nv12;
  VkDeviceSize overlayBytes = 0, uvOffset = 0, nv12Bytes = 0;
  AVBufferRef *cudaDevice = nullptr;
  AVBufferRef *frames = nullptr;
  CUcontext cudaContext = nullptr;
  CUexternalMemory importedMemory = nullptr;
  CUdeviceptr importedPointer = 0;
  bool imageInitialized = false;
  ~Impl() {
    if (device)
      vkDeviceWaitIdle(device);
    if (cudaContext && cuCtxPushCurrent(cudaContext) == CUDA_SUCCESS) {
      cuCtxSynchronize();
      if (importedPointer)
        cuMemFree(importedPointer);
      if (importedMemory)
        cuDestroyExternalMemory(importedMemory);
      CUcontext old;
      cuCtxPopCurrent(&old);
    }
    av_buffer_unref(&frames);
    av_buffer_unref(&cudaDevice);
    for (auto &importer : imports)
      importer.release();
    if (!device)
      return;
    for (auto *b : {&overlays[0], &overlays[1], &nv12}) {
      if (b->mapped)
        vkUnmapMemory(device, b->memory);
      if (b->buffer)
        vkDestroyBuffer(device, b->buffer, nullptr);
      if (b->memory)
        vkFreeMemory(device, b->memory, nullptr);
    }
    for (int i = 0; i < 2; ++i) {
      if (pipelines[i])
        vkDestroyPipeline(device, pipelines[i], nullptr);
      if (pipelineLayouts[i])
        vkDestroyPipelineLayout(device, pipelineLayouts[i], nullptr);
      if (layouts[i])
        vkDestroyDescriptorSetLayout(device, layouts[i], nullptr);
    }
    if (descriptors)
      vkDestroyDescriptorPool(device, descriptors, nullptr);
    if (sampler)
      vkDestroySampler(device, sampler, nullptr);
    if (view)
      vkDestroyImageView(device, view, nullptr);
    if (image)
      vkDestroyImage(device, image, nullptr);
    if (imageMemory)
      vkFreeMemory(device, imageMemory, nullptr);
    if (fence)
      vkDestroyFence(device, fence, nullptr);
    if (commands)
      vkDestroyCommandPool(device, commands, nullptr);
  }
  std::uint32_t memoryType(std::uint32_t bits, VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties properties;
    vkGetPhysicalDeviceMemoryProperties(owner.physicalDevice, &properties);
    for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i)
      if ((bits & (1u << i)) &&
          (properties.memoryTypes[i].propertyFlags & flags) == flags)
        return i;
    throw std::runtime_error("No compatible GPU export memory type");
  }
  void buffer(Buffer &b, VkDeviceSize bytes, bool external) {
    VkExternalMemoryBufferCreateInfo ext{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.pNext = external ? &ext : nullptr;
    info.size = bytes;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    check(vkCreateBuffer(device, &info, nullptr, &b.buffer),
          "create export buffer");
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, b.buffer, &req);
    VkExportMemoryAllocateInfo exportInfo{
        VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO};
    exportInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.pNext = external ? &exportInfo : nullptr;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex =
        memoryType(req.memoryTypeBits,
                   external ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                            : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    check(vkAllocateMemory(device, &alloc, nullptr, &b.memory),
          "allocate export buffer");
    b.allocation = req.size;
    check(vkBindBufferMemory(device, b.buffer, b.memory, 0),
          "bind export buffer");
    if (!external)
      check(vkMapMemory(device, b.memory, 0, bytes, 0, &b.mapped),
            "map subtitle upload");
  }
  void pipeline(int index, const char *filename,
                const std::vector<VkDescriptorType> &types,
                std::uint32_t pushBytes) {
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (std::uint32_t i = 0; i < types.size(); ++i)
      bindings.push_back(
          {i, types[i], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
    VkDescriptorSetLayoutCreateInfo layout{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = bindings.size();
    layout.pBindings = bindings.data();
    check(
        vkCreateDescriptorSetLayout(device, &layout, nullptr, &layouts[index]),
        "create export descriptor layout");
    VkDescriptorSetAllocateInfo set{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    set.descriptorPool = descriptors;
    set.descriptorSetCount = 1;
    set.pSetLayouts = &layouts[index];
    check(vkAllocateDescriptorSets(device, &set, &sets[index]),
          "allocate export descriptors");
    VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, pushBytes};
    VkPipelineLayoutCreateInfo pl{
        VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &layouts[index];
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    check(vkCreatePipelineLayout(device, &pl, nullptr, &pipelineLayouts[index]),
          "create export pipeline layout");
    std::ifstream input(std::filesystem::path(JCUT_VULKAN_SHADER_DIR) /
                            filename,
                        std::ios::binary | std::ios::ate);
    if (!input || input.tellg() <= 0 || input.tellg() % 4)
      throw std::runtime_error(std::string("Missing export shader: ") +
                               filename);
    std::vector<std::uint32_t> words(static_cast<std::size_t>(input.tellg()) /
                                     4);
    input.seekg(0);
    input.read(reinterpret_cast<char *>(words.data()), words.size() * 4);
    if (!input)
      throw std::runtime_error("Cannot read export shader");
    VkShaderModuleCreateInfo moduleInfo{
        VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize = words.size() * 4;
    moduleInfo.pCode = words.data();
    VkShaderModule module{};
    check(vkCreateShaderModule(device, &moduleInfo, nullptr, &module),
          "create export shader");
    VkComputePipelineCreateInfo pipe{
        VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipe.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pipe.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    pipe.stage.module = module;
    pipe.stage.pName = "main";
    pipe.layout = pipelineLayouts[index];
    auto result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipe,
                                           nullptr, &pipelines[index]);
    vkDestroyShaderModule(device, module, nullptr);
    check(result, "create export compute pipeline");
  }
  void initialize(core::SizeI requested) {
    if (!requested.valid() || requested.width % 2 || requested.height % 2)
      throw std::runtime_error(
          "GPU NV12 export requires even output dimensions");
    size = requested;
    core::ImageBuffer tiny;
    tiny.size = {1, 1};
    tiny.strideBytes = 4;
    tiny.bytes = {0, 0, 0, 255};
    std::string error;
    if (!context.upload(tiny, &owner, &error))
      throw std::runtime_error(error);
    device = owner.device;
    for (auto &importer : imports)
      if (!importer.initialize(owner.physicalDevice, device, owner.queue,
                               owner.queueFamilyIndex, JCUT_VULKAN_SHADER_DIR,
                               &error))
        throw std::runtime_error(error);
    // Select CUDA by Vulkan UUID rather than assuming that device zero matches.
    cudaCheck(cuInit(0), "initialize CUDA");
    VkPhysicalDeviceIDProperties ids{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    properties.pNext = &ids;
    vkGetPhysicalDeviceProperties2(owner.physicalDevice, &properties);
    int count = 0, chosen = -1;
    cudaCheck(cuDeviceGetCount(&count), "count CUDA devices");
    for (int i = 0; i < count; ++i) {
      CUdevice d;
      CUuuid uuid;
      cudaCheck(cuDeviceGet(&d, i), "get CUDA device");
      cudaCheck(cuDeviceGetUuid(&uuid, d), "get CUDA UUID");
      if (!std::memcmp(uuid.bytes, ids.deviceUUID, VK_UUID_SIZE)) {
        chosen = i;
        break;
      }
    }
    if (chosen < 0)
      throw std::runtime_error(
          "No CUDA encoder device matches the Vulkan renderer");
    if (av_hwdevice_ctx_create(&cudaDevice, AV_HWDEVICE_TYPE_CUDA,
                               std::to_string(chosen).c_str(), nullptr, 0) < 0)
      throw std::runtime_error("Cannot create CUDA encoder device");
    auto *dc = reinterpret_cast<AVHWDeviceContext *>(cudaDevice->data);
    cudaContext = static_cast<AVCUDADeviceContext *>(dc->hwctx)->cuda_ctx;
    frames = av_hwframe_ctx_alloc(cudaDevice);
    if (!frames)
      throw std::runtime_error("Cannot allocate CUDA frame pool");
    auto *fc = reinterpret_cast<AVHWFramesContext *>(frames->data);
    fc->format = AV_PIX_FMT_CUDA;
    fc->sw_format = AV_PIX_FMT_NV12;
    fc->width = size.width;
    fc->height = size.height;
    fc->initial_pool_size = 8;
    if (av_hwframe_ctx_init(frames) < 0)
      throw std::runtime_error("Cannot initialize CUDA NV12 frames");
    overlayBytes = VkDeviceSize(size.width) * size.height * 4;
    buffer(overlays[0], overlayBytes, false);
    buffer(overlays[1], overlayBytes, false);
    uvOffset =
        (VkDeviceSize(size.width) * size.height + 255) & ~VkDeviceSize(255);
    nv12Bytes = (uvOffset + VkDeviceSize(size.width) * size.height / 2 + 3) &
                ~VkDeviceSize(3);
    buffer(nv12, nv12Bytes, true);
    {
      CudaScope scope(cudaContext);
      auto getFd = reinterpret_cast<PFN_vkGetMemoryFdKHR>(
          vkGetDeviceProcAddr(device, "vkGetMemoryFdKHR"));
      if (!getFd)
        throw std::runtime_error(
            "Vulkan external memory FD export unavailable");
      VkMemoryGetFdInfoKHR info{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR};
      info.memory = nv12.memory;
      info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
      int fd = -1;
      check(getFd(device, &info, &fd), "export NV12 memory FD");
      CUDA_EXTERNAL_MEMORY_HANDLE_DESC handle{};
      handle.type = CU_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD;
      handle.handle.fd = fd;
      handle.size = nv12.allocation;
      auto result = cuImportExternalMemory(&importedMemory, &handle);
      if (result != CUDA_SUCCESS)
        close(fd);
      cudaCheck(result, "import Vulkan NV12 buffer into CUDA");
      CUDA_EXTERNAL_MEMORY_BUFFER_DESC map{};
      map.size = nv12.allocation;
      cudaCheck(cuExternalMemoryGetMappedBuffer(&importedPointer,
                                                importedMemory, &map),
                "map device NV12 buffer");
    }
    VkImageCreateInfo im{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    im.imageType = VK_IMAGE_TYPE_2D;
    im.format = VK_FORMAT_R8G8B8A8_UNORM;
    im.extent = {static_cast<std::uint32_t>(size.width),
                 static_cast<std::uint32_t>(size.height), 1};
    im.mipLevels = 1;
    im.arrayLayers = 1;
    im.samples = VK_SAMPLE_COUNT_1_BIT;
    im.tiling = VK_IMAGE_TILING_OPTIMAL;
    im.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    check(vkCreateImage(device, &im, nullptr, &image),
          "create export RGBA image");
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex =
        memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device, &alloc, nullptr, &imageMemory),
          "allocate export RGBA image");
    check(vkBindImageMemory(device, image, imageMemory, 0),
          "bind export RGBA image");
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = im.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    check(vkCreateImageView(device, &vi, nullptr, &view),
          "create export RGBA view");
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW =
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(device, &si, nullptr, &sampler),
          "create export sampler");
    const VkDescriptorPoolSize pools[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
    VkDescriptorPoolCreateInfo pi{
        VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 2;
    pi.poolSizeCount = 3;
    pi.pPoolSizes = pools;
    check(vkCreateDescriptorPool(device, &pi, nullptr, &descriptors),
          "create export descriptor pool");
    pipeline(0, "export_compose.comp.spv",
             {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
              VK_DESCRIPTOR_TYPE_STORAGE_IMAGE},
             sizeof(Push));
    pipeline(1, "rgba_to_nv12_buffer.comp.spv",
             {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              VK_DESCRIPTOR_TYPE_STORAGE_BUFFER},
             20);
    VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    ci.queueFamilyIndex = owner.queueFamilyIndex;
    check(vkCreateCommandPool(device, &ci, nullptr, &commands),
          "create export command pool");
    VkCommandBufferAllocateInfo ca{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = commands;
    ca.commandBufferCount = 1;
    ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    check(vkAllocateCommandBuffers(device, &ca, &command),
          "allocate export commands");
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vkCreateFence(device, &fi, nullptr, &fence), "create export fence");
  }
  void geometry(const TimelineRenderResult &f, std::array<float, 4> &g,
                std::array<float, 4> &rotation, std::array<int, 4> &overlay,
                int slot) {
    const auto dimensions = f.hardwareFrame->size();
    const double fit = std::min(double(size.width) / dimensions.width,
                                double(size.height) / dimensions.height);
    const auto &t = f.hardwarePresentationTransform;
    if (std::abs(t.scaleX) < 1e-9 || std::abs(t.scaleY) < 1e-9)
      throw std::runtime_error(
          "GPU export cannot invert a zero-scale transform");
    g = {float(size.width * .5 + t.translationX),
         float(size.height * .5 + t.translationY),
         float(1 / (dimensions.width * fit * t.scaleX)),
         float(1 / (dimensions.height * fit * t.scaleY))};
    const double angle = t.rotation * 3.14159265358979323846 / 180;
    rotation = {float(std::cos(angle)), float(std::sin(angle)),
                float(std::clamp(f.hardwarePresentationOpacity, 0., 1.)), 0};
    const auto &text = f.hardwareOverlayImage;
    overlay = {f.hardwareOverlayX, f.hardwareOverlayY, text.size.width,
               text.size.height};
    if (text.empty()) {
      overlay = {0, 0, 0, 0};
      return;
    }
    if (VkDeviceSize(text.size.width) * text.size.height * 4 > overlayBytes)
      throw std::runtime_error("Subtitle overlay exceeds output dimensions");
    for (int y = 0; y < text.size.height; ++y)
      std::memcpy(
          static_cast<char *>(overlays[slot].mapped) + y * text.size.width * 4,
          text.bytes.data() + y * text.strideBytes, text.size.width * 4);
  }
  void import(int slot, const TimelineRenderResult &f) {
    if (!f.success || !f.hardwareFrame)
      throw std::runtime_error(
          "GPU export requires a retained decoded hardware frame");
    const auto &g = f.hardwarePresentationGrade;
    vulkan_import::HardwareFrameColorGradeCore grade;
    grade.brightness = g.brightness;
    grade.contrast = g.contrast;
    grade.saturation = g.saturation;
    grade.shadowsR = g.shadowsR;
    grade.shadowsG = g.shadowsG;
    grade.shadowsB = g.shadowsB;
    grade.midtonesR = g.midtonesR;
    grade.midtonesG = g.midtonesG;
    grade.midtonesB = g.midtonesB;
    grade.highlightsR = g.highlightsR;
    grade.highlightsG = g.highlightsG;
    grade.highlightsB = g.highlightsB;
    grade.whiteBalanceR = f.hardwareWhiteBalanceGain[0];
    grade.whiteBalanceG = f.hardwareWhiteBalanceGain[1];
    grade.whiteBalanceB = f.hardwareWhiteBalanceGain[2];
    grade.curvesEnabled = !editorGradingCurveIsIdentity(g.curvePointsR) ||
                          !editorGradingCurveIsIdentity(g.curvePointsG) ||
                          !editorGradingCurveIsIdentity(g.curvePointsB) ||
                          !editorGradingCurveIsIdentity(g.curvePointsLuma);
    if (grade.curvesEnabled)
      grade.curveLut = editorPackedGradingCurveLut(g);
    std::string error;
    if (!imports[slot].importFrame(*f.hardwareFrame, grade, &error))
      throw std::runtime_error(error);
  }
  void render(const TimelineRenderResult &a, const TimelineRenderResult *b,
              float weight, AVFrame *output) {
    import(0, a);
    if (b && weight > 0)
      import(1, *b);
    else {
      b = nullptr;
      weight = 0;
    }
    Push push{};
    push.width = size.width;
    push.height = size.height;
    push.mix = std::clamp(weight, 0.f, 1.f);
    geometry(a, push.geometryA, push.rotationA, push.overlayA, 0);
    if (b)
      geometry(*b, push.geometryB, push.rotationB, push.overlayB, 1);
    const auto ia = imports[0].externalImage(),
               ib = b ? imports[1].externalImage() : ia;
    VkDescriptorImageInfo images[] = {
        {sampler, ia.imageView, ia.imageLayout},
        {sampler, ib.imageView, ib.imageLayout},
        {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL},
        {sampler, view, VK_IMAGE_LAYOUT_GENERAL}};
    VkDescriptorBufferInfo buffers[] = {{overlays[0].buffer, 0, overlayBytes},
                                        {overlays[1].buffer, 0, overlayBytes},
                                        {nv12.buffer, 0, nv12Bytes}};
    VkWriteDescriptorSet writes[7]{};
    for (int i = 0; i < 7; ++i) {
      auto &w = writes[i];
      w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w.dstSet = sets[i < 5 ? 0 : 1];
      w.dstBinding = i < 5 ? i : i - 5;
      w.descriptorCount = 1;
    }
    for (int i = 0; i < 2; ++i) {
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      writes[i].pImageInfo = &images[i];
    }
    for (int i = 2; i < 4; ++i) {
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
      writes[i].pBufferInfo = &buffers[i - 2];
    }
    writes[4].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[4].pImageInfo = &images[2];
    writes[5].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[5].pImageInfo = &images[3];
    writes[6].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[6].pBufferInfo = &buffers[2];
    vkUpdateDescriptorSets(device, 7, writes, 0, nullptr);
    check(vkResetCommandBuffer(command, 0), "reset export commands");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(command, &begin), "begin export commands");
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout =
        imageInitialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex =
        VK_QUEUE_FAMILY_IGNORED;
    barrier.srcAccessMask = imageInitialized ? VK_ACCESS_SHADER_READ_BIT : 0;
    barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[0]);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                            pipelineLayouts[0], 0, 1, &sets[0], 0, nullptr);
    vkCmdPushConstants(command, pipelineLayouts[0], VK_SHADER_STAGE_COMPUTE_BIT,
                       0, sizeof(push), &push);
    vkCmdDispatch(command, (size.width + 15) / 16, (size.height + 15) / 16, 1);
    barrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &barrier);
    const std::uint32_t yWords = (size.width * size.height + 3) / 4,
                        uvWords = (size.width * size.height / 2 + 3) / 4;
    const std::uint32_t nvPush[] = {
        std::uint32_t(size.width), std::uint32_t(size.height),
        std::uint32_t(uvOffset / 4), yWords, uvWords};
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[1]);
    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE,
                            pipelineLayouts[1], 0, 1, &sets[1], 0, nullptr);
    vkCmdPushConstants(command, pipelineLayouts[1], VK_SHADER_STAGE_COMPUTE_BIT,
                       0, sizeof(nvPush), nvPush);
    vkCmdDispatch(command, (yWords + uvWords + 255) / 256, 1, 1);
    // Release device writes before handing the shared allocation to CUDA.
    VkMemoryBarrier release{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    release.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    release.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &release, 0,
                         nullptr, 0, nullptr);
    check(vkEndCommandBuffer(command), "end export commands");
    check(vkResetFences(device, 1, &fence), "reset export fence");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    check(vkQueueSubmit(owner.queue, 1, &submit, fence), "submit GPU export");
    check(vkWaitForFences(device, 1, &fence, VK_TRUE, 5'000'000'000ull),
          "wait for GPU export");
    imageInitialized = true;
    av_frame_unref(output);
    if (av_hwframe_get_buffer(frames, output, 0) < 0)
      throw std::runtime_error("Cannot acquire encoder CUDA frame");
    CudaScope scope(cudaContext);
    CUDA_MEMCPY2D copy{};
    copy.srcMemoryType = copy.dstMemoryType = CU_MEMORYTYPE_DEVICE;
    copy.srcPitch = size.width;
    copy.WidthInBytes = size.width;
    copy.srcDevice = importedPointer;
    copy.dstDevice = reinterpret_cast<CUdeviceptr>(output->data[0]);
    copy.dstPitch = output->linesize[0];
    copy.Height = size.height;
    cudaCheck(cuMemcpy2D(&copy), "copy device luma to NVENC frame");
    copy.srcDevice = importedPointer + uvOffset;
    copy.dstDevice = reinterpret_cast<CUdeviceptr>(output->data[1]);
    copy.dstPitch = output->linesize[1];
    copy.Height = size.height / 2;
    cudaCheck(cuMemcpy2D(&copy), "copy device chroma to NVENC frame");
    output->color_range = AVCOL_RANGE_MPEG;
    output->colorspace = AVCOL_SPC_BT709;
    output->color_primaries = AVCOL_PRI_BT709;
    output->color_trc = AVCOL_TRC_BT709;
  }
};
#else
struct GpuExportPipeline::Impl {};
#endif
GpuExportPipeline::GpuExportPipeline() : impl_(std::make_unique<Impl>()) {}
GpuExportPipeline::~GpuExportPipeline() = default;
bool GpuExportPipeline::initialize(core::SizeI size, std::string *error) {
#if JCUT_HAS_CUDA_DRIVER
  try {
    impl_->initialize(size);
    return true;
  } catch (const std::exception &e) {
    if (error)
      *error = e.what();
    return false;
  }
#else
  if (error)
    *error = "GPU export requires CUDA driver support";
  return false;
#endif
}
AVBufferRef *GpuExportPipeline::framesContext() const {
#if JCUT_HAS_CUDA_DRIVER
  return impl_->frames;
#else
  return nullptr;
#endif
}
bool GpuExportPipeline::render(const TimelineRenderResult &a,
                               const TimelineRenderResult *b, float weight,
                               AVFrame *output, std::string *error) {
#if JCUT_HAS_CUDA_DRIVER
  try {
    impl_->render(a, b, weight, output);
    return true;
  } catch (const std::exception &e) {
    if (error)
      *error = e.what();
    return false;
  }
#else
  if (error)
    *error = "GPU export requires CUDA driver support";
  return false;
#endif
}
} // namespace jcut::standalone_render
