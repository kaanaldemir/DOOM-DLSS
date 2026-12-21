// All calls here run under stateMutex, including descriptor lookup and tag recording.
VkImage ImageOf(const VkDescriptorImageInfo &descriptor) {
    const auto v=views.find(descriptor.imageView);
    return v==views.end()?VK_NULL_HANDLE:v->second.image;
}

void ForgetCommand(VkCommandBuffer command) { fgCommandTokens.erase(command); }
void ForgetResolve(VkImage image) { lineage.write(image); }

void RegisterResolve(VkImage image, const CommandState &state, const DescriptorData &bound,
                     VkExtent2D input, float jitterX, float jitterY, bool reset) {
    Sample frame{};
    const auto &planes=resources.motion.at(image);
    frame.motionImage=planes.image;
    frame.depthImage=planes.depth;
    frame.input=input;
    frame.output=state.extent;
    if (tryTwoTimesFrameGeneration && streamline.deviceCreated) {
        if(reset) previousFgCamera={};
        frame.ready=FrameGenerationCameraConstants(frame.camera,state,bound,input,jitterX,jitterY);
        if(!frame.ready) previousFgCamera={};
        if(reset) frame.camera.reset=sl::eTrue;
        // The motion shader works in the normalized coordinates of the engine's full allocation.
        frame.camera.mvecScale={float(state.extent.width)/input.width,float(state.extent.height)/input.height};
    }
    lineage.publish(image,frame);
}

