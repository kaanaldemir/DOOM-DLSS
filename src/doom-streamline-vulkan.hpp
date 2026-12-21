struct StreamlineVulkan
{
    HMODULE module = nullptr;
    bool instanceCreated = false;
    bool deviceCreated = false;
    bool reflexFrameLimitActive = false;
    bool reflexActive = false;
    HWND presentationWindow = nullptr;
    bool compositorReadbackAvailable = false;
    VkFormat presentationFormat = VK_FORMAT_UNDEFINED;
    PFN_vkQueuePresentKHR present = nullptr;
    PFun_slDLSSGGetState *getFrameGenerationState = nullptr;
    PFun_slDLSSGSetOptions *setFrameGenerationOptions = nullptr;
    PFun_slPCLSetMarker *markLatency = nullptr;
    PFun_slReflexSleep *reflexSleep = nullptr;
    std::unordered_map<VkSwapchainKHR, std::vector<VkImage>> backbuffers;
    PVOID failureHandler = nullptr;
    PFN_vkGetInstanceProcAddr instanceProc = nullptr;
    PFN_vkGetDeviceProcAddr deviceProc = nullptr;

    template<typename Procedure> Procedure Export(const char *name) const
    {
        return reinterpret_cast<Procedure>(GetProcAddress(module, name));
    }

    void Initialize()
    {
#ifdef DOOM_DROPIN
        const auto directory=runtimePath;
#else
        wchar_t directory[MAX_PATH]{};
        const DWORD length = GetEnvironmentVariableW(L"DOOM_STREAMLINE_PATH", directory, std::size(directory));
        if (length == 0 || length >= std::size(directory))
            return;
#endif
        wchar_t path[MAX_PATH]{};
        const int written = _snwprintf(path, std::size(path), L"%ls\\sl.interposer.dll", directory);
        if (written <= 0 || static_cast<size_t>(written) >= std::size(path))
            return;
        module = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto init = Export<PFun_slInit *>("slInit");
        instanceProc = Export<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
        deviceProc = Export<PFN_vkGetDeviceProcAddr>("vkGetDeviceProcAddr");
        if (!init || !instanceProc || !deviceProc)
            return;

        const sl::Feature features[] = {sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL};
        const wchar_t *paths[] = {directory};
        sl::Preferences preferences{};
        preferences.renderAPI = sl::RenderAPI::eVulkan;
        preferences.engine = sl::EngineType::eCustom;
        preferences.projectId = projectId;
        preferences.engineVersion = engineVersion;
        // Reflex and PCL are independent of DLSS-G.
        preferences.featuresToLoad = features + (tryTwoTimesFrameGeneration ? 0 : 1);
        preferences.numFeaturesToLoad = tryTwoTimesFrameGeneration ? 3u : 2u;
        preferences.pathsToPlugins = paths;
        preferences.numPathsToPlugins = static_cast<uint32_t>(std::size(paths));
#ifdef DOOM_DROPIN
        preferences.pathToLogsAndData = runtimePath;
#else
        preferences.pathToLogsAndData = L".";
#endif
        preferences.flags = sl::PreferenceFlags::eUseManualHooking | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
        const auto result = init(preferences, sl::kSDKVersion);
        initialized = result == sl::Result::eOk;
        Log("Streamline Vulkan init: %u\n", static_cast<unsigned>(result));
        if (initialized)
            failureHandler = AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS *failure) -> LONG {
                if (failure->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
                    return EXCEPTION_CONTINUE_SEARCH;
                const auto address = failure->ContextRecord->Rip ? failure->ContextRecord->Rip :
                    *reinterpret_cast<const ULONG_PTR *>(failure->ContextRecord->Rsp);
                HMODULE image{};
                wchar_t path[MAX_PATH]{};
                if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<const wchar_t *>(address), &image))
                    GetModuleFileNameW(image, path, std::size(path));
                Log("Streamline test fault PC %llX, caller %ls+%llX\n", failure->ContextRecord->Rip, path,
                    address - reinterpret_cast<ULONG_PTR>(image));
                return EXCEPTION_CONTINUE_SEARCH;
            });
    }

    PFN_vkCreateInstance InstanceCreator() const
    {
        return initialized ? Export<PFN_vkCreateInstance>("vkCreateInstance") : nullptr;
    }

    PFN_vkCreateDevice DeviceCreator(VkInstance instance) const
    {
        return instanceCreated ? reinterpret_cast<PFN_vkCreateDevice>(instanceProc(instance, "vkCreateDevice")) : nullptr;
    }

    void DeviceReady(VkDevice device, VkPhysicalDevice physical)
    {
        deviceCreated = true;
        present = reinterpret_cast<PFN_vkQueuePresentKHR>(deviceProc(device, "vkQueuePresentKHR"));
        InspectFrameGeneration(physical);
    }

    void InspectFrameGeneration(VkPhysicalDevice physical)
    {
        const auto supported = Export<PFun_slIsFeatureSupported *>("slIsFeatureSupported");
        const auto getFeature = Export<PFun_slGetFeatureFunction *>("slGetFeatureFunction");
        sl::AdapterInfo adapter{};
        adapter.vkPhysicalDevice = physical;
        if(!supported || !getFeature)return;
        void *function = nullptr;
        if (tryTwoTimesFrameGeneration) {
            if(supported(sl::kFeatureDLSS_G, adapter)==sl::Result::eOk &&
                getFeature(sl::kFeatureDLSS_G, "slDLSSGGetState", function)==sl::Result::eOk && function){
                getFrameGenerationState=reinterpret_cast<PFun_slDLSSGGetState *>(function);
                function=nullptr;
                if(getFeature(sl::kFeatureDLSS_G,"slDLSSGSetOptions",function)==sl::Result::eOk)
                    setFrameGenerationOptions=reinterpret_cast<PFun_slDLSSGSetOptions *>(function);
            }
            if(!setFrameGenerationOptions)Log("Streamline Frame Generation is unavailable on the game device\n");
        }
        function = nullptr;
        if (getFeature(sl::kFeaturePCL, "slPCLSetMarker", function) == sl::Result::eOk)
            markLatency = reinterpret_cast<PFun_slPCLSetMarker *>(function);
        if (supported(sl::kFeatureReflex,adapter)==sl::Result::eOk)
        {
            function = nullptr;
            if (getFeature(sl::kFeatureReflex, "slReflexSleep", function) == sl::Result::eOk)
                reflexSleep = reinterpret_cast<PFun_slReflexSleep *>(function);
            function = nullptr;
            if (getFeature(sl::kFeatureReflex, "slReflexSetOptions", function) == sl::Result::eOk)
            {
                sl::ReflexOptions options{};
                options.mode = sl::ReflexMode::eLowLatency;
                // With FG active, applying a scaled interval via Reflex again can
                // multiply the wait twice. Keep the driver at the output target.
                const auto setReflex=reinterpret_cast<PFun_slReflexSetOptions *>(function);
                if(testReflexFrameLimit && fpsLimit && reflexSleep)
                    options.frameLimitUs=FrameIntervalUs(fpsLimit,1);
                const auto result=setReflex(options);
                reflexActive=result==sl::Result::eOk && reflexSleep;
                reflexFrameLimitActive = reflexActive && options.frameLimitUs != 0;
                Log("Streamline Reflex low latency setup: %u, frame interval %u microseconds\n",
                    static_cast<unsigned>(result), options.frameLimitUs);
                function=nullptr;
                if(getFeature(sl::kFeatureReflex,"slReflexGetState",function)==sl::Result::eOk && function){
                    sl::ReflexState state{};
                    auto status=reinterpret_cast<PFun_slReflexGetState*>(function)(state);
                    Log("Reflex status %u, low latency available %d\n",unsigned(status),state.lowLatencyAvailable);
                }
            }
        }
        if(!reflexActive)Log("Reflex Low Latency unavailable\n");
    }

    void ReportPresentState() const
    {
        if (!getFrameGenerationState)
            return;
        const sl::ViewportHandle viewport{0};
        sl::DLSSGState state{};
        const auto result = getFrameGenerationState(viewport, state, nullptr);
        Log("Streamline Frame Generation present state: %u, flags 0x%X, maximum generated frames %u, presented %u\n",
            static_cast<unsigned>(result), static_cast<unsigned>(state.status),
            state.numFramesToGenerateMax, state.numFramesActuallyPresented);
    }

    void Shutdown()
    {
        if (failureHandler)
        {
            RemoveVectoredExceptionHandler(failureHandler);
            failureHandler = nullptr;
        }
        if (initialized)
        {
            if (const auto shutdown = Export<PFun_slShutdown *>("slShutdown"))
                shutdown();
            initialized = false;
            getFrameGenerationState = nullptr;
            setFrameGenerationOptions = nullptr;
            markLatency = nullptr;
            reflexSleep = nullptr;
            reflexActive = false;
            reflexFrameLimitActive = false;
            backbuffers.clear();
        }
    }

