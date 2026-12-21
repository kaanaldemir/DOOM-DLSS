// Native SR and same-resolution motion/depth production.
template <typename Procedure>
Procedure VulkanProc(const char *name)
{
    return reinterpret_cast<Procedure>(GetProcAddress(GetModuleHandleW(L"vulkan-1.dll"), name));
}

#include "doom-gpu-profile.hpp"

template <typename Procedure>
Procedure NgxProc(const char *name);

constexpr VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
constexpr uint32_t maximumMotionTextures = 24;
bool directFgMotion=false;
std::vector<uint32_t> fgImageFamilies;
struct MotionTexture
{
    VkImage depth{};
    VkImageView depthView{};
    VkDeviceMemory depthMemory{};
    VkImage image{};
    VkImageView view{};
    VkDeviceMemory memory{};
    VkDescriptorSet descriptors{};
    VkExtent2D extent{};
};

struct ResolveResources
{
    VkDescriptorSetLayout layout{};
    VkPipelineLayout pipelineLayout{};
    VkDescriptorPool pool{};
    VkPipeline pipeline{};
    std::unordered_map<VkImage, MotionTexture> motion;
    std::unordered_map<VkCommandBuffer,VkDescriptorSet> sets;
    std::vector<VkDescriptorSet> reusableSets;
    VkExtent2D extent{};
    unsigned processed = 0;
    unsigned historyGeneration = 1;
    unsigned evaluatedGeneration = 0;
    VkImage lastResolvedColor{};
    bool attempted = false;
    bool stopped = false;
};
ResolveResources resources;

void ReleaseMotionTexture(VkDevice device, const MotionTexture &texture)
{
    if (texture.depthView) destroyImageView(device,texture.depthView,nullptr);
    if (texture.depth) destroyImage(device,texture.depth,nullptr);
    if (texture.depthMemory) VulkanProc<PFN_vkFreeMemory>("vkFreeMemory")(device,texture.depthMemory,nullptr);
    if (texture.view) destroyImageView(device, texture.view, nullptr);
    if (texture.image) destroyImage(device, texture.image, nullptr);
    if (texture.memory) VulkanProc<PFN_vkFreeMemory>("vkFreeMemory")(device, texture.memory, nullptr);
}

void ReleaseResolveResources(VkDevice device)
{
    for (const auto &entry : resources.motion)
        ReleaseMotionTexture(device,entry.second);
    if (resources.pipeline)
        VulkanProc<PFN_vkDestroyPipeline>("vkDestroyPipeline")(device, resources.pipeline, nullptr);
    if (resources.pool)
        VulkanProc<PFN_vkDestroyDescriptorPool>("vkDestroyDescriptorPool")(device, resources.pool, nullptr);
    if (resources.pipelineLayout)
        VulkanProc<PFN_vkDestroyPipelineLayout>("vkDestroyPipelineLayout")(device, resources.pipelineLayout, nullptr);
    if (resources.layout)
        VulkanProc<PFN_vkDestroyDescriptorSetLayout>("vkDestroyDescriptorSetLayout")(device, resources.layout, nullptr);
    resources = {};
}

bool CreateMotionPipeline(VkDevice device)
{
    std::array<uint32_t, 4096> code{};
    const auto bytes=tryTwoTimesFrameGeneration ? ReadShader(102,L"doom-dlaa-motion.spv",code)
                                                : ReadShader(109,L"motion-sr.spv",code);
    if (bytes < 20 || code[0] != 0x07230203)
        return false;

    const std::array<VkDescriptorType, 6> types = {
        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
    };
    std::array<VkDescriptorSetLayoutBinding, 6> bindings{};
    for (uint32_t binding = 0; binding < bindings.size(); ++binding)
        bindings[binding] = {binding, types[binding], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    layout.bindingCount = static_cast<uint32_t>(bindings.size());
    layout.pBindings = bindings.data();
    if (VulkanProc<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(device, &layout, nullptr,
            &resources.layout) != VK_SUCCESS)
        return false;

    VkPipelineLayoutCreateInfo pipelineLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipelineLayout.setLayoutCount = 1;
    pipelineLayout.pSetLayouts = &resources.layout;
    if (VulkanProc<PFN_vkCreatePipelineLayout>("vkCreatePipelineLayout")(device, &pipelineLayout, nullptr,
            &resources.pipelineLayout) != VK_SUCCESS)
        return false;

    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, maximumMotionTextures * 2},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, maximumMotionTextures * 2},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, maximumMotionTextures * 2}
    };
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = maximumMotionTextures;
    pool.poolSizeCount = static_cast<uint32_t>(std::size(sizes));
    pool.pPoolSizes = sizes;
    if (VulkanProc<PFN_vkCreateDescriptorPool>("vkCreateDescriptorPool")(device, &pool, nullptr,
            &resources.pool) != VK_SUCCESS)
        return false;

    VkShaderModuleCreateInfo shaderInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    shaderInfo.codeSize = bytes;
    shaderInfo.pCode = code.data();
    VkShaderModule module{};
    if (createShaderModule(device, &shaderInfo, nullptr, &module) != VK_SUCCESS)
        return false;
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.layout = resources.pipelineLayout;
    pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
        VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
    const VkResult result = createComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &resources.pipeline);
    VulkanProc<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(device, module, nullptr);
    return result == VK_SUCCESS;
}

