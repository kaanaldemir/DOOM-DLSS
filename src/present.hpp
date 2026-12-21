struct FrameGenerationCamera
{
    sl::float4x4 viewToWorld{};
    sl::float4x4 viewToClip{};
    bool valid = false;
};

#include "doom-fg-camera-audit.hpp"

struct Sample {
    sl::Constants camera{};
    VkImage motionImage{}, depthImage{};
    VkExtent2D input{},output{};
    bool ready{};
};
doom::Frames<VkImage,Sample> lineage;
FrameGenerationCamera previousFgCamera;
std::unordered_map<VkCommandBuffer, sl::FrameToken *> fgCommandTokens;
std::unordered_map<VkImage, sl::FrameToken *> fgBackbufferTokens;
std::unordered_map<VkImage, sl::FrameToken *> fgAcquiredTokens;
PFN_vkQueueSubmit frameGenerationQueueSubmit;
std::mutex fgVulkanQueueMutex;
VkSwapchainKHR fgPresentChain = VK_NULL_HANDLE;
VkQueue fgPresentQueue = VK_NULL_HANDLE;
std::atomic<uint32_t> fgQueueGeneration{0};
std::mutex pacingLock;
sl::FrameToken *pendingAcquire{};

void ForgetPresentQueue()
{
    const std::lock_guard lock(fgPresentMutex);
    fgPresentQueue=VK_NULL_HANDLE;
    fgPresentChain=VK_NULL_HANDLE;
}

#include "doom-fg-compositor-capture.hpp"

void ResetFrameGenerationTracking()
{
    if (!probeFrameGenerationInputs)
        return;
    {
        const std::lock_guard lock(pacingLock);
        pendingAcquire=nullptr;
    }
    fgCompositorCapture.Reset();
    for (const auto &item : fgDisplayFrames)
        ReleaseFgDisplayInputs(ngxDevice, item.second);
    fgDisplayFrames.clear();
    for(const auto &item:fgDirectFrames)
        ReleaseFgDisplayInputs(ngxDevice,item.second);
    fgDirectFrames.clear();
    lineage.clear();
    previousFgCamera = {};
    fgCommandTokens.clear();
    fgBackbufferTokens.clear();
    fgAcquiredTokens.clear();
    fgQueueGeneration.fetch_add(1, std::memory_order_relaxed);
}

VkQueue QueueForFrameGeneration(VkQueue incoming, const VkPresentInfoKHR &present)
{
    if (!tryTwoTimesFrameGeneration || present.swapchainCount != 1)
        return incoming;
    const auto chain = present.pSwapchains[0];
    static uint32_t selectedGeneration = 0;
    const auto generation = fgQueueGeneration.load(std::memory_order_relaxed);
    if (fgPresentChain != chain || selectedGeneration != generation)
    {
        selectedGeneration = generation;
        fgPresentChain = chain;
        // DOOM alternates its queues. Keep the chosen one when only the
        // swapchain changes. A new surface or device gets a new selection.
        if (!fgPresentQueue) fgPresentQueue = incoming;
        Log("Frame Generation selected one Vulkan presentation queue for swapchain %p\n", chain);
    }
    if (fgPresentQueue != incoming)
    {
        static unsigned logged = 0;
        if (++logged <= 5)
            Log("Frame Generation routed alternating present queue %p through %p\n", incoming, fgPresentQueue);
    }
    return fgPresentQueue;
}

sl::FrameToken *NewFrameGenerationToken()
{
    const auto token = streamline.Export<PFun_slGetNewFrameToken *>("slGetNewFrameToken");
    if (!token)
        return nullptr;
    sl::FrameToken *frame = nullptr;
    static std::atomic<uint32_t> next{0};
    const uint32_t frameIndex = next.fetch_add(1, std::memory_order_relaxed) + 1;
    return token(frame, &frameIndex) == sl::Result::eOk ? frame : nullptr;
}