private:
    bool initialized = false;
};

StreamlineVulkan streamline;
PFN_vkDestroyInstance destroyInstance;
PFN_vkEnumeratePhysicalDevices enumeratePhysicalDevices;
PFN_vkCreateWin32SurfaceKHR createWin32Surface;
PFN_vkDestroySurfaceKHR destroySurface;
PFN_vkCreateSwapchainKHR createSwapchain;
PFN_vkDestroySwapchainKHR destroySwapchain;
PFN_vkGetSwapchainImagesKHR getSwapchainImages;
PFN_vkAcquireNextImageKHR acquireNextImage;
PFN_vkDeviceWaitIdle deviceWaitIdle;

template<typename Procedure>
Procedure InstanceProcedure(VkInstance instance, const char *name, Procedure regular)
{
    return streamline.instanceCreated ? reinterpret_cast<Procedure>(streamline.instanceProc(instance, name)) : regular;
}

template<typename Procedure>
Procedure DeviceProcedure(VkDevice device, const char *name, Procedure regular)
{
    return streamline.deviceCreated ? reinterpret_cast<Procedure>(streamline.deviceProc(device, name)) : regular;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks *allocator)
{
    const auto destroy = InstanceProcedure(instance, "vkDestroyInstance", destroyInstance);
    streamline.Shutdown();
    destroy(instance, allocator);
    streamline.instanceCreated = false;
}

VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance instance, uint32_t *count, VkPhysicalDevice *devices)
{
    return InstanceProcedure(instance, "vkEnumeratePhysicalDevices", enumeratePhysicalDevices)(instance, count, devices);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateWin32Surface(VkInstance instance, const VkWin32SurfaceCreateInfoKHR *info,
    const VkAllocationCallbacks *allocator, VkSurfaceKHR *surface)
{
    const auto result = InstanceProcedure(instance, "vkCreateWin32SurfaceKHR", createWin32Surface)(instance, info, allocator, surface);
    if (result == VK_SUCCESS && testReflexFrameLimit)
        streamline.presentationWindow = info->hwnd;
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroySurface(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator)
{
    if (tryTwoTimesFrameGeneration) ForgetPresentQueue();
    InstanceProcedure(instance, "vkDestroySurfaceKHR", destroySurface)(instance, surface, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR *info,
    const VkAllocationCallbacks *allocator, VkSwapchainKHR *swapchain)
{
    auto revised = *info;
    if (tryTwoTimesFrameGeneration) PauseGenerationForSwapchain();
    if (traceFgCompositor && ngxPhysicalDevice)
    {
        const auto capabilities = VulkanProc<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>("vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
        VkSurfaceCapabilitiesKHR caps{};
        if (capabilities && capabilities(ngxPhysicalDevice, info->surface, &caps) == VK_SUCCESS &&
            (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
            revised.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    const auto result = DeviceProcedure(device, "vkCreateSwapchainKHR", createSwapchain)(device, &revised, allocator, swapchain);
    if (result == VK_SUCCESS)
    {
        streamline.compositorReadbackAvailable = (revised.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        streamline.presentationFormat = revised.imageFormat;
        OnResolveSwapchainCreated(device, info->imageExtent);
    }
    if (streamline.deviceCreated)
        Log("Streamline swapchain: %d at %u x %u, format %d, present mode %d\n", result,
            info->imageExtent.width, info->imageExtent.height, info->imageFormat, info->presentMode);
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchain(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks *allocator)
{
    if (tryTwoTimesFrameGeneration || streamline.reflexActive)
    {
        if(tryTwoTimesFrameGeneration)PauseGenerationForSwapchain(swapchain);
        const std::lock_guard lock(stateMutex);
        streamline.backbuffers.erase(swapchain);
    }
    DeviceProcedure(device, "vkDestroySwapchainKHR", destroySwapchain)(device, swapchain, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL GetSwapchainImages(VkDevice device, VkSwapchainKHR swapchain, uint32_t *count, VkImage *imagesOut)
{
    const auto result = DeviceProcedure(device, "vkGetSwapchainImagesKHR", getSwapchainImages)(device, swapchain, count, imagesOut);
    if ((tryTwoTimesFrameGeneration || streamline.reflexActive) && result == VK_SUCCESS && imagesOut && *count)
    {
        const std::lock_guard lock(stateMutex);
        streamline.backbuffers[swapchain] = std::vector<VkImage>(imagesOut, imagesOut + *count);
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL AcquireNextImage(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
    VkSemaphore semaphore, VkFence fence, uint32_t *index)
{
    auto *frame = (tryTwoTimesFrameGeneration || streamline.reflexActive) ? TakeAcquireFrame() : nullptr;
    const auto result = DeviceProcedure(device, "vkAcquireNextImageKHR", acquireNextImage)(device, swapchain, timeout, semaphore, fence, index);
    if (frame && (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR))
        RememberAcquiredFrame(swapchain, *index, frame);
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL DeviceWaitIdle(VkDevice device)
{
    return DeviceProcedure(device, "vkDeviceWaitIdle", deviceWaitIdle)(device);
}
