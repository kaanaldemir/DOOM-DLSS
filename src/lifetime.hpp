// Track only pools owned by DOOM. The mod allocates its own descriptors
// through the Vulkan loader, outside the executable's import table.
PFN_vkAllocateDescriptorSets allocateGameSets;
PFN_vkResetDescriptorPool resetGamePool;
PFN_vkDestroyDescriptorPool destroyGamePool;
PFN_vkDestroyRenderPass destroyGameRenderPass;
PFN_vkAllocateCommandBuffers allocateGameCommands;
PFN_vkFreeCommandBuffers freeGameCommands;
PFN_vkDestroyCommandPool destroyGameCommands;
std::unordered_map<VkDescriptorPool,std::vector<VkDescriptorSet>> gameSets;
std::unordered_map<VkCommandPool,std::vector<VkCommandBuffer>> gameCommands;

VKAPI_ATTR VkResult VKAPI_CALL AllocateGameSets(VkDevice device, const VkDescriptorSetAllocateInfo *info,
    VkDescriptorSet *sets)
{
    auto result=allocateGameSets(device,info,sets);
    if(result==VK_SUCCESS){
        const std::lock_guard lock(stateMutex);
        auto &owned=gameSets[info->descriptorPool];
        owned.insert(owned.end(),sets,sets+info->descriptorSetCount);
    }
    return result;
}

void ForgetGameSets(VkDescriptorPool pool,bool destroy)
{
    auto found=gameSets.find(pool);
    if(found==gameSets.end()) return;
    for(auto set:found->second) descriptorSets.erase(set);
    if(destroy) gameSets.erase(found);
    else found->second.clear();
}

VKAPI_ATTR VkResult VKAPI_CALL ResetGamePool(VkDevice device,VkDescriptorPool pool,VkDescriptorPoolResetFlags flags)
{
    const std::lock_guard lock(stateMutex);
    auto result=resetGamePool(device,pool,flags);
    if(result==VK_SUCCESS) ForgetGameSets(pool,false);
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyGamePool(VkDevice device,VkDescriptorPool pool,const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        ForgetGameSets(pool,true);
    }
    destroyGamePool(device,pool,allocator);
}

VKAPI_ATTR void VKAPI_CALL DestroyGameRenderPass(VkDevice device,VkRenderPass pass,const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        finalColorLayout.erase(pass);
    }
    destroyGameRenderPass(device,pass,allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateGameCommands(VkDevice device,const VkCommandBufferAllocateInfo *info,
    VkCommandBuffer *buffersOut)
{
    auto result=allocateGameCommands(device,info,buffersOut);
    if(result==VK_SUCCESS){
        const std::lock_guard lock(stateMutex);
        auto &owned=gameCommands[info->commandPool];
        owned.insert(owned.end(),buffersOut,buffersOut+info->commandBufferCount);
    }
    return result;
}

void ReleaseGameCommand(VkCommandBuffer cmd)
{
    ForgetCommand(cmd);
    commands.erase(cmd);
    // Vulkan requires the command to be retired before freeing it. Keep
    // the set in our pool and rewrite every binding on its next use.
    auto found=resources.sets.find(cmd);
    if(found!=resources.sets.end()){
        if(found->second) resources.reusableSets.push_back(found->second);
        resources.sets.erase(found);
    }
}

VKAPI_ATTR void VKAPI_CALL FreeGameCommands(VkDevice device,VkCommandPool pool,uint32_t count,
    const VkCommandBuffer *list)
{
    {
        const std::lock_guard lock(stateMutex);
        auto found=gameCommands.find(pool);
        for(uint32_t i=0;i<count;++i){
            ReleaseGameCommand(list[i]);
            if(found!=gameCommands.end()){
                auto &owned=found->second;
                auto it=std::find(owned.begin(),owned.end(),list[i]);
                if(it!=owned.end()){ *it=owned.back(); owned.pop_back(); }
            }
        }
    }
    freeGameCommands(device,pool,count,list);
}

VKAPI_ATTR void VKAPI_CALL DestroyGameCommands(VkDevice device,VkCommandPool pool,const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        auto found=gameCommands.find(pool);
        if(found!=gameCommands.end()){
            for(auto cmd:found->second) ReleaseGameCommand(cmd);
            gameCommands.erase(found);
        }
    }
    destroyGameCommands(device,pool,allocator);
}