sl::FrameToken *StartFrameForAcquire()
{
    if (streamline.reflexFrameLimitActive)
    {
        // Bound the application's frame cadence before supplying the next Reflex token.
        static std::mutex acquirePacingMutex;
        static RenderFramePacer acquirePacer;
        const std::lock_guard lock(acquirePacingMutex);
        const auto factor=pacingFactor.load();
        // Apply the negotiated ratio only to our existing pre-input cadence.
        acquirePacer.WaitForNextFrame(FrameIntervalUs(fpsLimit,factor));
    }
    auto *frame = NewFrameGenerationToken();
    if (frame && streamline.reflexSleep)
    {
        const auto result = streamline.reflexSleep(*frame);
        static std::atomic<unsigned> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 3)
            Log("Streamline Reflex frame sleep: %u\n", static_cast<unsigned>(result));
    }
    return frame;
}

// Prepare at most one token on the engine thread between handing off
// the current views and collecting input for the next simulation step.
// Keep token consumption on Vulkan acquire, including menu-only frames.
void PaceBeforeInput()
{
    if(!streamline.reflexActive) return;
    const std::lock_guard lock(pacingLock);
    if(pendingAcquire) return;
    pendingAcquire=StartFrameForAcquire();
    static std::atomic<bool> reported{};
    if(pendingAcquire && !reported.exchange(true))
        Log("Reflex pre-input wait scheduled, %s FPS limit %u\n",limitIncludesFG?"output":"render",fpsLimit);
}

sl::FrameToken *TakeAcquireFrame()
{
    if(!paceBeforeInput) return StartFrameForAcquire();
    const std::lock_guard lock(pacingLock);
    if(!pendingAcquire) return StartFrameForAcquire();
    auto *frame=pendingAcquire;
    pendingAcquire=nullptr;
    return frame;
}

void RememberAcquiredFrame(VkSwapchainKHR chain, uint32_t index, sl::FrameToken *frame)
{
    const std::lock_guard lock(stateMutex);
    const auto found = streamline.backbuffers.find(chain);
    if (found != streamline.backbuffers.end() && index < found->second.size())
    {
        const auto image=found->second[index];
        fgBackbufferTokens.erase(image);
        fgAcquiredTokens[image] = frame;
    }
}

// Keep the presentation and render-submit markers paired to the acquired
// backbuffer in SR-only mode, without any FG resources or queue rerouting.
void TrackReflexSubmission(VkCommandBuffer command,VkImage backbuffer)
{
    if(tryTwoTimesFrameGeneration || !streamline.reflexActive || !streamline.markLatency)return;
    const auto token=fgAcquiredTokens.find(backbuffer);
    if(token==fgAcquiredTokens.end())return;
    fgCommandTokens[command]=fgBackbufferTokens[backbuffer]=token->second;
    fgAcquiredTokens.erase(token);
}

