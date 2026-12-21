struct FgPipelineLayout
{
    std::vector<VkDescriptorSetLayout> sets;
    std::vector<VkPushConstantRange> constants;
};

struct FgDisplayPipeline
{
    VkPipeline pipeline{};
    VkPipelineLayout layout{};
    uint32_t outputSet{};
};

struct FgDisplayImage
{
    VkImage image{};
    VkImageView view{};
    VkDeviceMemory memory{};
    VkFormat format{};
};

struct FgDisplayInputs
{
    std::array<FgDisplayImage, 2> targets{};
    VkExtent2D extent{};
    VkFence consumed{};
    VkSemaphore ready{};
    VkSemaphore written{};
    bool signaled{};
    bool submitted{};
    bool leased{};
    sl::FrameToken *owner{};
    VkCommandBuffer producer{};
    // This pair can only return to a producer after ReserveDisplayPair
    // observes the fence covering this backbuffer's specific DLSS-G read.
    MotionTexture retained{};
    bool noSpare{};
    uint64_t retainedSequence{};
};

PFN_vkCreatePipelineLayout createGamePipelineLayout;
PFN_vkDestroyPipelineLayout destroyGamePipelineLayout;
std::unordered_map<VkPipelineLayout, FgPipelineLayout> fgGameLayouts;
std::unordered_map<VkPipeline, FgDisplayPipeline> fgDisplayPipelines;
std::unordered_map<VkImage, FgDisplayInputs> fgDisplayFrames;
// Separate storage for a frame whose previous direct images have not yet
// retired. Snapshot storage never aliases a pair being read by DLSS-G.
std::unordered_map<VkImage, FgDisplayInputs> fgDirectFrames;
bool directFgDisplay=false;
VkDescriptorSetLayout fgDisplayOutputLayout{};

VKAPI_ATTR VkResult VKAPI_CALL CreateGamePipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkPipelineLayout *layout)
{
    const auto result = createGamePipelineLayout(device, info, allocator, layout);
    if (result == VK_SUCCESS && !info->flags && !info->pNext)
    {
        const std::lock_guard lock(stateMutex);
        auto &record = fgGameLayouts[*layout];
        if (info->setLayoutCount)
            record.sets.assign(info->pSetLayouts, info->pSetLayouts + info->setLayoutCount);
        if (info->pushConstantRangeCount)
            record.constants.assign(info->pPushConstantRanges, info->pPushConstantRanges + info->pushConstantRangeCount);
    }
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyGamePipelineLayout(VkDevice device, VkPipelineLayout layout,
    const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        fgGameLayouts.erase(layout);
    }
    destroyGamePipelineLayout(device, layout, allocator);
}

void ReleaseFgDisplayPipeline(VkDevice device, const FgDisplayPipeline &pipeline)
{
    if (pipeline.pipeline)
        destroyPipeline(device, pipeline.pipeline, nullptr);
    if (pipeline.layout)
        destroyGamePipelineLayout(device, pipeline.layout, nullptr);
}

void ReleaseFgDisplayInputs(VkDevice device, const FgDisplayInputs &inputs)
{
    ReleaseMotionTexture(device,inputs.retained);
    if(inputs.consumed)
        VulkanProc<PFN_vkDestroyFence>("vkDestroyFence")(device, inputs.consumed, nullptr);
    if(inputs.ready)
        VulkanProc<PFN_vkDestroySemaphore>("vkDestroySemaphore")(device, inputs.ready, nullptr);
    if(inputs.written)
        VulkanProc<PFN_vkDestroySemaphore>("vkDestroySemaphore")(device, inputs.written, nullptr);
    for (const auto &target : inputs.targets)
    {
        if (target.view)
            destroyImageView(device, target.view, nullptr);
        if (target.image)
            destroyImage(device, target.image, nullptr);
        if (target.memory)
            VulkanProc<PFN_vkFreeMemory>("vkFreeMemory")(device, target.memory, nullptr);
    }
}