bool CreatePlane(VkDevice device, VkExtent2D extent, VkFormat format, VkImage &handle, VkImageView &imageView, VkDeviceMemory &memory)
{
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = format;
    image.extent = {extent.width, extent.height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (probeFrameGenerationInputs)
        image.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if(directFgMotion && fgImageFamilies.size()>1){
        image.sharingMode=VK_SHARING_MODE_CONCURRENT;
        image.queueFamilyIndexCount=uint32_t(fgImageFamilies.size());
        image.pQueueFamilyIndices=fgImageFamilies.data();
    }
    if (createImage(device, &image, nullptr, &handle) != VK_SUCCESS)
        return false;

    VkMemoryRequirements requirements{};
    VulkanProc<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(device, handle, &requirements);
    VkPhysicalDeviceMemoryProperties properties{};
    VulkanProc<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(ngxPhysicalDevice, &properties);
    uint32_t memoryType = properties.memoryTypeCount;
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
    {
        if ((requirements.memoryTypeBits & (1u << i)) &&
            (properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        {
            memoryType = i;
            break;
        }
    }
    if (memoryType == properties.memoryTypeCount)
        return false;
    const VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, requirements.size, memoryType};
    if (VulkanProc<PFN_vkAllocateMemory>("vkAllocateMemory")(device, &allocate, nullptr, &memory) != VK_SUCCESS ||
        VulkanProc<PFN_vkBindImageMemory>("vkBindImageMemory")(device, handle, memory, 0) != VK_SUCCESS)
        return false;

    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = handle;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = image.format;
    view.subresourceRange = colorRange;
    if (createImageView(device, &view, nullptr, &imageView) != VK_SUCCESS)
        return false;
    return true;
}

bool AllocateMotionTexture(MotionTexture &pair, VkExtent2D input)
{
    MotionTexture fresh{};
    fresh.extent=input;
    if(!CreatePlane(ngxDevice,input,VK_FORMAT_R16G16_SFLOAT,fresh.image,fresh.view,fresh.memory) ||
       (tryTwoTimesFrameGeneration && !CreatePlane(ngxDevice,input,VK_FORMAT_R32_SFLOAT,fresh.depth,fresh.depthView,fresh.depthMemory))){
        ReleaseMotionTexture(ngxDevice,fresh);
        return false;
    }
    pair=fresh;
    return true;
}

void TransitionImage(VkCommandBuffer command, VkImage image, VkImageSubresourceRange range,
    VkImageLayout prior, VkImageLayout next, VkAccessFlags writes, VkAccessFlags reads,
    VkPipelineStageFlags sourceStages, VkPipelineStageFlags targetStages)
{
    const VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, writes, reads,
        prior, next, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, range};
    static const auto commandBarrier = VulkanProc<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    commandBarrier(command, sourceStages, targetStages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

NVSDK_NGX_Resource_VK TextureResource(VkImageView view, VkImage image, VkImageSubresourceRange range,
    VkFormat format, VkExtent2D extent, bool writable)
{
    NVSDK_NGX_Resource_VK resource{};
    resource.Type = NVSDK_NGX_RESOURCE_VK_TYPE_VK_IMAGEVIEW;
    resource.ReadWrite = writable;
    resource.Resource.ImageViewInfo = {view, image, range, format, extent.width, extent.height};
    return resource;
}

struct ResolveSnapshot
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkExtent2D input{};
    VkExtent2D output{};
    bool ready = false;

    VkDeviceSize InputBytes() const { return VkDeviceSize(input.width) * input.height * 4; }
    VkDeviceSize OutputBytes() const { return VkDeviceSize(output.width) * output.height * 4; }

    void Release()
    {
        if (buffer)
            VulkanProc<PFN_vkDestroyBuffer>("vkDestroyBuffer")(ngxDevice, buffer, nullptr);
        if (memory)
            VulkanProc<PFN_vkFreeMemory>("vkFreeMemory")(ngxDevice, memory, nullptr);
        *this = {};
    }

    bool Allocate(VkExtent2D source, VkExtent2D target)
    {
        Release();
        input = source;
        output = target;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size = InputBytes() + OutputBytes();
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (VulkanProc<PFN_vkCreateBuffer>("vkCreateBuffer")(ngxDevice, &info, nullptr, &buffer) != VK_SUCCESS)
            return false;
        VkMemoryRequirements requirements{};
        VulkanProc<PFN_vkGetBufferMemoryRequirements>("vkGetBufferMemoryRequirements")(ngxDevice, buffer, &requirements);
        VkPhysicalDeviceMemoryProperties properties{};
        VulkanProc<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(ngxPhysicalDevice, &properties);
        constexpr auto flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t index = 0;
        for (; index < properties.memoryTypeCount; ++index)
            if ((requirements.memoryTypeBits & (1u << index)) && (properties.memoryTypes[index].propertyFlags & flags) == flags)
                break;
        if (index == properties.memoryTypeCount)
            return false;
        const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, requirements.size, index};
        return VulkanProc<PFN_vkAllocateMemory>("vkAllocateMemory")(ngxDevice, &allocation, nullptr, &memory) == VK_SUCCESS &&
            VulkanProc<PFN_vkBindBufferMemory>("vkBindBufferMemory")(ngxDevice, buffer, memory, 0) == VK_SUCCESS;
    }

    void Copy(VkCommandBuffer command, const VkImageViewCreateInfo &view, VkImageLayout layout, bool source) const
    {
        constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
        constexpr auto all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        TransitionImage(command, view.image, view.subresourceRange, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, all, transfer);
        VkBufferImageCopy copy{};
        copy.bufferOffset = source ? 0 : InputBytes();
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, view.subresourceRange.baseMipLevel, view.subresourceRange.baseArrayLayer, 1};
        const auto size = source ? input : output;
        copy.imageExtent = {size.width, size.height, 1};
        VulkanProc<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer")(command, view.image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
        TransitionImage(command, view.image, view.subresourceRange, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout,
            VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, transfer, all);
    }

    void Save(VkQueue queue)
    {
        if (!ready)
            return;
        ready = false;
        void *contents = nullptr;
        if (VulkanProc<PFN_vkQueueWaitIdle>("vkQueueWaitIdle")(queue) == VK_SUCCESS &&
            VulkanProc<PFN_vkMapMemory>("vkMapMemory")(ngxDevice, memory, 0, InputBytes() + OutputBytes(), 0, &contents) == VK_SUCCESS)
        {
            auto *bytes = static_cast<const unsigned char *>(contents);
            if (auto *file = std::fopen("quality-resolve-snapshot.r11g11b10", "wb"))
            {
                const uint32_t dimensions[]{input.width, input.height, output.width, output.height};
                std::fwrite(dimensions, sizeof(dimensions), 1, file);
                std::fwrite(bytes, static_cast<size_t>(InputBytes() + OutputBytes()), 1, file);
                std::fclose(file);
                Log("Captured the matching low-resolution scene and full-resolution NGX output\n");
            }
            VulkanProc<PFN_vkUnmapMemory>("vkUnmapMemory")(ngxDevice, memory);
        }
        Release();
    }
};