bool FrameGenerationCameraConstants(sl::Constants &values, const CommandState &state, const DescriptorData &bound,
    VkExtent2D extent, float jitterX, float jitterY)
{
    CameraUniform camera{};
    const auto *uniform = MappedUniform(state, bound, sizeof(camera), 1);
    if (!uniform || !state.jitterCaptured)
        return false;
    std::memcpy(camera.data(), uniform, sizeof(camera));
    const auto &projection = state.stableProjection;
    if (std::abs(projection[14]) < 0.1f || std::abs(projection[5]) < 0.1f || std::abs(projection[11]) < 0.01f)
        return false;

    const float direction = std::copysign(1.0f, projection[14]);
    const float depthMultiplier = projection[10] * direction;
    const float depthConstant = projection[11];
    const float atZero = -depthConstant / depthMultiplier;
    const float atOne = depthConstant / (1.0f - depthMultiplier);
    const float nearPlane = std::min(atZero, atOne);
    const float farPlane = std::max(atZero, atOne);
    if (!(nearPlane > 0.0f) || !(farPlane > nearPlane) || !std::isfinite(farPlane))
        return false;

    values.cameraNear = nearPlane;
    values.cameraFar = farPlane;
    values.depthInverted = atOne < atZero ? sl::eTrue : sl::eFalse;
    values.cameraAspectRatio = static_cast<float>(extent.width) / extent.height;
    values.cameraFOV = 2.0f * std::atan(1.0f / std::abs(projection[5]));
    values.cameraPinholeOffset = {projection[2] * direction, projection[6] * direction};
    values.cameraPos = {camera[6][0], camera[6][1], camera[6][2]};
    // Use the orientation of DOOM's frustum. Its right and forward vectors
    // alone would reconstruct an up vector with the opposite sign.
    values.cameraRight = {camera[2][0] - camera[1][0], camera[2][1] - camera[1][1], camera[2][2] - camera[1][2]};
    values.cameraUp = {camera[1][0] - camera[4][0], camera[1][1] - camera[4][1], camera[1][2] - camera[4][2]};
    sl::vectorNormalize(values.cameraRight);
    sl::vectorNormalize(values.cameraUp);
    sl::vectorCrossProduct(values.cameraFwd, values.cameraUp, values.cameraRight);
    const float facing = values.cameraFwd.x * (camera[1][0] + camera[5][0]) +
        values.cameraFwd.y * (camera[1][1] + camera[5][1]) + values.cameraFwd.z * (camera[1][2] + camera[5][2]);
    if (facing < 0.0f)
        values.cameraFwd = {-values.cameraFwd.x, -values.cameraFwd.y, -values.cameraFwd.z};
    sl::vectorNormalize(values.cameraFwd);
    values.jitterOffset = {jitterX, jitterY};
    values.mvecScale = {1.0f, 1.0f};
    values.cameraMotionIncluded = sl::eTrue;
    values.motionVectors3D = sl::eFalse;
    values.motionVectorsJittered = sl::eFalse;

    // Streamline consumes row-vector matrices. DOOM provides projection rows and a view-space Z sign.
    for (size_t row = 0; row < 4; ++row)
    {
        const float scale = row == 2 ? direction : 1.0f;
        values.cameraViewToClip[row] = {projection[row] * scale, projection[4 + row] * scale,
            projection[8 + row] * scale, projection[12 + row] * scale};
    }
    sl::matrixFullInvert(values.clipToCameraView, values.cameraViewToClip);
    sl::float4x4 currentViewToWorld = {
        sl::float4(values.cameraRight.x, values.cameraRight.y, values.cameraRight.z, 0.0f),
        sl::float4(values.cameraUp.x, values.cameraUp.y, values.cameraUp.z, 0.0f),
        sl::float4(values.cameraFwd.x, values.cameraFwd.y, values.cameraFwd.z, 0.0f),
        sl::float4(values.cameraPos.x, values.cameraPos.y, values.cameraPos.z, 1.0f)
    };
    if(previousFgCamera.valid) {
        const auto &a=previousFgCamera.viewToWorld[2], &b=currentViewToWorld[2];
        if(state.resetHistory || a.x*b.x+a.y*b.y+a.z*b.z < 0.70710678f) previousFgCamera={};
    }
    const auto &priorView = previousFgCamera.valid ? previousFgCamera.viewToWorld : currentViewToWorld;
    const auto &priorProjection = previousFgCamera.valid ? previousFgCamera.viewToClip : values.cameraViewToClip;
    const auto &priorForward = priorView[2];
    const auto &forward = currentViewToWorld[2];
    constexpr float minimumCutAlignment = 0.70710678f;
    const float viewAlignment = forward.x * priorForward.x + forward.y * priorForward.y + forward.z * priorForward.z;
    values.reset = state.resetHistory || !previousFgCamera.valid || viewAlignment < minimumCutAlignment ? sl::eTrue : sl::eFalse;
    sl::float4x4 cameraToPrevious{}, clipToPreviousCamera{};
    sl::calcCameraToPrevCamera(cameraToPrevious, currentViewToWorld, priorView);
    sl::matrixMul(clipToPreviousCamera, values.clipToCameraView, cameraToPrevious);
    sl::matrixMul(values.clipToPrevClip, clipToPreviousCamera, priorProjection);
    // Compare both transforms on the same recorded camera for diagnostics.
    const auto poseEstimate=values.clipToPrevClip;
    doom::Matrix uniforms{},exact{};
    const auto *frameData=MappedUniform(state,bound,sizeof(uniforms));
    if(!frameData) return false;
    std::memcpy(uniforms.data(),frameData,sizeof(uniforms));
    if(values.reset==sl::eFalse){
        if(!doom::engineMapping(camera,uniforms,priorProjection[2].z,priorProjection[3].z,exact))
            return false;
        for(int r=0;r<4;++r)
            values.clipToPrevClip[r]={exact[r][0],exact[r][1],exact[r][2],exact[r][3]};
    }
    sl::matrixFullInvert(values.prevClipToClip,values.clipToPrevClip);
    sl::float4x4 check{};
    sl::matrixMul(check,values.clipToPrevClip,values.prevClipToClip);
    for(int r=0;r<4;++r){
        const auto &p=check[r];
        const float row[]={p.x,p.y,p.z,p.w};
        for(int k=0;k<4;++k)
            if(!std::isfinite(row[k]) || std::abs(row[k]-float(r==k))>0.01f) return false;
    }
    AuditFgCamera(values,state,bound,camera,previousFgCamera,currentViewToWorld,poseEstimate);
    previousFgCamera = {currentViewToWorld, values.cameraViewToClip, true};
    return true;
}

