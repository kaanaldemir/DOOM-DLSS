// The compute variant supplies the same two uniform blocks and five input
// textures as the draw. Bindings 7 and 8 replace its two framebuffer outputs.
void ComputeTemporal(VkCommandBuffer cmd,const CommandState &bound,uint32_t x,uint32_t y,uint32_t z) {
    auto execute=[&]{ dispatch(cmd,x,y,z); };
    const auto set=descriptorSets.find(bound.firstComputeSet);
    if(set==descriptorSets.end() || !bound.computeSetLayout) return execute();
    const auto &ds=set->second;
    const auto &dst=ds.images[7];
    const auto output=views.find(dst.imageView);
    if(output==views.end()) return execute();
    ForgetResolve(output->second.image);
    const auto color=images.find(output->second.image);
    const auto motion=images.find(ImageOf(ds.images[8]));
    if(color==images.end() || motion==images.end()) return execute();
    const VkExtent2D extent{color->second.extent.width,color->second.extent.height};
    const VkExtent2D input{sceneSampling.render(extent.width),sceneSampling.render(extent.height)};
    // DOOM can round its scissor up by one guard pixel before rounding to groups.
    auto covers=[](uint32_t groups,uint32_t pixels){
        return groups>=(pixels+7)/8 && groups<=(pixels+8)/8;
    };
    CommandState state{};
    state.extent=extent;
    // This branch restores both the pipeline and descriptor set together below.
    // Leave state.compute empty so the shared resolve does not bind it twice.
    state.dynamicOffsets=bound.computeDynamicOffsets;
    state.dynamicOffsetCount=bound.computeDynamicOffsetCount;
    SelectSceneProjection(state);
    ++qualityTaaPasses;
    qualityJitterPasses+=state.jitterCaptured;
    const auto pass=fastTaaPipelines.find(bound.compute);
    const bool valid=state.jitterCaptured && input.width && input.height && z==1 &&
        covers(x,input.width) && covers(y,input.height) && dst.imageLayout==VK_IMAGE_LAYOUT_GENERAL &&
        motion->second.extent.width==extent.width && motion->second.extent.height==extent.height &&
        (!superResolution || (postScale.pass && pass!=fastTaaPipelines.end()));
    if(qualityTaaPasses<=4 || qualityTaaPasses%600==0 || (!valid && qualityTaaPasses%60==0))
        Log("Compute TAA %u, groups %u x %u, input %u x %u, output %u x %u, jitter %d scope %d valid %d\n",
            qualityTaaPasses,x,y,input.width,input.height,extent.width,extent.height,
            state.jitterCaptured,!!postScale.pass,valid);
    if(!valid) return execute();
    ++qualityScaledPasses;
    if(superResolution) {
        CreateNativeDlaaOnResolve(cmd,input,extent);
        if(!nativeDlaa || activeResolveInput.width!=input.width || activeResolveInput.height!=input.height ||
           activeResolveOutput.width!=extent.width || activeResolveOutput.height!=extent.height)
            return execute();
        postScale.scheduled=true;
        bindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pass->second);
        dispatch(cmd,(extent.width+7)/8,(extent.height+7)/8,1);
        ++replacedDraws;
    } else execute();
    RecordNativeResolve(cmd,state,ds,output->second,dst.imageView,color->second,dst.imageLayout,input);
    // Motion preparation and NGX overwrite the compute command state.
    bindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,bound.compute);
    bindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,bound.computeSetLayout,0,1,
        &bound.firstComputeSet,bound.computeDynamicOffsetCount,bound.computeDynamicOffsets.data());
}

// Propagate only the main scene input of each color transform. Bloom, exposure
// and the UI are secondary inputs and must never select the scene camera.
VKAPI_ATTR void VKAPI_CALL Dispatch(VkCommandBuffer cmd,uint32_t x,uint32_t y,uint32_t z) {
    std::unique_lock lock(stateMutex);
    auto run=[&] { lock.unlock(); dispatch(cmd,x,y,z); };
    const auto state=commands.find(cmd);
    if(state==commands.end()) return run();
    const auto original=state->second.compute;
    const auto shader=tracedPipelines.find(original);
    if(shader==tracedPipelines.end()) return run();
    if(shader->second==0x10291CB9) return ComputeTemporal(cmd,state->second,x,y,z);
    if (shader->second == 0x813FC860 && superResolution && fullResolutionPost) {
        auto replacement = displayTilePipelines.find(original);
        auto bound = descriptorSets.find(state->second.firstComputeSet);
        if (replacement == displayTilePipelines.end() || bound == descriptorSets.end()) return run();
        const auto &inputs = bound->second;
        const auto *params = MappedUniform(state->second, inputs, 16, 1, true);
        auto tiles = images.find(ImageOf(inputs.images[4]));
        if (!params || !IsScaledScene(reinterpret_cast<const float *>(params)) ||
            tiles == images.end() || tiles->second.extent.width != x || tiles->second.extent.height != y || z != 1)
            return run();
        bindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,replacement->second);
        dispatch(cmd,x,y,z);
        bindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,original);
        return;
    }
    switch(shader->second){
    case 0x781BE994: case 0xA96CB0C1: case 0x8A88B619:
    case 0xF713974B: case 0xFAE6E6FD: break;
    default: return run();
    }
    const auto set=descriptorSets.find(state->second.firstComputeSet);
    if(set==descriptorSets.end()) return run();
    const auto &ds=set->second;
    if(shader->second==0xF713974B){
        lineage.pass(ImageOf(ds.images[4]),ImageOf(ds.postprocessOutput));
        return run();
    }
    if(shader->second!=0xFAE6E6FD){
        lineage.pass(ImageOf(ds.images[2]),ImageOf(ds.images[4]));
        return run();
    }

    const auto color=ImageOf(ds.images[2]);
    const auto image=ImageOf(ds.images[4]);
    const auto *sample=lineage.find(color);
    static uint64_t unmatched{}, matched{};
    if(!sample) {
        ++unmatched;
        if(unmatched<=5 || unmatched%300==0)
            Log("No resolved source for final %p. Unmatched=%llu matched=%llu latest=%llu\n",color,unmatched,matched,lineage.latest());
        return run();
    }
    ++matched;
    if(matched<=4 || matched%300==0)
        Log("Quality final compute pass %llu sampled at display resolution, unmatched=%llu source=%llu latest=%llu\n",
            matched,unmatched,sample->key.sequence,lineage.latest());
    const auto sr=qualityComputeFinalPipelines.find(original);
    if(sr==qualityComputeFinalPipelines.end()) return run();
    if(!tryTwoTimesFrameGeneration)TrackReflexSubmission(cmd,image);
    VkPipeline pipeline=sr->second;
    FgDisplayInputs *inputs=nullptr;
    if(tryTwoTimesFrameGeneration && sample->data.ready && fgAcquiredTokens.count(image)){
        const auto display=fgDisplayPipelines.find(original);
        if(display!=fgDisplayPipelines.end()){
            inputs=BindFgDisplayInputs(cmd,display->second,image,sample->data.output);
            if(inputs) pipeline=display->second.pipeline;
        }
    }
    bindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
    dispatch(cmd,x,y,z);
    if(inputs) TagCompositedFrame(cmd,image,*sample,ds,*inputs);
    else lineage.finish(sample->key);
    bindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,original);
}