void RecordNativeResolve(VkCommandBuffer command, CommandState &state, const DescriptorData &bound,
    const VkImageViewCreateInfo &output, VkImageView outputView, const VkImageCreateInfo &target, VkImageLayout endLayout,
    VkExtent2D input)
{
    if (resources.stopped || (superResolution && (!nativeDlaa || !(target.usage & VK_IMAGE_USAGE_STORAGE_BIT))))
        return;

    const VkExtent2D extent{target.extent.width, target.extent.height};
    const auto color = views.find(bound.images[4].imageView);
    const auto depth = views.find(bound.images[2].imageView);
    if (color == views.end() || depth == views.end() || color->second.image == output.image ||
        !bound.images[3].imageView || !bound.uniforms[0].buffer || !bound.uniforms[1].buffer ||
        state.extent.width != extent.width || state.extent.height != extent.height)
        return;

    auto uniforms = bound.uniforms;
    uint32_t offset = 0;
    for (uint32_t binding = 0; binding < uniforms.size(); ++binding)
    {
        if (!bound.dynamic[binding]) continue;
        if (offset >= state.dynamicOffsetCount ||
            uniforms[binding].offset > VK_WHOLE_SIZE - state.dynamicOffsets[offset]) return;
        uniforms[binding].offset += state.dynamicOffsets[offset++];
    }
    if (!resources.attempted)
    {
        resources.attempted = true;
        resources.stopped = !CreateMotionPipeline(ngxDevice);
        resources.extent = input;
        if (resources.stopped)
            rebuildResolveAtPresent.store(true, std::memory_order_relaxed);
        Log("Native dense-motion compute pipeline: %s\n", resources.stopped ? "failed" : "ready");
    }
    if (resources.stopped || resources.extent.width != input.width || resources.extent.height != input.height)
        return;

    auto found = resources.motion.find(output.image);
    if (found == resources.motion.end())
    {
        if (resources.motion.size() >= maximumMotionTextures)
        {
            rebuildResolveAtPresent.store(true, std::memory_order_relaxed);
            return;
        }
        found = resources.motion.emplace(output.image, MotionTexture{}).first;
        if (!AllocateMotionTexture(found->second,input))
        {
            resources.stopped = true;
            rebuildResolveAtPresent.store(true, std::memory_order_relaxed);
            Log("Native dense-motion image creation failed\n");
            return;
        }
    }
    const auto &motion = found->second;
    auto &set=resources.sets[command];
    if(!set && !resources.reusableSets.empty()) {
        set=resources.reusableSets.back();
        resources.reusableSets.pop_back();
    }
    if(!set) {
        const VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            nullptr, resources.pool, 1, &resources.layout};
        if(VulkanProc<PFN_vkAllocateDescriptorSets>("vkAllocateDescriptorSets")(ngxDevice,&allocate,&set)!=VK_SUCCESS) {
            rebuildResolveAtPresent.store(true);
            return;
        }
    }
    VkDescriptorImageInfo depthOutput{VK_NULL_HANDLE,motion.depthView,VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorImageInfo motionOutput{VK_NULL_HANDLE, motion.view, VK_IMAGE_LAYOUT_GENERAL};
    const VkWriteDescriptorSet writes[] = {
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &uniforms[0], nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1,
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &uniforms[1], nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &bound.images[2], nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 3, 0, 1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &bound.images[3], nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 4, 0, 1,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &motionOutput, nullptr, nullptr},
        {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 5, 0, 1,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &depthOutput, nullptr, nullptr}
    };
    updateDescriptorSets(ngxDevice, motion.depth ? 6u : 5u, writes, 0, nullptr);

    constexpr auto compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    constexpr auto all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    constexpr auto imageProducers = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_TRANSFER_BIT | compute;
    const VkMemoryBarrier sceneVisibility{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT};
    // The same motion dispatch produces both planes. SR alone consumes
    // the engine depth directly, so its shader has no binding 5.
    VkImageMemoryBarrier planes[2]{};
    const uint32_t planeCount = motion.depth ? 2u : 1u;
    for(uint32_t i=0; i<planeCount; ++i)
        planes[i]={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,VK_ACCESS_SHADER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_QUEUE_FAMILY_IGNORED,
            VK_QUEUE_FAMILY_IGNORED,i ? motion.depth : motion.image,colorRange};
    static const auto barrier=VulkanProc<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    barrier(command,imageProducers | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,compute,0,
        1,&sceneVisibility,0,nullptr,planeCount,planes);
    bindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, resources.pipeline);
    bindDescriptorSets(command, VK_PIPELINE_BIND_POINT_COMPUTE, resources.pipelineLayout, 0, 1,
        &set, 0, nullptr);
    dispatch(command, (input.width + 7) / 8, (input.height + 7) / 8, 1);
    for(uint32_t i=0; i<planeCount; ++i) {
        planes[i].oldLayout=VK_IMAGE_LAYOUT_GENERAL;
        planes[i].newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        planes[i].srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        planes[i].dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    }
    barrier(command,compute,all,0,0,nullptr,0,nullptr,planeCount,planes);
    if(!superResolution){
        // DOOM already wrote its native temporal result. Retain only the matched
        // motion and depth planes for FG. Never transition or replace scene color.
        if(state.compute)bindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,state.compute);
        RegisterResolve(output.image,state,bound,input,state.jitterNdcX*input.width*0.5f,
            state.jitterNdcY*input.height*0.5f,state.resetHistory);
        static unsigned frames{};
        if(++frames==1 || frames%300==0)
            Log("FG only: native TSSAA, %u x %u, frame %u\n",input.width,input.height,frames);
        return;
    }
    TransitionImage(command, output.image, output.subresourceRange, endLayout, VK_IMAGE_LAYOUT_GENERAL,
        VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_WRITE_BIT, all, compute);

    auto sourceResource = TextureResource(bound.images[4].imageView, color->second.image, color->second.subresourceRange,
        color->second.format, extent, false);
    auto depthResource = TextureResource(bound.images[2].imageView, depth->second.image, depth->second.subresourceRange,
        depth->second.format, extent, false);
    auto motionResource = TextureResource(motion.view, motion.image, colorRange, VK_FORMAT_R16G16_SFLOAT, input, false);
    auto outputResource = TextureResource(outputView, output.image, output.subresourceRange, output.format, extent, true);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Color, static_cast<void *>(&sourceResource));
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Depth, static_cast<void *>(&depthResource));
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_MotionVectors, static_cast<void *>(&motionResource));
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Output, static_cast<void *>(&outputResource));
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, input.width);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, input.height);
    // The projection moves samples on the active render grid. The motion
    // texture separately encodes UV displacements relative to the allocation.
    const float jitterX = state.jitterNdcX * static_cast<float>(input.width) * 0.5f;
    const float jitterY = state.jitterNdcY * static_cast<float>(input.height) * 0.5f;
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Jitter_Offset_X, jitterX);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Jitter_Offset_Y, jitterY);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_MV_Scale_X, static_cast<float>(extent.width));
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_MV_Scale_Y, static_cast<float>(extent.height));
    // DOOM can restart its color ping-pong on a new view without changing
    // the swapchain. A different previous image breaks temporal continuity.
    const auto previous = views.find(bound.images[6].imageView);
    const bool continuous = previous != views.end() && resources.lastResolvedColor &&
        previous->second.image == resources.lastResolvedColor && output.image != resources.lastResolvedColor;
    const bool resetHistory = !continuous || state.resetHistory ||
        resources.evaluatedGeneration != resources.historyGeneration;
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Reset, resetHistory ? 1 : 0);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Sharpness, 0.0f);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Pre_Exposure, 1.0f);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Exposure_Scale, 1.0f);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Output_Subrect_Base_X, 0u);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Output_Subrect_Base_Y, 0u);
    static const auto evaluate = NgxProc<decltype(&NVSDK_NGX_VULKAN_EvaluateFeature)>("NVSDK_NGX_VULKAN_EvaluateFeature");
    GpuPassStamp(command, state.gpuSample, 2);
    const auto status = evaluate(command, nativeDlaa, resolveParameters, nullptr);
    resources.lastResolvedColor = NVSDK_NGX_SUCCEED(status) ? output.image : VK_NULL_HANDLE;
    GpuPassStamp(command, state.gpuSample, 3);
    state.gpuStampsWritten = true;
    if (state.gpuSample >= 0)
        gpuProfile.evaluated[state.gpuSample] = NVSDK_NGX_SUCCEED(status);
    if (NVSDK_NGX_FAILED(status))
    {
        resources.stopped = true;
        rebuildResolveAtPresent.store(true, std::memory_order_relaxed);
    }
    else
        resources.evaluatedGeneration = resources.historyGeneration;
    ++resources.processed;
    if (qualityProbe && (resources.processed == 1 || resources.processed == 300))
        Log("Active VT bias %.6f, feedback %.6f\n",
            *reinterpret_cast<const float*>(timingImageBase+0x66e0794),
            *reinterpret_cast<const float*>(timingImageBase+0x66e0514));
    if (resources.processed <= 10 || resources.processed % 300 == 0 || resources.stopped)
        Log("Native Vulkan %s evaluate: 0x%X, frame %u, %u x %u to %u x %u, jitter %s %.4f %.4f\n",
            mode->label, status, resources.processed,
            input.width, input.height, extent.width, extent.height, state.jitterCaptured ? "live" : "unknown", jitterX, jitterY);

    TransitionImage(command, output.image, output.subresourceRange, VK_IMAGE_LAYOUT_GENERAL, endLayout,
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_MEMORY_READ_BIT, compute, all);
    if (state.compute) bindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, state.compute);
    if (NVSDK_NGX_SUCCEED(status)) {
        state.pendingColor=false;
        RegisterResolve(output.image,state,bound,input,jitterX,jitterY,resetHistory);
        ExpandQualityPostprocess();
    }
}