VKAPI_ATTR VkResult VKAPI_CALL FrameGenerationQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo *submissions, VkFence fence)
{
    sl::FrameToken *frame = nullptr;
    bool capture = false;
    VkSubmitInfo extended{};
    std::array<VkSemaphore,8> signals{};
    {
        const std::lock_guard lock(stateMutex);
        for (uint32_t submit = 0; submit < count; ++submit)
        {
            const auto &submission = submissions[submit];
            for (uint32_t index = 0; index < submission.commandBufferCount; ++index)
            {
                const auto found = fgCommandTokens.find(submission.pCommandBuffers[index]);
                capture |= fgCompositorCapture.command == submission.pCommandBuffers[index];
                if (found != fgCommandTokens.end())
                {
                    frame = found->second;
                    // DOOM's own signal is consumed by a later game submission.
                    // SL and local retirement each need their own binary signal.
                    if(directFgDisplay && count==1 && !submission.pNext &&
                       submission.signalSemaphoreCount<=signals.size()-(directFgMotion?2u:1u)){
                        for(auto &[image,pair]:fgDirectFrames){
                            if(pair.owner!=frame || pair.producer!=submission.pCommandBuffers[index] || pair.signaled) continue;
                            extended=submission;
                            for(uint32_t i=0;i<submission.signalSemaphoreCount;i++)
                                signals[i]=submission.pSignalSemaphores[i];
                            signals[extended.signalSemaphoreCount++]=pair.ready;
                            if(pair.written) signals[extended.signalSemaphoreCount++]=pair.written;
                            extended.pSignalSemaphores=signals.data();
                            submissions=&extended;
                            pair.signaled=true;
                            pair.producer=VK_NULL_HANDLE;
                            break;
                        }
                    }
                    fgCommandTokens.erase(found);
                }
            }
        }
    }
    if (frame && streamline.markLatency)
        streamline.markLatency(sl::PCLMarker::eRenderSubmitStart, *frame);
    VkResult result;
    {
        std::unique_lock lock(fgVulkanQueueMutex,std::defer_lock);
        if(tryTwoTimesFrameGeneration)lock.lock();
        result = frameGenerationQueueSubmit(queue, count, submissions, fence);
    }
    if (capture && result == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        fgCompositorCapture.submittedQueue = queue;
    }
    if (frame && streamline.markLatency)
        streamline.markLatency(sl::PCLMarker::eRenderSubmitEnd, *frame);
    return result;
}