sl::Resource Plane(VkImage image, VkImageView view, VkDeviceMemory memory, VkFormat format, VkExtent2D extent) {
    sl::Resource r{sl::ResourceType::eTex2d,image,memory,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    r.width=extent.width;
    r.height=extent.height;
    r.nativeFormat=format;
    r.mipLevels=r.arrayLayers=1;
    r.flags=0;
    r.usage=VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    return r;
}

using SceneEntry=decltype(lineage)::Entry;
// Called under stateMutex, after the display fence is checked and before
// tagging. Recorded descriptors refer to actual Vulkan handles. Rotating the
// owners leaves those handles untouched and gives the next resolve a spare.
bool RetainMotion(FgDisplayInputs &display, MotionTexture &producer, uint64_t sequence)
{
    if(!directFgMotion || !display.consumed || !display.leased || display.submitted ||
       display.owner || display.noSpare || display.retainedSequence>=sequence) return false;
    auto &spare=display.retained;
    if(!spare.image){
        if(!AllocateMotionTexture(spare,producer.extent)){
            display.noSpare=true;
            Log("FG motion spare unavailable, retaining snapshot tags for this display slot\n");
            return false;
        }
        Log("FG motion spare allocated %u x %u for fence %p\n",producer.extent.width,producer.extent.height,display.consumed);
    }
    if(spare.extent.width!=producer.extent.width || spare.extent.height!=producer.extent.height ||
       spare.image==producer.image || spare.depth==producer.depth) return false;
    std::swap(spare,producer);
    display.retainedSequence=sequence;
    return true;
}

void TagCompositedFrame(VkCommandBuffer command, VkImage backbuffer, const SceneEntry &sample,
                         const DescriptorData &bound, FgDisplayInputs &display,
                         VkPipelineStageFlags writer=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT) {
    const auto sequence=sample.key.sequence;
    const auto source=resources.motion.find(sample.key.root);
    const auto acquired=fgAcquiredTokens.find(backbuffer);
    if (source==resources.motion.end() || acquired==fgAcquiredTokens.end() || !sample.data.ready) return;
    auto &producer=source->second;
    auto *token=acquired->second;
    const auto &output=sample.data.output;
    if(!token || output.width!=display.extent.width || output.height!=display.extent.height ||
       producer.extent.width!=sample.data.input.width || producer.extent.height!=sample.data.input.height) return;
    if(producer.image!=sample.data.motionImage || producer.depth!=sample.data.depthImage){
        Log("FG motion identity mismatch on resolve %llu\n",sequence);
        lineage.discontinuity();
        return;
    }
    for(const auto &t:display.targets)
        TransitionImage(command,t.image,colorRange,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_SHADER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_TRANSFER_READ_BIT,
            writer,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    fgCompositorCapture.Record(command,bound.images,output,&display);
    auto constants=streamline.Export<PFun_slSetConstants *>("slSetConstants");
    auto tag=streamline.Export<PFun_slSetTagForFrame *>("slSetTagForFrame");
    if(!constants || !tag) return;
    const bool retained=RetainMotion(display,producer,sequence);
    const auto &pair=retained ? display.retained : producer;
    auto depth=Plane(pair.depth,pair.depthView,pair.depthMemory,VK_FORMAT_R32_SFLOAT,pair.extent);
    auto motion=Plane(pair.image,pair.view,pair.memory,VK_FORMAT_R16G16_SFLOAT,pair.extent);
    auto world=FgDisplayResource(display,0);
    auto ui=FgDisplayResource(display,1);
    auto camera=sample.data.camera;
    if(lineage.needsReset(sample.key)) camera.reset=sl::eTrue;
    const sl::Extent renderRect{0,0,pair.extent.width,pair.extent.height};
    const sl::Extent outputRect{0,0,output.width,output.height};
    constexpr auto now=sl::ResourceLifecycle::eOnlyValidNow;
    const auto displayLifetime=display.consumed ? sl::ResourceLifecycle::eValidUntilPresent : now;
    const auto motionLifetime=retained ? sl::ResourceLifecycle::eValidUntilPresent : now;
    const sl::ResourceTag tags[]{
        {&depth,sl::kBufferTypeDepth,motionLifetime,&renderRect},
        {&motion,sl::kBufferTypeMotionVectors,motionLifetime,&renderRect},
        {&world,sl::kBufferTypeHUDLessColor,displayLifetime,&outputRect},
        // Present always covers the swapchain. Streamline derives that
        // extent itself, including on the first frame after a resize.
        {&ui,sl::kBufferTypeUIColorAndAlpha,displayLifetime,&outputRect}
    };
    const sl::ViewportHandle viewport{0};
    const auto c=constants(camera,*token,viewport);
    const auto t=tag(*token,viewport,tags,uint32_t(std::size(tags)),reinterpret_cast<sl::CommandBuffer*>(command));
    fgAcquiredTokens.erase(acquired);
    if(c!=sl::Result::eOk || t!=sl::Result::eOk || !lineage.finish(sample.key)){
        lineage.discontinuity();
        if(retained) lineage.write(sample.key.root);
        Log("Tag failure camera=%u tags=%u\n",unsigned(c),unsigned(t));
        return;
    }
    fgCommandTokens[command]=token;
    fgBackbufferTokens[backbuffer]=token;
    if(display.consumed){
        display.owner=token;
        display.producer=command;
    }
    static uint64_t tagged{}, delayed{}, direct{}, other{};
    const auto age=lineage.latest()-sequence;
    ++tagged;
    static uint64_t kept{},snapshots{};
    if(directFgMotion){
        if(retained) ++kept;
        else ++snapshots;
        if(tagged<=3 || tagged%300==0 || (!retained && snapshots<=5))
            Log("FG depth and motion pairs: direct %llu, snapshot %llu, sequence %llu\n",kept,snapshots,sequence);
    }
    if(age==1) ++delayed;
    else if(age==0) ++direct;
    else ++other;
    if (tagged<=5 || tagged%300==0 || age>1)
        Log("Frame Generation input frame %llu, camera 0, tag 0, scene %u x %u, UI %u x %u, display-space scene and UI opacity | source=%llu latest=%llu image=%p depth=%p motion=%p lag1=%llu lag0=%llu other=%llu\n",
            tagged,output.width,output.height,output.width,output.height,sequence,lineage.latest(),sample.key.root,
            pair.depth,pair.image,delayed,direct,other);
}