template<class PipelineInfo>
void CreateFgDisplayPipeline(VkDevice device, VkPipelineCache cache, VkPipeline original,
    const PipelineInfo &info)
{
    constexpr bool graphics=std::is_same_v<PipelineInfo,VkGraphicsPipelineCreateInfo>;
    const auto game = fgGameLayouts.find(info.layout);
    if (game == fgGameLayouts.end() || game->second.sets.size() != 1)
    {
        Log("Frame Generation display inputs require the final compositor's one-set layout\n");
        return;
    }
    if (!fgDisplayOutputLayout)
    {
        const VkDescriptorSetLayoutBinding bindings[]{
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT|VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT|VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        };
        const VkDescriptorSetLayoutCreateInfo create{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            nullptr, VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR, 2, bindings};
        if (VulkanProc<PFN_vkCreateDescriptorSetLayout>("vkCreateDescriptorSetLayout")(
                device, &create, nullptr, &fgDisplayOutputLayout) != VK_SUCCESS)
            return;
    }

    std::array<uint32_t, 8192> code{};
    const auto bytes=graphics ? ReadShader(106,L"doom-fg-display-inputs.frag.spv",code) : ReadShader(105,L"doom-fg-display-inputs.comp.spv",code);
    if (bytes < 20 || code[0] != 0x07230203)
        return;
    const VkShaderModuleCreateInfo shaderInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, bytes, code.data()};
    VkShaderModule module{};
    if (createShaderModule(device, &shaderInfo, nullptr, &module) != VK_SUCCESS)
        return;

    const VkDescriptorSetLayout sets[]{game->second.sets[0], fgDisplayOutputLayout};
    const VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 2, sets,
        static_cast<uint32_t>(game->second.constants.size()), game->second.constants.data()};
    FgDisplayPipeline pipeline{};
    pipeline.outputSet = 1;
    if (createGamePipelineLayout(device, &layout, nullptr, &pipeline.layout) == VK_SUCCESS)
    {
        VkResult result;
        if constexpr(graphics){
            auto revised=info;
            revised.layout=pipeline.layout;
            std::vector<VkPipelineShaderStageCreateInfo> stages(info.pStages,info.pStages+info.stageCount);
            for(auto &s:stages)if(s.stage==VK_SHADER_STAGE_FRAGMENT_BIT)s.module=module;
            revised.pStages=stages.data();
            result=createGraphicsPipelines(device,cache,1,&revised,nullptr,&pipeline.pipeline);
        }else{
            VkComputePipelineCreateInfo compute{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
                VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
            compute.layout = pipeline.layout;
            result=createComputePipelines(device, cache, 1, &compute, nullptr, &pipeline.pipeline);
        }
        if (result==VK_SUCCESS)
        {
            fgDisplayPipelines.emplace(original, pipeline);
            Log("Frame Generation display inputs share the final compositor %s\n",graphics?"draw":"dispatch");
        }
        else
            ReleaseFgDisplayPipeline(device, pipeline);
    }
    destroyShaderModule(device, module, nullptr);
}