// Serialized with QueuePresent, including when DOOM retires an old
// swapchain after the new chain has already presented.
unsigned matchedFrames = 0;
void SetGenerationEnabled(bool enable)
{
    if (enable == generationActive || !streamline.setFrameGenerationOptions) return;
    const sl::ViewportHandle viewport{0};
    sl::DLSSGOptions options{};
    options.mode = enable ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
    if(enable){
        sl::DLSSGState caps{};
        if(!streamline.getFrameGenerationState)return;
        const auto read=streamline.getFrameGenerationState(viewport,caps,nullptr);
        const auto selected=SelectMultiplier(requestedMultiplier,caps.numFramesToGenerateMax);
        if(read!=sl::Result::eOk || !selected){
            if(matchedFrames==2 || matchedFrames%300==0)
                Log("FG capacity unavailable: state %u, maximum generated %u. Waiting for runtime.\n",
                    unsigned(read),caps.numFramesToGenerateMax);
            return;
        }
        activeMultiplier=selected;
        if(matchedFrames==2 || matchedFrames%300==0)
            Log("FG requested %ux, runtime maximum %ux, selected %ux\n",
                requestedMultiplier,caps.numFramesToGenerateMax+1,selected);
    }
    // Streamline counts the interpolated frames only.
    options.numFramesToGenerate=activeMultiplier-1;
    // RetireFgDisplayPair relies on the presenting queue being blocked.
    options.queueParallelismMode=sl::DLSSGQueueParallelismMode::eBlockPresentingClientQueue;
    options.enableUserInterfaceRecomposition = sl::eTrue;
    const auto result = streamline.setFrameGenerationOptions(viewport, options);
    if(!enable || result==sl::Result::eOk || matchedFrames==2 || matchedFrames%300==0)
        Log("Streamline %ux Frame Generation %s: %u\n",activeMultiplier,enable ? "enable" : "disable",unsigned(result));
    if(result==sl::Result::eOk){
        generationActive=enable;
        pacingFactor.store(enable && limitIncludesFG ? activeMultiplier : 1u);
    }
}

void PauseGenerationForSwapchain(VkSwapchainKHR retiring)
{
    const std::lock_guard lock(fgPresentMutex);
    if (retiring && retiring != fgPresentChain) return;
    matchedFrames=0;
    SetGenerationEnabled(false);
}

sl::FrameToken *BeforeFrameGenerationPresent(const VkPresentInfoKHR &present)
{
    if (!streamline.markLatency || (tryTwoTimesFrameGeneration ? !streamline.setFrameGenerationOptions : !streamline.reflexActive))
        return nullptr;
    sl::FrameToken *frame = nullptr;
    if (present.swapchainCount == 1)
    {
        const std::lock_guard lock(stateMutex);
        const auto chain = streamline.backbuffers.find(present.pSwapchains[0]);
        const uint32_t index = present.pImageIndices[0];
        if (chain != streamline.backbuffers.end() && index < chain->second.size())
        {
            if (fgCompositorCapture.submittedQueue && fgCompositorCapture.output == chain->second[index])
            {
                const std::lock_guard queueLock(fgVulkanQueueMutex);
                fgCompositorCapture.Save();
            }
            fgAcquiredTokens.erase(chain->second[index]);
            const auto found = fgBackbufferTokens.find(chain->second[index]);
            if (found != fgBackbufferTokens.end())
            {
                frame = found->second;
                fgBackbufferTokens.erase(found);
            }
        }
    }
    if(!tryTwoTimesFrameGeneration){
        if(frame)streamline.markLatency(sl::PCLMarker::ePresentStart,*frame);
        return frame;
    }
    if (frame)
    {
        ++matchedFrames;
    }
    else
    {
        const std::lock_guard lock(stateMutex);
        lineage.discontinuity();
        previousFgCamera={};
        matchedFrames = 0;
    }
    SetGenerationEnabled(frame && (generationActive || matchedFrames >= 2));
    if (frame)
        streamline.markLatency(sl::PCLMarker::ePresentStart, *frame);
    return frame;
}

VkSemaphore FgReadyForPresent(const VkPresentInfoKHR &info,sl::FrameToken *token)
{
    if(!token || info.swapchainCount!=1) return VK_NULL_HANDLE;
    const std::lock_guard lock(stateMutex);
    const auto chain=streamline.backbuffers.find(info.pSwapchains[0]);
    const uint32_t index=info.pImageIndices[0];
    if(chain==streamline.backbuffers.end() || index>=chain->second.size()) return VK_NULL_HANDLE;
    const auto it=fgDirectFrames.find(chain->second[index]);
    if(it==fgDirectFrames.end() || it->second.owner!=token || !it->second.signaled) return VK_NULL_HANDLE;
    return it->second.ready;
}

