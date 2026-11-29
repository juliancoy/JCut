#include "gpu_color_processor.h"
#include "vulkan_compositor_core.h"
#include "vulkan_hardware_frame_import_core.h"
#include <cstring>

#include <filesystem>
#include <fstream>
#include <vector>

namespace jcut::vulkan {
struct GpuColorProcessor::Impl {
    VulkanCompositorCore context;
    render_detail::OffscreenVulkanFrame owner;
    vulkan_import::VulkanHardwareFrameImportCore importer;
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDescriptorSetLayout descriptorLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    VkSampler linearSampler = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool pending = false;
    VkDeviceSize bytes = 0;

    ~Impl() { release(); }
    void release()
    {
        if (!device) return;
        if (pending) vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (mapped) vkUnmapMemory(device, memory);
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (commandPool) vkDestroyCommandPool(device, commandPool, nullptr);
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
        if (descriptorLayout) vkDestroyDescriptorSetLayout(device, descriptorLayout, nullptr);
        if (sampler) vkDestroySampler(device, sampler, nullptr);
        if (linearSampler) vkDestroySampler(device, linearSampler, nullptr);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        device = VK_NULL_HANDLE;
        buffer=VK_NULL_HANDLE;memory=VK_NULL_HANDLE;mapped=nullptr;descriptorLayout=VK_NULL_HANDLE;
        descriptorPool=VK_NULL_HANDLE;descriptor=VK_NULL_HANDLE;pipelineLayout=VK_NULL_HANDLE;
        pipeline=VK_NULL_HANDLE;sampler=VK_NULL_HANDLE;commandPool=VK_NULL_HANDLE;command=VK_NULL_HANDLE;
        fence=VK_NULL_HANDLE;linearSampler=VK_NULL_HANDLE;pending=false;
    }
    bool initialize(VkPhysicalDevice physical, VkDevice requestedDevice,
                    std::uint32_t family, const std::string& shaders)
    {
        device = requestedDevice;
        std::uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
        if (family >= familyCount || !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT)) return false;
        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = bytes;
        bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (vkCreateBuffer(device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS) return false;
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, buffer, &requirements);
        VkPhysicalDeviceMemoryProperties properties{};
        vkGetPhysicalDeviceMemoryProperties(physical, &properties);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = UINT32_MAX;
        const auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
            if ((requirements.memoryTypeBits & (1u << i)) &&
                (properties.memoryTypes[i].propertyFlags & flags) == flags) {
                allocation.memoryTypeIndex = i;
                break;
            }
        }
        if (allocation.memoryTypeIndex == UINT32_MAX ||
            vkAllocateMemory(device, &allocation, nullptr, &memory) != VK_SUCCESS ||
            vkBindBufferMemory(device, buffer, memory, 0) != VK_SUCCESS ||
            vkMapMemory(device, memory, 0, bytes, 0, &mapped) != VK_SUCCESS) return false;
        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(device, &samplerInfo, nullptr, &sampler) != VK_SUCCESS) return false;
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_LINEAR;
        if (vkCreateSampler(device, &samplerInfo, nullptr, &linearSampler) != VK_SUCCESS) return false;
        const VkDescriptorSetLayoutBinding bindings[] = {
            {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
        VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        layoutInfo.bindingCount = 2;
        layoutInfo.pBindings = bindings;
        if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &descriptorLayout) != VK_SUCCESS) return false;
        const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}};
        VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 2;
        poolInfo.pPoolSizes = sizes;
        if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool) != VK_SUCCESS) return false;
        VkDescriptorSetAllocateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        setInfo.descriptorPool = descriptorPool;
        setInfo.descriptorSetCount = 1;
        setInfo.pSetLayouts = &descriptorLayout;
        if (vkAllocateDescriptorSets(device, &setInfo, &descriptor) != VK_SUCCESS) return false;
        VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 8 * sizeof(float)};
        VkPipelineLayoutCreateInfo pipelineLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineLayoutInfo.setLayoutCount = 1;
        pipelineLayoutInfo.pSetLayouts = &descriptorLayout;
        pipelineLayoutInfo.pushConstantRangeCount = 1;
        pipelineLayoutInfo.pPushConstantRanges = &push;
        if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) return false;
        std::ifstream input(std::filesystem::path(shaders) / "white_balance_probe.comp.spv", std::ios::binary | std::ios::ate);
        if (!input) return false;
        const auto length = input.tellg();
        if (length <= 0 || length % 4) return false;
        std::vector<std::uint32_t> spirv(static_cast<std::size_t>(length) / 4);
        input.seekg(0);
        input.read(reinterpret_cast<char*>(spirv.data()), length);
        if (!input) return false;
        VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        moduleInfo.codeSize = spirv.size() * 4;
        moduleInfo.pCode = spirv.data();
        VkShaderModule module = VK_NULL_HANDLE;
        if (vkCreateShaderModule(device, &moduleInfo, nullptr, &module) != VK_SUCCESS) return false;
        VkComputePipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelineInfo.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = module;
        pipelineInfo.stage.pName = "main";
        pipelineInfo.layout = pipelineLayout;
        const auto created = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
        vkDestroyShaderModule(device, module, nullptr);
        if (created != VK_SUCCESS) return false;
        VkCommandPoolCreateInfo commandPoolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        commandPoolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        commandPoolInfo.queueFamilyIndex = family;
        if (vkCreateCommandPool(device, &commandPoolInfo, nullptr, &commandPool) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commandInfo.commandPool = commandPool;
        commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        commandInfo.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device, &commandInfo, &command) != VK_SUCCESS) return false;
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        return vkCreateFence(device, &fenceInfo, nullptr, &fence) == VK_SUCCESS;
    }
    bool compute(VkQueue queue, VkImageView view, VkImageLayout layout, core::SizeI size, int mode,
                 const std::array<float,4>& bounds = {0,0,1,1})
    {
        if (pending && vkWaitForFences(device, 1, &fence, VK_TRUE, 5'000'000'000ull) != VK_SUCCESS) return false;
        pending = false;
        VkDescriptorImageInfo imageInfo{mode ? linearSampler : sampler, view, layout};
        VkDescriptorBufferInfo bufferInfo{buffer, 0, bytes};
        VkWriteDescriptorSet writes[2]{};
        for (int i = 0; i < 2; ++i) {
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = descriptor;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
        }
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[0].pImageInfo = &imageInfo;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo = &bufferInfo;
        vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
        vkResetCommandBuffer(command, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (vkBeginCommandBuffer(command, &begin) != VK_SUCCESS) return false;
        vkCmdFillBuffer(command, buffer, 0, bytes, 0);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
        vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &descriptor, 0, nullptr);
        struct Parameters { int width, height, mode, padding; std::array<float,4> bounds; };
        const Parameters parameters{size.width, size.height, mode, 0, bounds};
        static_assert(sizeof(Parameters)==32);
        vkCmdPushConstants(command, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(parameters), &parameters);
        vkCmdDispatch(command, mode ? (size.width * size.height + 255) / 256 : 96, 1, 1);
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
        if (vkEndCommandBuffer(command) != VK_SUCCESS) return false;
        vkResetFences(device, 1, &fence);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        if (vkQueueSubmit(queue, 1, &submit, fence) != VK_SUCCESS) return false;
        pending = true;
        if (vkWaitForFences(device, 1, &fence, VK_TRUE, 5'000'000'000ull) != VK_SUCCESS) return false;
        pending = false;
        return true;
    }
    bool ensure(VkDeviceSize required, std::string* error) {
        if (device && bytes >= required) return true;
        if (device) { release(); importer.release(); context.release(); owner = {}; }
        bytes = required;
        core::ImageBuffer tiny; tiny.size = {1,1}; tiny.strideBytes = 4; tiny.bytes = {0,0,0,255};
        if (!context.upload(tiny, &owner, error)) return false;
        if (!initialize(owner.physicalDevice, owner.device, owner.queueFamilyIndex, JCUT_VULKAN_SHADER_DIR) ||
            !importer.initialize(owner.physicalDevice, owner.device, owner.queue, owner.queueFamilyIndex, JCUT_VULKAN_SHADER_DIR, error)) {
            if (error && error->empty()) *error = "GPU color pipeline initialization failed";
            release(); importer.release(); context.release(); owner = {}; return false;
        }
        return true;
    }
    bool extract(white_balance::Probe* result) {
        const auto* values = static_cast<const float*>(mapped);
        for (int i=0;i<96;++i) {
            auto& r=result->regions[i]; const auto* v=values+i*20;
            r.valid=v[0]>.5; r.logRed=v[1]; r.logBlue=v[2]; r.luma=v[3];
            for(int k=0;k<16;++k) r.shape[k]=v[k+4];
        }
        return true;
    }

};

GpuColorProcessor::GpuColorProcessor() : impl_(std::make_unique<Impl>()) {}
GpuColorProcessor::~GpuColorProcessor() = default;
namespace {
bool validProbeBounds(const std::array<float,4>& bounds, std::string* error) {
    if (std::all_of(bounds.begin(),bounds.end(),[](float v){return std::isfinite(v) && v>=0 && v<=1;}) &&
        bounds[0]<bounds[2] && bounds[1]<bounds[3]) return true;
    if(error)*error="Invalid normalized histogram reference region";
    return false;
}
}
bool GpuColorProcessor::probe(const core::FramePayloadCore& frame, white_balance::Probe* result, std::string* error,
                              const std::array<float,4>& bounds) {
    if(!validProbeBounds(bounds,error)) return false;
    if (!result || !impl_->ensure(96*20*sizeof(float),error) || !impl_->importer.importFrame(frame,error)) return false;
    const auto image=impl_->importer.externalImage();
    if (!impl_->compute(impl_->owner.queue,image.imageView,image.imageLayout,image.size,0,bounds)) { if(error)*error="GPU histogram dispatch failed";return false; }
    return impl_->extract(result);
}
bool GpuColorProcessor::probe(const core::ImageBuffer& image, white_balance::Probe* result, std::string* error,
                              const std::array<float,4>& bounds) {
    if(!validProbeBounds(bounds,error)) return false;
    if (!result || !impl_->ensure(96*20*sizeof(float),error)) return false;
    render_detail::OffscreenVulkanFrame uploaded;
    if (!impl_->context.upload(image,&uploaded,error) || !impl_->compute(uploaded.queue,uploaded.imageView,uploaded.imageLayout,image.size,0,bounds)) return false;
    return impl_->extract(result);
}
bool GpuColorProcessor::correct(const core::FramePayloadCore& frame, const std::array<double,3>& gain,
                              core::SizeI size, core::ImageBuffer* image, std::string* error) {
    if (!image || !size.valid() || !impl_->ensure(VkDeviceSize(size.width)*size.height*4,error)) return false;
    vulkan_import::HardwareFrameColorGradeCore grade;
    grade.whiteBalanceR=gain[0];grade.whiteBalanceG=gain[1];grade.whiteBalanceB=gain[2];
    if (!impl_->importer.importFrame(frame,grade,error)) return false;
    const auto external=impl_->importer.externalImage();
    // Match MediaSource::scaleFrame: fit within the requested output bounds.
    const double scale = std::min(double(size.width) / external.size.width,
                                  double(size.height) / external.size.height);
    size = {std::max(1, int(std::lround(external.size.width * scale))),
            std::max(1, int(std::lround(external.size.height * scale)))};
    if (!impl_->compute(impl_->owner.queue,external.imageView,external.imageLayout,size,1)) return false;
    image->size=size;image->strideBytes=size.width*4;image->bytes.resize(std::size_t(size.width)*size.height*4);
    std::memcpy(image->bytes.data(),impl_->mapped,image->bytes.size());return true;
}
}
