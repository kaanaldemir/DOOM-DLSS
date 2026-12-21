#include <algorithm>
#include <cassert>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

std::mutex stateMutex;
std::unordered_map<VkDescriptorSet,int> descriptorSets;
std::unordered_map<VkCommandBuffer,int> commands,tokens;
std::unordered_map<VkRenderPass,VkImageLayout> finalColorLayout;
struct {
    std::unordered_map<VkCommandBuffer,VkDescriptorSet> sets;
    std::vector<VkDescriptorSet> reusableSets;
} resources;
void ForgetCommand(VkCommandBuffer cmd){tokens.erase(cmd);}
#include "../src/lifetime.hpp"

int main(){
    auto pool=(VkDescriptorPool)1;
    auto other=(VkDescriptorPool)2;
    auto a=(VkDescriptorSet)3, b=(VkDescriptorSet)4;
    allocateGameSets=[](VkDevice,const VkDescriptorSetAllocateInfo*,VkDescriptorSet*){return VK_SUCCESS;};
    resetGamePool=[](VkDevice,VkDescriptorPool,VkDescriptorPoolResetFlags flags){return flags?VK_ERROR_DEVICE_LOST:VK_SUCCESS;};
    destroyGamePool=[](VkDevice,VkDescriptorPool,const VkAllocationCallbacks*){};
    VkDescriptorSetAllocateInfo info{};
    info.descriptorSetCount=1;
    info.descriptorPool=other;
    AllocateGameSets({},&info,&b);
    descriptorSets[b]=2;
    info.descriptorPool=pool;
    for(int i=0;i<10000;++i){
        AllocateGameSets({},&info,&a);
        descriptorSets[a]=1;
        assert(ResetGamePool({},pool,1)!=VK_SUCCESS && descriptorSets.count(a));
        assert(ResetGamePool({},pool,0)==VK_SUCCESS && !descriptorSets.count(a));
        assert(descriptorSets.count(b) && gameSets.at(pool).empty());
    }
    DestroyGamePool({},other,nullptr);
    assert(!gameSets.count(other) && descriptorSets.empty());
    auto pass=(VkRenderPass)5;
    finalColorLayout[pass]=VK_IMAGE_LAYOUT_GENERAL;
    destroyGameRenderPass=[](VkDevice,VkRenderPass,const VkAllocationCallbacks*){};
    DestroyGameRenderPass({},pass,nullptr);
    assert(finalColorLayout.empty());
    auto cp=(VkCommandPool)6;
    VkCommandBuffer list[]{(VkCommandBuffer)7,(VkCommandBuffer)8};
    allocateGameCommands=[](VkDevice,const VkCommandBufferAllocateInfo*,VkCommandBuffer*){return VK_SUCCESS;};
    freeGameCommands=[](VkDevice,VkCommandPool,uint32_t,const VkCommandBuffer*){};
    destroyGameCommands=[](VkDevice,VkCommandPool,const VkAllocationCallbacks*){};
    VkCommandBufferAllocateInfo alloc{};
    alloc.commandPool=cp;
    alloc.commandBufferCount=2;
    AllocateGameCommands({},&alloc,list);
    for(auto cmd:list) commands[cmd]=tokens[cmd]=1;
    resources.sets[list[0]]=a;
    resources.sets[list[1]]=b;
    FreeGameCommands({},cp,1,list);
    assert(!tokens.count(list[0]) && commands.count(list[1]) && resources.reusableSets.size()==1);
    DestroyGameCommands({},cp,nullptr);
    assert(tokens.empty() && commands.empty() && resources.sets.empty() && gameCommands.empty());
    assert(resources.reusableSets.size()==2 && resources.reusableSets[1]==b);
    puts("PASS pool reset success/failure, 10000 handle reuses, render pass and command retirement");
}