bool AllocateFgDisplayImage(FgDisplayImage &target, VkExtent2D extent, VkFormat format, bool direct)
{
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = format;
    image.extent = {extent.width, extent.height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if(direct && fgImageFamilies.size()>1){
        image.sharingMode=VK_SHARING_MODE_CONCURRENT;
        image.queueFamilyIndexCount=uint32_t(fgImageFamilies.size());
        image.pQueueFamilyIndices=fgImageFamilies.data();
    }
    if (createImage(ngxDevice, &image, nullptr, &target.image) != VK_SUCCESS)
        return false;
    VkMemoryRequirements requirements{};
    VkPhysicalDeviceMemoryProperties properties{};
    VulkanProc<PFN_vkGetImageMemoryRequirements>("vkGetImageMemoryRequirements")(ngxDevice, target.image, &requirements);
    VulkanProc<PFN_vkGetPhysicalDeviceMemoryProperties>("vkGetPhysicalDeviceMemoryProperties")(ngxPhysicalDevice, &properties);
    uint32_t type = 0;
    for (; type < properties.memoryTypeCount; ++type)
    {
        if ((requirements.memoryTypeBits & (1u << type)) &&
            (properties.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            break;
    }
    if (type == properties.memoryTypeCount)
        return false;
    const VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, requirements.size, type};
    if (VulkanProc<PFN_vkAllocateMemory>("vkAllocateMemory")(ngxDevice, &allocation, nullptr, &target.memory) != VK_SUCCESS ||
        VulkanProc<PFN_vkBindImageMemory>("vkBindImageMemory")(ngxDevice, target.image, target.memory, 0) != VK_SUCCESS)
        return false;
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = target.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = target.format = format;
    view.subresourceRange = colorRange;
    return createImageView(ngxDevice, &view, nullptr, &target.view) == VK_SUCCESS;
}

// Only the direct path crosses queues. Never wait on the game thread or
// submit a GPU wait on the next frame. A missed present leaves this pair
// quarantined until device-idle cleanup.
FgDisplayInputs *ReserveDisplayPair(VkImage backbuffer, VkExtent2D extent, bool direct)
{
    auto &pool=direct ? fgDirectFrames : fgDisplayFrames;
    auto [frame, created] = pool.try_emplace(backbuffer);
    auto &inputs = frame->second;
    if (created)
    {
        inputs.extent = extent;
        const VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        const VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if ((direct && VulkanProc<PFN_vkCreateFence>("vkCreateFence")(ngxDevice,&info,nullptr,&inputs.consumed)!=VK_SUCCESS) ||
            (direct && VulkanProc<PFN_vkCreateSemaphore>("vkCreateSemaphore")(ngxDevice,&sem,nullptr,&inputs.ready)!=VK_SUCCESS) ||
            (direct && directFgMotion && VulkanProc<PFN_vkCreateSemaphore>("vkCreateSemaphore")(ngxDevice,&sem,nullptr,&inputs.written)!=VK_SUCCESS) ||
            !AllocateFgDisplayImage(inputs.targets[0], extent, VK_FORMAT_R8G8B8A8_UNORM, direct) ||
            !AllocateFgDisplayImage(inputs.targets[1], extent, VK_FORMAT_R8G8B8A8_UNORM, direct))
        {
            ReleaseFgDisplayInputs(ngxDevice, inputs);
            pool.erase(frame);
            Log("Frame Generation display input allocation failed\n");
            return nullptr;
        }
    }
    if (inputs.extent.width != extent.width || inputs.extent.height != extent.height)
        return nullptr;
    if(direct){
        if(inputs.leased){
            static const auto status=VulkanProc<PFN_vkGetFenceStatus>("vkGetFenceStatus");
            static const auto reset=VulkanProc<PFN_vkResetFences>("vkResetFences");
            if(!inputs.submitted || status(ngxDevice,inputs.consumed)!=VK_SUCCESS ||
               reset(ngxDevice,1,&inputs.consumed)!=VK_SUCCESS)
                return nullptr;
        }
        inputs.leased=true;
        inputs.submitted=false;
        inputs.signaled=false;
        inputs.owner=nullptr;
        inputs.producer=VK_NULL_HANDLE;
    }
    return &inputs;
}

PFN_vkCmdPushDescriptorSetKHR pushDisplayDescriptors{};
FgDisplayInputs *PrepareDisplayInputs(VkCommandBuffer command,VkImage backbuffer,
    VkExtent2D extent,VkPipelineStageFlags destination)
{
    const auto push = pushDisplayDescriptors;
    if (!push || !extent.width || !extent.height)
        return nullptr;
    const bool requestDirect=directFgDisplay && !fgImageFamilies.empty();
    auto *pair=requestDirect ? ReserveDisplayPair(backbuffer,extent,true) : nullptr;
    if(!pair) pair=ReserveDisplayPair(backbuffer,extent,false);
    if(!pair) return nullptr;
    VkImageMemoryBarrier outputs[2]{};
    for(size_t i=0;i<2;++i)
        outputs[i]={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,VK_ACCESS_SHADER_WRITE_BIT,
            VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_QUEUE_FAMILY_IGNORED,
            VK_QUEUE_FAMILY_IGNORED,pair->targets[i].image,colorRange};
    static const auto barrier=VulkanProc<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier");
    barrier(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,destination,0,0,nullptr,0,nullptr,2,outputs);
    return pair;
}

void PushDisplayInputs(VkCommandBuffer command,const FgDisplayPipeline &pipeline,
    FgDisplayInputs &inputs,VkPipelineBindPoint bindPoint)
{
    const auto push=pushDisplayDescriptors;

    VkDescriptorImageInfo descriptors[2]{};
    VkWriteDescriptorSet writes[2]{};
    for (uint32_t index = 0; index < inputs.targets.size(); ++index)
    {
        const auto &target = inputs.targets[index];
        descriptors[index] = {VK_NULL_HANDLE, target.view, VK_IMAGE_LAYOUT_GENERAL};
        writes[index] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, VK_NULL_HANDLE, index, 0, 1,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &descriptors[index], nullptr, nullptr};
    }
    push(command,bindPoint,pipeline.layout,pipeline.outputSet,2,writes);
}

FgDisplayInputs *BindFgDisplayInputs(VkCommandBuffer command, const FgDisplayPipeline &pipeline,
    VkImage backbuffer, VkExtent2D extent)
{
    auto inputs=PrepareDisplayInputs(command,backbuffer,extent,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    if(inputs)PushDisplayInputs(command,pipeline,*inputs,VK_PIPELINE_BIND_POINT_COMPUTE);
    return inputs;
}

sl::Resource FgDisplayResource(const FgDisplayInputs &inputs, size_t index)
{
    const auto &target = inputs.targets[index];
    sl::Resource resource{sl::ResourceType::eTex2d, target.image, target.memory, target.view,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    resource.width = inputs.extent.width;
    resource.height = inputs.extent.height;
    resource.nativeFormat = target.format;
    resource.mipLevels = 1;
    resource.arrayLayers = 1;
    resource.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return resource;
}