// When interpolation pauses the SL input timeline can be zero and the
// presentation queue can run ahead. Wait on the writer independently.
void RetireFgDisplayPair(const VkPresentInfoKHR &info, sl::FrameToken *token, const sl::DLSSGState &state)
{
    if(info.swapchainCount!=1 || !info.waitSemaphoreCount || !frameGenerationQueueSubmit) return;
    const std::lock_guard lock(stateMutex);
    const auto chain=streamline.backbuffers.find(info.pSwapchains[0]);
    const uint32_t index=info.pImageIndices[0];
    if(chain==streamline.backbuffers.end() || index>=chain->second.size()) return;
    auto it=fgDirectFrames.find(chain->second[index]);
    if(it==fgDirectFrames.end()) return;
    auto &pair=it->second;
    if(pair.owner!=token || pair.submitted || !pair.consumed) return;
    pair.owner=nullptr;
    const std::lock_guard queueLock(fgVulkanQueueMutex);
    if(fgPresentChain!=info.pSwapchains[0] || !fgPresentQueue) return;
    VkSubmitInfo after{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    const auto timeline=reinterpret_cast<VkSemaphore>(state.inputsProcessingCompletionFence);
    const uint64_t value=state.lastPresentInputsProcessingCompletionFenceValue;
    VkTimelineSemaphoreSubmitInfo point{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    const VkPipelineStageFlags stages[2]={VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
    VkSemaphore waits[2]{};
    uint64_t values[2]{};
    if(pair.written) waits[after.waitSemaphoreCount++]=pair.written;
    if(value){
        if(!timeline) return;
        values[after.waitSemaphoreCount]=value;
        waits[after.waitSemaphoreCount++]=timeline;
        point.waitSemaphoreValueCount=after.waitSemaphoreCount;
        point.pWaitSemaphoreValues=values;
        after.pNext=&point;
    }
    if(after.waitSemaphoreCount){
        after.pWaitSemaphores=waits;
        after.pWaitDstStageMask=stages;
    }
    const auto result=frameGenerationQueueSubmit(fgPresentQueue,1,&after,pair.consumed);
    pair.submitted=result==VK_SUCCESS;
    if(!pair.submitted) Log("FG display completion marker failed: %d\n",result);
}

void AfterFrameGenerationPresent(sl::FrameToken *frame, VkResult result, const VkPresentInfoKHR *direct)
{
    if (!frame || !streamline.markLatency)return;
    const auto marker=streamline.markLatency(sl::PCLMarker::ePresentEnd, *frame);
    if(!tryTwoTimesFrameGeneration){
        static std::atomic<bool> logged{};
        if(!logged.exchange(true))Log("Reflex SR-only present marker: %u\n",unsigned(marker));
        return;
    }
    if(!streamline.getFrameGenerationState)return;
    const sl::ViewportHandle viewport{0};
    sl::DLSSGState stats{};
    const auto read = streamline.getFrameGenerationState(viewport, stats, nullptr);
    if(direct && result==VK_SUCCESS && read==sl::Result::eOk)
        RetireFgDisplayPair(*direct,frame,stats);
    static unsigned samples = 0;
    static unsigned presented = 0;
    static unsigned fullMultiplier = 0;
    if (read == sl::Result::eOk)
    {
        presented += stats.numFramesActuallyPresented;
        fullMultiplier += stats.numFramesActuallyPresented == activeMultiplier;
    }
    ++samples;
    if (samples <= 6 || samples % 120 == 0 || result != VK_SUCCESS)
    {
        Log("Streamline %ux present %u: read %u, flags 0x%X, frame count %u, total %u, at target %u, VkResult %d\n",
            activeMultiplier, samples, static_cast<unsigned>(read), static_cast<unsigned>(stats.status), stats.numFramesActuallyPresented,
            presented, fullMultiplier, result);
        if (streamline.presentationWindow)
            Log("Reflex pacing sample %u, game foreground %d\n", samples, GetForegroundWindow() == streamline.presentationWindow);
    }
}
