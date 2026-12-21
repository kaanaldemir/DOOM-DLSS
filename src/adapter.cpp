#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <xinput.h>
#ifdef DOOM_DROPIN
#include <dxgi.h>
#endif

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#include <nvsdk_ngx_vk.h>
#include <sl.h>
#include <sl_dlss_g.h>
#include <sl_pcl.h>
#include <sl_reflex.h>

#include <array>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <sl_matrix_helpers.h>
#include "frames.hpp"
#include "camera.hpp"
#include "sampling.hpp"

namespace
{
using Bindings = std::array<VkDescriptorImageInfo, 9>;
struct DescriptorData
{
    Bindings images{};
    VkDescriptorImageInfo postprocessOutput{};
    std::array<VkDescriptorBufferInfo, 2> uniforms{};
    std::array<bool, 2> dynamic{};
};
struct FgDisplayInputs;
struct CommandState
{
#ifdef DOOM_DROPIN
    FgDisplayInputs *display{};
    VkImage acquired{},compositeSource{};
    uint64_t compositeSequence{};
    VkDescriptorSet compositeSet{};
#endif
    VkPipeline compute = VK_NULL_HANDLE;
    VkPipeline graphics = VK_NULL_HANDLE;
    VkDescriptorSet firstComputeSet = VK_NULL_HANDLE;
    VkPipelineLayout computeSetLayout{};
    VkDescriptorSet firstGraphicsSet = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkExtent2D extent{};
    VkViewport viewport{};
    VkRect2D scissor{};
    std::array<uint32_t, 2> dynamicOffsets{};
    uint32_t dynamicOffsetCount = 0;
    std::array<uint32_t, 2> computeDynamicOffsets{};
    uint32_t computeDynamicOffsetCount = 0;
    bool taaDraw = false;
    bool jitterCaptured = false;
    bool resetHistory = false;
    int gpuSample = -1;
    bool gpuStampsWritten = false;
    bool bypassed = false;
    bool pendingColor = false;
    VkImage rawScene{}, hdrTarget{};
    VkImageLayout rawLayout{}, hdrLayout{};
    VkExtent2D rawSize{};
    std::array<float, 16> stableProjection{};
    float jitterNdcX = 0.0f;
    float jitterNdcY = 0.0f;
};

struct BufferMemory { VkDeviceMemory memory; VkDeviceSize offset; };
struct MappedMemory { const unsigned char *data; VkDeviceSize offset; VkDeviceSize length; };
std::mutex stateMutex;
std::unordered_map<VkShaderModule, uint32_t> taaShaders;
std::unordered_map<VkPipeline, uint32_t> taaPipelines;
std::unordered_map<VkPipeline, VkPipeline> fastTaaPipelines;
std::unordered_map<VkPipeline, VkPipeline> metadataPipelines;
bool canBlitHdr=false;
std::unordered_map<VkPipeline, VkPipeline> qualityFinalPipelines;
std::unordered_map<VkPipeline, VkPipeline> qualityComputeFinalPipelines;
std::unordered_map<VkPipeline, VkPipeline> displayTilePipelines;
std::unordered_map<VkShaderModule, uint32_t> projectionShaders;
std::unordered_map<VkPipeline, uint32_t> projectionPipelines;
std::unordered_map<VkBuffer, BufferMemory> buffers;
std::unordered_map<VkDeviceMemory, MappedMemory> mappings;
std::unordered_map<VkCommandBuffer, CommandState> commands;
std::unordered_map<VkImage, VkImageCreateInfo> images;
std::unordered_map<VkImage, VkDeviceMemory> imageMemory;
std::unordered_map<VkImageView, VkImageViewCreateInfo> views;
std::unordered_map<VkDescriptorSet, DescriptorData> descriptorSets;
std::unordered_map<VkFramebuffer, std::array<VkImageView, 2>> attachments;
std::unordered_map<VkRenderPass, VkImageLayout> finalColorLayout;
std::unordered_map<VkShaderModule, uint32_t> tracedShaders;
std::unordered_map<VkPipeline, uint32_t> tracedPipelines;
uint32_t qualityTaaPasses = 0;
uint32_t qualityScaledPasses = 0;
uint32_t qualityJitterPasses = 0;
unsigned samples = 0;

PFN_vkCreateShaderModule createShaderModule;
PFN_vkDestroyShaderModule destroyShaderModule;
PFN_vkCreateComputePipelines createComputePipelines;
PFN_vkCreateGraphicsPipelines createGraphicsPipelines;
PFN_vkDestroyPipeline destroyPipeline;
PFN_vkBeginCommandBuffer beginCommandBuffer;
PFN_vkCmdBindPipeline bindPipeline;
PFN_vkCmdBindDescriptorSets bindDescriptorSets;
PFN_vkCmdSetViewport setViewport;
PFN_vkCmdSetScissor setScissor;
PFN_vkCmdDispatch dispatch;
PFN_vkCreateImage createImage;
PFN_vkDestroyImage destroyImage;
PFN_vkCreateImageView createImageView;
PFN_vkDestroyImageView destroyImageView;
PFN_vkUpdateDescriptorSets updateDescriptorSets;
PFN_vkCreateFramebuffer createFramebuffer;
PFN_vkDestroyFramebuffer destroyFramebuffer;
PFN_vkCmdBeginRenderPass beginRenderPass;
PFN_vkCmdEndRenderPass endRenderPass;
PFN_vkCmdDrawIndexed drawIndexed;
PFN_vkCreateRenderPass createRenderPass;
PFN_vkQueuePresentKHR queuePresent;
PFN_vkBindBufferMemory bindBufferMemory;
PFN_vkBindImageMemory bindImageMemory;
PFN_vkDestroyBuffer destroyBuffer;
PFN_vkMapMemory mapMemory;
PFN_vkUnmapMemory unmapMemory;
PFN_vkCreateInstance createInstance;
PFN_vkCreateDevice createDevice;
PFN_vkDestroyDevice destroyDevice;
VkInstance gameInstance = VK_NULL_HANDLE;
VkDevice ngxDevice = VK_NULL_HANDLE;
VkPhysicalDevice ngxPhysicalDevice = VK_NULL_HANDLE;
HMODULE ngxModule = nullptr;
NVSDK_NGX_Handle *nativeDlaa = nullptr;
NVSDK_NGX_Parameter *resolveParameters = nullptr;
VkExtent2D activeResolveInput{};
VkExtent2D activeResolveOutput{};
std::chrono::steady_clock::time_point retryResolveAfter{};
std::atomic<bool> rebuildResolveAtPresent{false};
unsigned resolveGeneration = 0;
uintptr_t timingImageBase{};
bool evaluateExperiment=true, fullResolutionPost=true, profileGpu=false;
constexpr bool qualityProbe=true, traceResolutionScale=true, replaceResolve=true, verboseProbe=false;
bool superResolution=true;
auto qualityPreset=NVSDK_NGX_DLSS_Hint_Render_Preset_J;
struct ReconstructionMode {
    const wchar_t *key;
    const char *label;
    doom::Sampling sampling;
    NVSDK_NGX_PerfQuality_Value quality;
    const char *hint;
};
constexpr ReconstructionMode modes[]={
    {L"Quality","DLSS Quality",doom::quality,NVSDK_NGX_PerfQuality_Value_MaxQuality,NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality},
    {L"DLAA","DLAA",doom::dlaa,NVSDK_NGX_PerfQuality_Value_DLAA,NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA},
    {L"Balanced","DLSS Balanced",doom::balanced,NVSDK_NGX_PerfQuality_Value_Balanced,NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced},
    {L"Performance","DLSS Performance",doom::performance,NVSDK_NGX_PerfQuality_Value_MaxPerf,NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance},
    {L"UltraPerformance","DLSS Ultra Performance",doom::ultraPerformance,NVSDK_NGX_PerfQuality_Value_UltraPerformance,NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance}
};
const ReconstructionMode *mode=&modes[0];
auto sceneSampling=doom::quality;
bool probeStreamline=true, probeFrameGenerationInputs=true;
bool tryTwoTimesFrameGeneration=false, testReflexFrameLimit=false;
bool traceFgCompositor=false, prepareFgCompositor=false;
unsigned fpsLimit=120;
bool limitIncludesFG=false;
// Publish a new ratio only after the runtime accepts the corresponding mode.
// Reading the frames presented on a single refresh would oscillate on focus loss.
std::atomic<unsigned> pacingFactor{1};
unsigned FrameIntervalUs(unsigned fps,unsigned factor){
    return fps ? unsigned((1000000ULL*factor+fps-1)/fps) : 0;
}
unsigned replacedDraws = 0;
wchar_t shaderDirectory[MAX_PATH]{};
void ExpandQualityPostprocess();
void RegisterResolve(VkImage image, const CommandState &state, const DescriptorData &bound,
    VkExtent2D input, float jitterX, float jitterY, bool reset);
void ForgetResolve(VkImage image);
void ForgetCommand(VkCommandBuffer command);
sl::FrameToken *StartFrameForAcquire();
sl::FrameToken *TakeAcquireFrame();
void PaceBeforeInput();
bool paceBeforeInput{};
void RememberAcquiredFrame(VkSwapchainKHR chain, uint32_t index, sl::FrameToken *frame);
void OnResolveSwapchainCreated(VkDevice device, VkExtent2D extent);
void ResetFrameGenerationTracking();
void PauseGenerationForSwapchain(VkSwapchainKHR retiring = VK_NULL_HANDLE);
void ForgetPresentQueue();
bool generationActive = false;
unsigned requestedMultiplier=2;
unsigned activeMultiplier=2;
unsigned SelectMultiplier(unsigned request,unsigned maxGenerated){
    return maxGenerated ? std::min(request,1u+std::min(5u,maxGenerated)) : 0u;
}
std::mutex fgPresentMutex;

template<size_t N>
size_t ReadShader(unsigned id,const wchar_t *filename,std::array<uint32_t,N>& code)
{
#ifdef DOOM_DROPIN
    extern HMODULE loaderModule;
    auto resource=FindResourceW(loaderModule,MAKEINTRESOURCEW(id),MAKEINTRESOURCEW(10));
    if(!resource)return 0;
    auto bytes=SizeofResource(loaderModule,resource);
    auto data=LockResource(LoadResource(loaderModule,resource));
    if(!data || bytes>sizeof(code) || bytes%4)return 0;
    std::memcpy(code.data(),data,bytes);
    return bytes;
#else
    wchar_t path[MAX_PATH]{};
    const auto written = _snwprintf(path, std::size(path), L"%ls%ls%ls", shaderDirectory,
        shaderDirectory[0] ? L"\\" : L"", filename);
    auto file=written > 0 && static_cast<size_t>(written) < std::size(path) ? _wfopen(path, L"rb") : nullptr;
    if(!file)return 0;
    auto bytes=std::fread(code.data(),1,sizeof(code),file);
    bool complete=std::feof(file)!=0 && !std::ferror(file);
    std::fclose(file);
    return complete && !(bytes%4) ? bytes : 0;
#endif
}

constexpr char projectId[] = "f24ae247-cf6a-4515-855d-58a3108a4ee2";
constexpr char engineVersion[] = "DOOM-2016-13954591";
#ifdef DOOM_DROPIN
#include "dropin.hpp"
#include "mfg-provider.hpp"
#else
constexpr wchar_t ngxPath[] = L".\\ngx-data";
#endif
VkExtensionProperties defaultInstanceExtensions[] = {
    {VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME, 1}
};
VkExtensionProperties defaultDeviceExtensions[] = {
    {VK_NVX_BINARY_IMPORT_EXTENSION_NAME, 1},
    {VK_NVX_IMAGE_VIEW_HANDLE_EXTENSION_NAME, 2},
    {VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME, 1},
    {VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME, 2}
};

void Log(const char *format, ...)
{
#ifdef DOOM_DROPIN
    FILE *output = _wfopen(packageLog,L"a");
#else
    FILE *output = std::fopen("doom-native-taa-probe.log", "a");
#endif
    if (!output)
        return;
    va_list args;
    va_start(args, format);
    std::vfprintf(output, format, args);
    va_end(args);
    std::fclose(output);
}

void NVSDK_CONV NgxLog(const char *message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
{
    if (message)
        Log("[NGX] %s\n", message);
}

// The driver implements the MSVC ABI. Its overloaded virtual methods are in
// a different order from the layout produced by the GNU compiler for this probe.
template <typename Value>
void SetNgxParameter(NVSDK_NGX_Parameter *parameters, const char *name, Value value)
{
    size_t slot;
    if constexpr (std::is_same_v<Value, void *>) slot = 0;
    else if constexpr (std::is_same_v<Value, int>) slot = 3;
    else if constexpr (std::is_same_v<Value, unsigned int>) slot = 4;
    else if constexpr (std::is_same_v<Value, float>) slot = 6;
    else static_assert(!sizeof(Value), "Unsupported driver parameter type");
    using Setter = void (NVSDK_CONV *)(NVSDK_NGX_Parameter *, const char *, Value);
    const auto functions = *reinterpret_cast<const void *const *const *>(parameters);
    reinterpret_cast<Setter>(functions[slot])(parameters, name, value);
}

NVSDK_NGX_Result GetNgxInteger(NVSDK_NGX_Parameter *parameters, const char *name, int *value)
{
    using Getter = NVSDK_NGX_Result (NVSDK_CONV *)(NVSDK_NGX_Parameter *, const char *, int *);
    const auto functions = *reinterpret_cast<const void *const *const *>(parameters);
    return reinterpret_cast<Getter>(functions[11])(parameters, name, value);
}

#include "resolve.hpp"
#include "lifetime.hpp"
#include "doom-engine-call.hpp"
#include "doom-render-cap.hpp"
#include "doom-streamline-vulkan.hpp"
#include "doom-fg-display-inputs.hpp"

using EncodeTemporal = void (*)(unsigned char *, const void *);
using SelectPostTarget = void (*)(void *, void *, uint32_t, uint32_t);
EncodeTemporal encodeTemporal = nullptr;
SelectPostTarget selectPostTarget = nullptr;
struct QualityPostScale
{
    unsigned char *pass = nullptr;
    std::array<float, 2> passScale{};
    std::array<float, 2> globalScale{};
    std::array<float, 4> projectionScale{};
    void *uniformRenderer = nullptr;
    const void *uniform = nullptr;
    std::array<float, 4> savedUniform{};
    bool scheduled = false;
    bool expanded = false;
};
thread_local QualityPostScale postScale;
// The view setup and the temporal draw can be recorded by different workers.
// History belongs to the active resolve, not to the worker that recorded it.
std::atomic<bool> displayHistory{false};
constexpr std::array<float, 4> displayScale{1.f, 1.f, 1.f, 1.f};

bool IsScaledScene(const float *scale)
{
    return superResolution && fullResolutionPost && sceneSampling.scale() < 1.f &&
           std::abs(scale[0] - sceneSampling.scale()) < 0.0001f &&
           std::abs(scale[1] - sceneSampling.scale()) < 0.0001f;
}

void SetHistoryScale(void *renderer, const void *uniform, const float *native)
{
    // Only the previous color occupies the full texture. The current view
    // (including depth, motion and projection) still uses the render extent.
    const bool resolved = IsScaledScene(native) && displayHistory.load();
    setRenderUniform(renderer, uniform, resolved ? displayScale.data() : native);
}

void BeginQualityPost(unsigned char *pass, const void *view)
{
    postScale.pass = pass;
    encodeTemporal(pass, view);
}

// Target size and texture coordinates are independent. Between the temporal
// draw and the HDR color chain the engine still projects geometry against
// render-resolution scene depth. Keep those source UVs in render space even
// when the target is already display-sized. Switch the cached source scale
// only when the engine starts consuming the resolved HDR image.
using EncodeColorChain = void (*)(unsigned char *, bool);
EncodeColorChain encodeColorChain = nullptr;

void SelectColorSource(unsigned char *pass, bool compute)
{
    if (postScale.pass != pass || !postScale.scheduled) return;
    const auto *scale = postScale.expanded ? postScale.passScale.data() :
        reinterpret_cast<const float *>(pass + 0x1c0);
    if (!IsScaledScene(scale)) return;
    auto *context = *reinterpret_cast<void ***>(pass);
    if (compute) context = *reinterpret_cast<void ***>(timingImageBase + 0x6fd3388);
    const auto *uniform = *reinterpret_cast<const void **>(pass + 0x1b8);
    if (!context || !*context || !uniform) return;
    postScale.uniformRenderer = *context;
    postScale.uniform = uniform;
    postScale.savedUniform = {scale[0], scale[1], 1.f / scale[0], 1.f / scale[1]};
    setRenderUniform(postScale.uniformRenderer, uniform, displayScale.data());
}

void BeginColorChain(unsigned char *pass, bool compute)
{
    // This engine setter can flush a draw, so invoke it outside Vulkan hooks.
    SelectColorSource(pass, compute);
    encodeColorChain(pass, compute);
}

void ExpandQualityPostprocess()
{
    if (!fullResolutionPost || !postScale.pass || !postScale.scheduled || postScale.expanded)
        return;
    constexpr std::array<float, 2> fullScale{1.0f, 1.0f};
    auto *scales = reinterpret_cast<float *>(timingImageBase + 0x6729780);
    auto *projectionScale = reinterpret_cast<float *>(timingImageBase + 0x384bd10);
    std::memcpy(postScale.passScale.data(), postScale.pass + 0x1c0, sizeof(fullScale));
    std::memcpy(postScale.globalScale.data(), scales, sizeof(fullScale));
    std::memcpy(postScale.projectionScale.data(), projectionScale, sizeof(postScale.projectionScale));
    if (!IsScaledScene(postScale.passScale.data()))
        return;
    std::memcpy(postScale.pass + 0x1c0, fullScale.data(), sizeof(fullScale));
    std::memcpy(scales, fullScale.data(), sizeof(fullScale));
    // The direct compute route reads the second pair of viewport scales.
    std::memcpy(projectionScale, displayScale.data(), sizeof(displayScale));
    postScale.expanded = true;
    displayHistory.store(true);
    static std::atomic<unsigned> expanded{0};
    if (expanded.fetch_add(1, std::memory_order_relaxed) < 5)
        Log("Post-processing switched to the full DLSS output extent\n");
}

void FinishQualityPost(void *renderer, void *target, uint32_t mip, uint32_t layer)
{
    selectPostTarget(renderer, target, mip, layer);
    if (postScale.uniformRenderer)
        setRenderUniform(postScale.uniformRenderer, postScale.uniform, postScale.savedUniform.data());
    if (postScale.pass && !postScale.expanded)
        displayHistory.store(false);
    if (postScale.expanded)
    {
        auto *scales = reinterpret_cast<float *>(timingImageBase + 0x6729780);
        auto *projectionScale = reinterpret_cast<float *>(timingImageBase + 0x384bd10);
        std::memcpy(scales, postScale.globalScale.data(), sizeof(postScale.globalScale));
        std::memcpy(projectionScale, postScale.projectionScale.data(), sizeof(postScale.projectionScale));
        std::memcpy(postScale.pass + 0x1c0, postScale.passScale.data(), sizeof(postScale.passScale));
    }
    postScale = {};
}

VkExtent2D ResolveInputExtent(const CommandState &state)
{
    if (!qualityProbe)
        return state.extent;
    const VkExtent2D input{sceneSampling.render(state.extent.width),sceneSampling.render(state.extent.height)};
    const auto &scissor = state.scissor;
    if (scissor.offset.x || scissor.offset.y || !input.width || !input.height ||
        scissor.extent.width < input.width || scissor.extent.width > input.width + 1 ||
        scissor.extent.height < input.height || scissor.extent.height > input.height + 1)
        return {};
    return input;
}

uint32_t Fingerprint(const void *code, size_t size)
{
    const auto *bytes = static_cast<const unsigned char *>(code);
    uint32_t hash = 2166136261u;
    for (size_t index = 0; index < size; ++index)
        hash = (hash ^ bytes[index]) * 16777619u;
    return hash;
}

template <typename Procedure>
Procedure NgxProc(const char *name)
{
    return reinterpret_cast<Procedure>(GetProcAddress(ngxModule, name));
}

NVSDK_NGX_FeatureDiscoveryInfo FeatureDiscovery()
{
    NVSDK_NGX_FeatureDiscoveryInfo discovery{};
    discovery.SDKVersion = NVSDK_NGX_Version_API;
    discovery.FeatureID = NVSDK_NGX_Feature_SuperSampling;
    discovery.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    discovery.Identifier.v.ProjectDesc = {projectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, engineVersion};
    discovery.ApplicationDataPath = ngxPath;
#ifdef DOOM_DROPIN
    discovery.FeatureInfo=&packageFeatures;
#endif
    return discovery;
}

template <typename CreateInfo>
std::vector<const char *> MergeExtensions(const CreateInfo &info,
    uint32_t extraCount, const VkExtensionProperties *extra)
{
    std::vector<const char *> names;
    names.reserve(info.enabledExtensionCount + extraCount);
    for (uint32_t i = 0; i < info.enabledExtensionCount; ++i)
        names.push_back(info.ppEnabledExtensionNames[i]);
    for (uint32_t i = 0; i < extraCount; ++i)
    {
        const char *extension = extra[i].extensionName;
        bool present = false;
        for (auto *name : names)
            present |= std::strcmp(name, extension) == 0;
        if (!present)
            names.push_back(extension);
    }
    return names;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkInstance *result)
{
    PFN_vkCreateInstance create = createInstance;
    if (probeStreamline)
    {
#ifdef DOOM_DROPIN
        PrepareMfgProvider();
#endif
        streamline.Initialize();
        if (const auto proxy = streamline.InstanceCreator())
            create = proxy;
    }
    wchar_t driver[MAX_PATH] = {};
#ifdef DOOM_DROPIN
    const DWORD pathLength = GetDriverPath(driver);
#else
    const DWORD pathLength = GetEnvironmentVariableW(L"DOOM_PROBE_NGX_DRIVER", driver, MAX_PATH);
#endif
    if (pathLength > 0 && pathLength < MAX_PATH)
        ngxModule = LoadLibraryExW(driver, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);

    VkResult status = VK_ERROR_INITIALIZATION_FAILED;
    if (ngxModule)
    {
        const auto query = NgxProc<decltype(&NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements)>(
            "NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements");
        auto discovery = FeatureDiscovery();
        uint32_t count = 0;
        VkExtensionProperties *extensions = nullptr;
        auto outcome = query ? query(&discovery, &count, &extensions) : NVSDK_NGX_Result_Fail;
        Log("Vulkan NGX instance extension query: 0x%X\n", outcome);
        if (NVSDK_NGX_FAILED(outcome))
        {
            count = static_cast<uint32_t>(std::size(defaultInstanceExtensions));
            extensions = defaultInstanceExtensions;
        }
        {
            auto merged = MergeExtensions(*info, count, extensions);
            auto revised = *info;
            revised.enabledExtensionCount = static_cast<uint32_t>(merged.size());
            revised.ppEnabledExtensionNames = merged.data();
            VkApplicationInfo application = info->pApplicationInfo ? *info->pApplicationInfo :
                VkApplicationInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
            const auto minimum = create == createInstance ? VK_API_VERSION_1_1 : VK_API_VERSION_1_3;
            if (application.apiVersion < minimum)
                application.apiVersion = minimum;
            revised.pApplicationInfo = &application;
            Log("Vulkan NGX: requested %u instance extensions, game API %u.%u\n", count,
                VK_API_VERSION_MAJOR(info->pApplicationInfo->apiVersion), VK_API_VERSION_MINOR(info->pApplicationInfo->apiVersion));
            status = create(&revised, allocator, result);
        }
    }

    if (status != VK_SUCCESS)
    {
        ngxModule = nullptr;
        if (create != createInstance)
        {
            VkApplicationInfo application = info->pApplicationInfo ? *info->pApplicationInfo :
                VkApplicationInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
            application.apiVersion = std::max(application.apiVersion, VK_API_VERSION_1_3);
            auto revised = *info;
            revised.pApplicationInfo = &application;
            status = create(&revised, allocator, result);
        }
        if (status != VK_SUCCESS)
        {
            streamline.Shutdown();
            create = createInstance;
            status = create(info, allocator, result);
        }
    }
    if (status == VK_SUCCESS)
    {
        gameInstance = *result;
        streamline.instanceCreated = create != createInstance;
        if (streamline.instanceCreated)
            Log("Streamline Vulkan instance ready\n");
    }
    return status;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkDevice *result)
{
    const auto proxy = streamline.DeviceCreator(gameInstance);
#ifdef DOOM_DROPIN
    const auto selected=*reinterpret_cast<const int*>(timingImageBase+0x6fd3218);
    Log("DOOM r_enableAsyncCompute=%d, dedicated compute queue family=%d (-1 = unavailable or disabled)\n",
        *reinterpret_cast<const int*>(timingImageBase+0x6fd58d0),selected);
    for(unsigned i=0;i<info->queueCreateInfoCount;i++)
        Log("Game family %u count %u\n",info->pQueueCreateInfos[i].queueFamilyIndex,info->pQueueCreateInfos[i].queueCount);
#endif
    auto create = proxy ? proxy : createDevice;
    if (!ngxModule || !gameInstance)
    {
        const auto status = create(physical, info, allocator, result);
        if (status == VK_SUCCESS && proxy)
            streamline.DeviceReady(*result, physical);
        return status;
    }
    using Init = NVSDK_NGX_Result (*)(const char *, NVSDK_NGX_EngineType, const char *, const wchar_t *,
        VkInstance, VkPhysicalDevice, VkDevice, PFN_vkGetInstanceProcAddr, PFN_vkGetDeviceProcAddr,
        NVSDK_NGX_Version, const NVSDK_NGX_FeatureCommonInfo *);

    const auto query = NgxProc<decltype(&NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements)>(
        "NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements");
    auto discovery = FeatureDiscovery();
    uint32_t count = 0;
    VkExtensionProperties *extensions = nullptr;
    auto outcome = query ? query(gameInstance, physical, &discovery, &count, &extensions) : NVSDK_NGX_Result_Fail;
    Log("Vulkan NGX device extension query: 0x%X\n", outcome);
    if (NVSDK_NGX_FAILED(outcome))
    {
        count = static_cast<uint32_t>(std::size(defaultDeviceExtensions));
        extensions = defaultDeviceExtensions;
    }

    auto merged = MergeExtensions(*info, count, extensions);
    auto revised = *info;
    revised.enabledExtensionCount = static_cast<uint32_t>(merged.size());
    revised.ppEnabledExtensionNames = merged.data();
    VkPhysicalDeviceBufferDeviceAddressFeatures address{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    address.bufferDeviceAddress = VK_TRUE;
    address.pNext = const_cast<void *>(info->pNext);
    if (!proxy)
        revised.pNext = &address;
    canBlitHdr=false;
    VkPhysicalDeviceFeatures features{};
    if (info->pEnabledFeatures)
        features = *info->pEnabledFeatures;
    const auto getFeatures = VulkanProc<PFN_vkGetPhysicalDeviceFeatures>("vkGetPhysicalDeviceFeatures");
    if (getFeatures)
    {
        VkPhysicalDeviceFeatures supported{};
        getFeatures(physical, &supported);
        evaluateExperiment = supported.shaderStorageImageExtendedFormats && !info->pNext;
        if (evaluateExperiment)
        {
            features.shaderStorageImageExtendedFormats = VK_TRUE;
            if(superResolution && supported.independentBlend){
                VkFormatProperties fmt{};
                VulkanProc<PFN_vkGetPhysicalDeviceFormatProperties>("vkGetPhysicalDeviceFormatProperties")(
                    physical,VK_FORMAT_B10G11R11_UFLOAT_PACK32,&fmt);
                constexpr auto both=VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT;
                if((fmt.optimalTilingFeatures&both)==both){
                    features.independentBlend=VK_TRUE;
                    canBlitHdr=true;
                }
            }
#ifdef DOOM_DROPIN
            if(prepareFgCompositor && supported.fragmentStoresAndAtomics)
                features.fragmentStoresAndAtomics=VK_TRUE;
#endif
            revised.pEnabledFeatures = &features;
        }
    }
    Log("Vulkan NGX: requested %u device extensions\n", count);
    for (uint32_t i = 0; i < count; ++i)
        Log("  %s\n", extensions[i].extensionName);
    const VkResult status = create(physical, &revised, allocator, result);
    if (status != VK_SUCCESS)
    {
        Log("Vulkan NGX: extended device create failed (%d), starting the regular device\n", status);
        const auto fallback = create(physical, info, allocator, result);
        if (fallback == VK_SUCCESS && proxy)
            streamline.DeviceReady(*result, physical);
        return fallback;
    }
    if (proxy)
        streamline.DeviceReady(*result, physical);

    const auto init = NgxProc<Init>("NVSDK_NGX_VULKAN_Init_ProjectID_Ext");
    if (init)
    {
        const HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll");
        const auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(vulkan, "vkGetInstanceProcAddr"));
        const auto gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(GetProcAddress(vulkan, "vkGetDeviceProcAddr"));
        CreateDirectoryW(ngxPath, nullptr);
        wchar_t absoluteNgxPath[MAX_PATH] = {};
        GetFullPathNameW(ngxPath, MAX_PATH, absoluteNgxPath, nullptr);
        NVSDK_NGX_FeatureCommonInfo common{};
#ifdef DOOM_DROPIN
        common.PathListInfo=packageFeatures.PathListInfo;
#endif
        common.LoggingInfo = {NgxLog, verboseProbe ? NVSDK_NGX_LOGGING_LEVEL_VERBOSE : NVSDK_NGX_LOGGING_LEVEL_ON, true};
        const auto code = init(projectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, engineVersion, absoluteNgxPath,
            gameInstance, physical, *result, gipa, gdpa, NVSDK_NGX_Version_API, &common);
        Log("Vulkan NGX initialize on DOOM game device: 0x%X\n", code);
        if (NVSDK_NGX_SUCCEED(code))
        {
            ngxDevice = *result;
            pushDisplayDescriptors=DeviceProcedure(ngxDevice,"vkCmdPushDescriptorSetKHR",PFN_vkCmdPushDescriptorSetKHR{});
            ngxPhysicalDevice = physical;
            fgImageFamilies.clear();
            if(directFgDisplay){
                uint32_t n=0;
                auto queryFamilies=VulkanProc<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties");
                queryFamilies(physical,&n,nullptr);
                std::vector<VkQueueFamilyProperties> props(n);
                queryFamilies(physical,&n,props.data());
                for(uint32_t i=0;i<n;++i)
                    if(props[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT))
                        fgImageFamilies.push_back(i);
            }
            if (profileGpu)
                StartGpuPassProfile(physical, ngxDevice, *info);
            const auto capability = NgxProc<decltype(&NVSDK_NGX_VULKAN_GetCapabilityParameters)>(
                "NVSDK_NGX_VULKAN_GetCapabilityParameters");
            auto *parameters = static_cast<NVSDK_NGX_Parameter *>(nullptr);
            if (capability && NVSDK_NGX_SUCCEED(capability(&parameters)) && parameters)
            {
                int supported = 0;
                const auto supportedCode = GetNgxInteger(parameters, NVSDK_NGX_Parameter_SuperSampling_Available, &supported);
                Log("Vulkan NGX DLSS capability: 0x%X, available %d\n", supportedCode, supported);
                const auto releaseParameters = NgxProc<decltype(&NVSDK_NGX_VULKAN_DestroyParameters)>(
                    "NVSDK_NGX_VULKAN_DestroyParameters");
                if (releaseParameters)
                    releaseParameters(parameters);
            }
        }
    }
    return status;
}

void ReleaseNgxResolve(VkDevice device)
{
    displayHistory.store(false);
    ReleaseResolveResources(device);
    if (nativeDlaa)
    {
        const auto release = NgxProc<decltype(&NVSDK_NGX_VULKAN_ReleaseFeature)>("NVSDK_NGX_VULKAN_ReleaseFeature");
        if (release)
            release(nativeDlaa);
        nativeDlaa = nullptr;
    }
    if (resolveParameters)
    {
        const auto releaseParameters = NgxProc<decltype(&NVSDK_NGX_VULKAN_DestroyParameters)>(
            "NVSDK_NGX_VULKAN_DestroyParameters");
        if (releaseParameters)
            releaseParameters(resolveParameters);
        resolveParameters = nullptr;
    }
    activeResolveInput = {};
    activeResolveOutput = {};
    retryResolveAfter = {};
    ResetFrameGenerationTracking();
}

void RebuildResolve(VkDevice device, const char *cause)
{
    if (!device || device != ngxDevice || !evaluateExperiment)
        return;
    const auto idle = DeviceProcedure(device, "vkDeviceWaitIdle", VulkanProc<PFN_vkDeviceWaitIdle>("vkDeviceWaitIdle"));
    if (!idle || idle(device) != VK_SUCCESS)
    {
        rebuildResolveAtPresent.store(true, std::memory_order_relaxed);
        return;
    }
    const std::lock_guard lock(stateMutex);
    if (nativeDlaa || resolveParameters || resources.attempted || tryTwoTimesFrameGeneration)
    {
        ReleaseNgxResolve(device);
        Log("Native resolve retired after %s. The next scene pass will rebuild it.\n", cause);
    }
    rebuildResolveAtPresent.store(false, std::memory_order_relaxed);
}

void OnResolveSwapchainCreated(VkDevice device, VkExtent2D extent)
{
    if (device != ngxDevice || !evaluateExperiment)
        return;
    RebuildResolve(device, "swapchain recreation");
    Log("Native resolve target swapchain: %u x %u\n", extent.width, extent.height);
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks *allocator)
{
    if (device == ngxDevice)
    {
        const HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll");
        const auto idle = DeviceProcedure(device, "vkDeviceWaitIdle",
            reinterpret_cast<PFN_vkDeviceWaitIdle>(GetProcAddress(vulkan, "vkDeviceWaitIdle")));
        if (idle)
            idle(device);
        // SL and the native SR integration share this NGX device. Release
        // the FG feature before the native NGX device shutdown.
        if(streamline.deviceCreated && streamline.setFrameGenerationOptions){
            const sl::ViewportHandle viewport{0};
            PauseGenerationForSwapchain();
            if(!generationActive){
                if(auto release=streamline.Export<PFun_slFreeResources *>("slFreeResources"))
                    Log("FG feature release on idle device: %u\n",unsigned(release(sl::kFeatureDLSS_G,viewport)));
            }
        }
        for (const auto &item : fgDisplayPipelines)
            ReleaseFgDisplayPipeline(device, item.second);
        fgDisplayPipelines.clear();
        fgGameLayouts.clear();
        if (fgDisplayOutputLayout)
        {
            VulkanProc<PFN_vkDestroyDescriptorSetLayout>("vkDestroyDescriptorSetLayout")(device, fgDisplayOutputLayout, nullptr);
            fgDisplayOutputLayout = VK_NULL_HANDLE;
        }
        if (gpuProfile.pool)
        {
            VulkanProc<PFN_vkDestroyQueryPool>("vkDestroyQueryPool")(device, gpuProfile.pool, nullptr);
            gpuProfile = {};
        }
        ReleaseNgxResolve(device);
        {
            const std::lock_guard lock(stateMutex);
            gameSets.clear();
            descriptorSets.clear();
            gameCommands.clear();
            commands.clear();
            finalColorLayout.clear();
        }
        // The SDK wrapper forwards an extra out-parameter to this driver export.
        using DriverShutdown = NVSDK_NGX_Result (NVSDK_CONV *)(VkDevice, unsigned int *);
        const auto shutdown = NgxProc<DriverShutdown>("NVSDK_NGX_VULKAN_Shutdown1");
        if (shutdown)
        {
            unsigned int remainingDevices = 0;
            shutdown(device, &remainingDevices);
        }
        pushDisplayDescriptors=nullptr;
        canBlitHdr=false;
        ngxDevice = VK_NULL_HANDLE;
        ForgetPresentQueue();
        generationActive=false;
        pacingFactor.store(1);
    }
    if (streamline.deviceCreated)
    {
        const auto destroy = streamline.Export<PFN_vkDestroyDevice>("vkDestroyDevice");
        streamline.Shutdown();
        destroy(device, allocator);
        streamline.deviceCreated = false;
        streamline.present = nullptr;
    }
    else
        destroyDevice(device, allocator);
}

void CreateNativeDlaaOnResolve(VkCommandBuffer command, VkExtent2D input, VkExtent2D output)
{
    if (!ngxDevice)
        return;
    if (nativeDlaa)
    {
        if (activeResolveInput.width != input.width || activeResolveInput.height != input.height ||
            activeResolveOutput.width != output.width || activeResolveOutput.height != output.height)
            rebuildResolveAtPresent.store(true, std::memory_order_relaxed);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (now < retryResolveAfter || rebuildResolveAtPresent.load(std::memory_order_relaxed))
        return;
    retryResolveAfter = now + std::chrono::milliseconds(250);
    const auto allocate = NgxProc<decltype(&NVSDK_NGX_VULKAN_AllocateParameters)>(
        "NVSDK_NGX_VULKAN_AllocateParameters");
    const auto create = NgxProc<decltype(&NVSDK_NGX_VULKAN_CreateFeature1)>("NVSDK_NGX_VULKAN_CreateFeature1");
    if (!allocate || !create || (!resolveParameters && NVSDK_NGX_FAILED(allocate(&resolveParameters))) || !resolveParameters)
        return;

    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Width, input.width);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_Height, input.height);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_OutWidth, output.width);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_OutHeight, output.height);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_PerfQualityValue,
        static_cast<int>(mode->quality));
    if (qualityPreset!=NVSDK_NGX_DLSS_Hint_Render_Preset_Default)
        SetNgxParameter(resolveParameters, mode->hint,
            static_cast<unsigned>(qualityPreset));
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_CreationNodeMask, 1u);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_VisibilityNodeMask, 1u);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Enable_Output_Subrects, 0);
    SetNgxParameter(resolveParameters, NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags,
        int(NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
            NVSDK_NGX_DLSS_Feature_Flags_AutoExposure));
    const auto status = create(ngxDevice, command, NVSDK_NGX_Feature_SuperSampling, resolveParameters, &nativeDlaa);
    if (NVSDK_NGX_SUCCEED(status) && nativeDlaa)
    {
        activeResolveInput = input;
        activeResolveOutput = output;
        ++resolveGeneration;
    }
    Log("Vulkan NGX %s create on DOOM scene command buffer: 0x%X at %u x %u to %u x %u, generation %u\n",
        mode->label, status, input.width, input.height, output.width, output.height, resolveGeneration);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateShaderModule(VkDevice device, const VkShaderModuleCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkShaderModule *result)
{
    const VkResult status = createShaderModule(device, info, allocator, result);
    const bool trace=traceResolutionScale || probeFrameGenerationInputs;
    if(status==VK_SUCCESS && (trace || info->codeSize==33792)){
        const auto id=Fingerprint(info->pCode,info->codeSize);
        const std::lock_guard lock(stateMutex);
        if(trace) tracedShaders[*result]=id;
        if(info->codeSize==33792 && id==0x43279944) taaShaders[*result]=id;
    }
    return status;
}

VKAPI_ATTR void VKAPI_CALL DestroyShaderModule(VkDevice device, VkShaderModule module,
    const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        taaShaders.erase(module);
        projectionShaders.erase(module);
        tracedShaders.erase(module);
    }
    destroyShaderModule(device, module, allocator);
}

VKAPI_ATTR void VKAPI_CALL DestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks *allocator)
{
    VkPipeline alternate = VK_NULL_HANDLE, metadata{};
    {
        const std::lock_guard lock(stateMutex);
        if(auto m=metadataPipelines.extract(pipeline);!m.empty())metadata=m.mapped();
        taaPipelines.erase(pipeline);
        projectionPipelines.erase(pipeline);
        tracedPipelines.erase(pipeline);
        const auto display = fgDisplayPipelines.find(pipeline);
        if (display != fgDisplayPipelines.end())
        {
            ReleaseFgDisplayPipeline(device, display->second);
            fgDisplayPipelines.erase(display);
        }
        const auto found = fastTaaPipelines.find(pipeline);
        if (found != fastTaaPipelines.end())
        {
            alternate = found->second;
            fastTaaPipelines.erase(found);
        }
        const auto quality = qualityFinalPipelines.find(pipeline);
        if (quality != qualityFinalPipelines.end())
        {
            alternate = quality->second;
            qualityFinalPipelines.erase(quality);
        }
        if (auto tile = displayTilePipelines.extract(pipeline); !tile.empty())
            alternate = tile.mapped();
        const auto compute = qualityComputeFinalPipelines.find(pipeline);
        if (compute != qualityComputeFinalPipelines.end())
        {
            alternate = compute->second;
            qualityComputeFinalPipelines.erase(compute);
        }
    }
    if (alternate)
        destroyPipeline(device, alternate, allocator);
    if(metadata)destroyPipeline(device,metadata,allocator);
    destroyPipeline(device, pipeline, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateGraphicsPipelines(VkDevice device, VkPipelineCache cache,
    uint32_t count, const VkGraphicsPipelineCreateInfo *infos, const VkAllocationCallbacks *allocator,
    VkPipeline *pipelines)
{
    const VkResult status = createGraphicsPipelines(device, cache, count, infos, allocator, pipelines);
    if (status == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        for (uint32_t index = 0; index < count; ++index)
        {
            const auto &info = infos[index];
            for (uint32_t stage = 0; stage < info.stageCount; ++stage)
            {
                if ((traceResolutionScale || probeFrameGenerationInputs) && info.pStages[stage].stage == VK_SHADER_STAGE_FRAGMENT_BIT)
                {
                    const auto current = tracedShaders.find(info.pStages[stage].module);
                    if (current != tracedShaders.end())
                        tracedPipelines[pipelines[index]] = current->second;
                }
                const auto shader = taaShaders.find(info.pStages[stage].module);
                if (shader != taaShaders.end())
                {
                    taaPipelines[pipelines[index]] = shader->second;
                    Log("TAA-size graphics pipeline: FNV-1a %08X\n", shader->second);
                }
                const auto traced = tracedPipelines.find(pipelines[index]);
                const bool bypass = superResolution && replaceResolve && shader != taaShaders.end() && shader->second == 0x43279944;
                const bool final = fullResolutionPost && traced != tracedPipelines.end() && traced->second == 0xE6D172D9;
                if (bypass || final)
                {
                    if (evaluateExperiment && info.pStages[stage].stage == VK_SHADER_STAGE_FRAGMENT_BIT && info.stageCount <= 8)
                    {
                        std::array<uint32_t, 8192> code{};
                        if (auto bytes=ReadShader(final?104:101,final ? L"doom-quality-final.spv" : L"doom-dlaa-color-and-velocity.spv",code))
                        {
                            VkShaderModule module{};
                            const VkShaderModuleCreateInfo shaderInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                nullptr, 0, bytes, code.data()};
                            if (bytes >= 20 && code[0] == 0x07230203 &&
                                createShaderModule(device, &shaderInfo, nullptr, &module) == VK_SUCCESS)
                            {
                                std::array<VkPipelineShaderStageCreateInfo, 8> stages{};
                                std::copy_n(info.pStages, info.stageCount, stages.data());
                                stages[stage].module = module;
                                stages[stage].pName = "main";
                                stages[stage].pSpecializationInfo = nullptr;
                                auto revised = info;
                                revised.pStages = stages.data();
                                revised.flags &= ~VK_PIPELINE_CREATE_DERIVATIVE_BIT;
                                revised.basePipelineHandle = VK_NULL_HANDLE;
                                revised.basePipelineIndex = -1;
                                VkPipeline alternate{};
                                if (createGraphicsPipelines(device, cache, 1, &revised, allocator, &alternate) == VK_SUCCESS)
                                {
                                    auto &replacements = final ? qualityFinalPipelines : fastTaaPipelines;
                                    replacements[pipelines[index]] = alternate;
                                    if(bypass && canBlitHdr && info.pColorBlendState &&
                                       info.pColorBlendState->attachmentCount==2 && info.pColorBlendState->pAttachments) {
                                        auto blend=*info.pColorBlendState;
                                        VkPipelineColorBlendAttachmentState colors[]={blend.pAttachments[0],blend.pAttachments[1]};
                                        colors[0].colorWriteMask=0;
                                        blend.pAttachments=colors;
                                        revised.pColorBlendState=&blend;
                                        VkPipeline metadata{};
                                        if(createGraphicsPipelines(device,cache,1,&revised,allocator,&metadata)==VK_SUCCESS)
                                            metadataPipelines[pipelines[index]]=metadata;
                                        revised.pColorBlendState=info.pColorBlendState;
                                    }
#ifdef DOOM_DROPIN
                                    if(final && prepareFgCompositor)
                                        CreateFgDisplayPipeline(device,cache,pipelines[index],revised);
#endif
                                    Log("%s pipeline created\n", final ? "Quality final output" : "Color resolve bypass");
                                }
                                VulkanProc<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(device, module, nullptr);
                            }
                        }
                    }
                }
                const auto projection = projectionShaders.find(info.pStages[stage].module);
                if (projection != projectionShaders.end() && info.pStages[stage].stage == VK_SHADER_STAGE_VERTEX_BIT)
                    projectionPipelines[pipelines[index]] = projection->second;
            }
        }
    }
    return status;
}

VKAPI_ATTR VkResult VKAPI_CALL BindBufferMemory(VkDevice device, VkBuffer buffer, VkDeviceMemory memory, VkDeviceSize offset)
{
    const VkResult status = bindBufferMemory(device, buffer, memory, offset);
    if (status == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        buffers[buffer] = {memory, offset};
    }
    return status;
}

VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice device, VkBuffer buffer, const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        buffers.erase(buffer);
    }
    destroyBuffer(device, buffer, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL MapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
    VkDeviceSize size, VkMemoryMapFlags flags, void **destination)
{
    const VkResult status = mapMemory(device, memory, offset, size, flags, destination);
    if (status == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        mappings[memory] = {static_cast<const unsigned char *>(*destination), offset, size};
    }
    return status;
}

VKAPI_ATTR void VKAPI_CALL UnmapMemory(VkDevice device, VkDeviceMemory memory)
{
    {
        const std::lock_guard lock(stateMutex);
        mappings.erase(memory);
    }
    unmapMemory(device, memory);
}

const unsigned char *MappedUniform(const CommandState &state, const DescriptorData &set, size_t byteCount,
    uint32_t binding = 0, bool compute = false)
{
    if (binding >= set.uniforms.size()) return nullptr;
    const auto &uniform = set.uniforms[binding];
    if (uniform.range < byteCount) return nullptr;
    const auto buffer = buffers.find(uniform.buffer);
    if (buffer == buffers.end())
        return nullptr;
    const auto mapped = mappings.find(buffer->second.memory);
    if (mapped == mappings.end())
        return nullptr;
    if (buffer->second.offset > VK_WHOLE_SIZE - uniform.offset) return nullptr;
    VkDeviceSize offset = buffer->second.offset + uniform.offset;
    const uint32_t dynamicIndex = binding && set.dynamic[0] ? 1 : 0;
    const auto &offsets = compute ? state.computeDynamicOffsets : state.dynamicOffsets;
    const auto offsetCount = compute ? state.computeDynamicOffsetCount : state.dynamicOffsetCount;
    if (set.dynamic[binding])
    {
        if (dynamicIndex >= offsetCount || offset > VK_WHOLE_SIZE - offsets[dynamicIndex])
            return nullptr;
        offset += offsets[dynamicIndex];
    }
    if (offset < mapped->second.offset)
        return nullptr;
    offset -= mapped->second.offset;
    if (mapped->second.length != VK_WHOLE_SIZE &&
        (mapped->second.length < byteCount || offset > mapped->second.length - byteCount))
        return nullptr;
    return mapped->second.data + offset;
}

void SelectSceneProjection(CommandState &state)
{
    const auto *view = temporalView;
    temporalView = nullptr;
    if (!view || !state.extent.width || !state.extent.height)
        return;
    alignas(16) std::array<float, 16> raster{}, stable{};
    buildProjection(view, raster.data(), state.extent.width, state.extent.height, false);
    buildProjection(view, stable.data(), 0, 0, false);
    if (std::abs(raster[14]) < 0.01f || std::abs(stable[14]) < 0.01f)
        return;
    const float x = raster[2] / raster[14] - stable[2] / stable[14];
    const float y = stable[6] / stable[14] - raster[6] / raster[14];
    if (!(std::abs(x) < 0.01f && std::abs(y) < 0.01f))
        return;
    state.jitterNdcX = x;
    state.jitterNdcY = y;
    state.jitterCaptured = true;
    state.resetHistory = *reinterpret_cast<const unsigned char *>(timingImageBase + 0x384a800) != 0;
    if (probeFrameGenerationInputs)
        state.stableProjection = stable;
    static unsigned matched = 0;
    if (matched < 16)
    {
        const auto &sample = engineProjections[projectionIndex % engineProjections.size()];
        Log("TAA view jitter %u: phase %u, %.5f %.5f px; raster %.5f %.5f px\n", ++matched, view[0x832],
            x * state.extent.width * 0.5f, y * state.extent.height * 0.5f,
            sample.x * state.extent.width * 0.5f, sample.y * state.extent.height * 0.5f);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL CreateComputePipelines(VkDevice device, VkPipelineCache cache,
    uint32_t count, const VkComputePipelineCreateInfo *infos, const VkAllocationCallbacks *allocator,
    VkPipeline *pipelines)
{
    const VkResult status = createComputePipelines(device, cache, count, infos, allocator, pipelines);
    if (status == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        for (uint32_t index = 0; index < count; ++index)
        {
            if (traceResolutionScale || probeFrameGenerationInputs)
            {
                const auto traced = tracedShaders.find(infos[index].stage.module);
                if (traced != tracedShaders.end())
                {
                    tracedPipelines[pipelines[index]] = traced->second;
                    // The native velocity producer uses physical 64-pixel tiles.
                    // Only replace it when SR changes the grid used by post.
                    const bool tile = superResolution && traced->second == 0x813FC860;
                    const bool temporal = superResolution && traced->second == 0x10291CB9;
                    if (fullResolutionPost && (temporal || tile || traced->second == 0xFAE6E6FD))
                    {
#ifdef DOOM_DROPIN
                        if (!tile && !temporal) Log("Found DOOM compute compositor\n");
#endif
                        std::array<uint32_t, 8192> code{};
                        if (auto bytes=ReadShader(temporal ? 108 : tile ? 107 : 103, temporal ? L"temporal.comp.spv" : tile ? L"display-tiles.spv" : L"doom-quality-final.comp.spv",code))
                        {
                            const VkShaderModuleCreateInfo shaderInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                nullptr, 0, bytes, code.data()};
                            VkShaderModule module{};
                            if (bytes >= 20 && code[0] == 0x07230203 &&
                                createShaderModule(device, &shaderInfo, nullptr, &module) == VK_SUCCESS)
                            {
                                auto revised = infos[index];
                                revised.stage.module = module;
                                revised.stage.pName = "main";
                                revised.stage.pSpecializationInfo = nullptr;
                                revised.flags &= ~VK_PIPELINE_CREATE_DERIVATIVE_BIT;
                                revised.basePipelineHandle = VK_NULL_HANDLE;
                                revised.basePipelineIndex = -1;
                                VkPipeline replacement{};
                                if (createComputePipelines(device, cache, 1, &revised, allocator, &replacement) == VK_SUCCESS)
                                {
                                    if (temporal) {
                                        fastTaaPipelines[pipelines[index]]=replacement;
                                        Log("Compute temporal replacement created\n");
                                    } else if (tile) {
                                        displayTilePipelines[pipelines[index]] = replacement;
                                        Log("Display velocity grid created\n");
                                    } else {
                                        qualityComputeFinalPipelines[pipelines[index]] = replacement;
                                        Log("Quality compute final output pipeline created\n");
                                        if (prepareFgCompositor)
                                            CreateFgDisplayPipeline(device, cache, pipelines[index], infos[index]);
                                    }
                                }
                                VulkanProc<PFN_vkDestroyShaderModule>("vkDestroyShaderModule")(device, module, nullptr);
                            }
                        }
                    }
                }
            }
            const auto shader = taaShaders.find(infos[index].stage.module);
            if (shader != taaShaders.end())
            {
                taaPipelines[pipelines[index]] = shader->second;
                Log("TAA-size compute pipeline: FNV-1a %08X\n", shader->second);
            }
        }
    }
    return status;
}

VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer buffer, const VkCommandBufferBeginInfo *info)
{
    const VkResult status = beginCommandBuffer(buffer, info);
    if (status == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        ForgetCommand(buffer);
        commands.erase(buffer);
    }
    return status;
}

VKAPI_ATTR void VKAPI_CALL BindPipeline(VkCommandBuffer buffer, VkPipelineBindPoint point, VkPipeline pipeline)
{
    bindPipeline(buffer, point, pipeline);
    const std::lock_guard lock(stateMutex);
    if (point == VK_PIPELINE_BIND_POINT_COMPUTE)
        commands[buffer].compute = pipeline;
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS)
        commands[buffer].graphics = pipeline;
}

VKAPI_ATTR void VKAPI_CALL BindDescriptorSets(VkCommandBuffer buffer, VkPipelineBindPoint point,
    VkPipelineLayout layout, uint32_t first, uint32_t count, const VkDescriptorSet *sets,
    uint32_t offsetCount, const uint32_t *offsets)
{
    bindDescriptorSets(buffer, point, layout, first, count, sets, offsetCount, offsets);
    if (first == 0 && count > 0)
    {
        const std::lock_guard lock(stateMutex);
        if (point == VK_PIPELINE_BIND_POINT_COMPUTE || point == VK_PIPELINE_BIND_POINT_GRAPHICS)
        {
            auto &state = commands[buffer];
            const bool compute = point == VK_PIPELINE_BIND_POINT_COMPUTE;
            if (compute) {
                state.firstComputeSet = sets[0];
                state.computeSetLayout = layout;
            }
            else
                state.firstGraphicsSet = sets[0];
            auto &recorded = compute ? state.computeDynamicOffsets : state.dynamicOffsets;
            auto &recordedCount = compute ? state.computeDynamicOffsetCount : state.dynamicOffsetCount;
            recordedCount = std::min(offsetCount, static_cast<uint32_t>(recorded.size()));
            for (uint32_t index = 0; index < recordedCount; ++index)
                recorded[index] = offsets[index];
        }
    }
}

VKAPI_ATTR void VKAPI_CALL SetViewport(VkCommandBuffer buffer, uint32_t first, uint32_t count, const VkViewport *viewports)
{
    setViewport(buffer, first, count, viewports);
    if (first == 0 && count)
    {
        const std::lock_guard lock(stateMutex);
        commands[buffer].viewport = viewports[0];
    }
}

VKAPI_ATTR void VKAPI_CALL SetScissor(VkCommandBuffer buffer, uint32_t first, uint32_t count, const VkRect2D *scissors)
{
    setScissor(buffer, first, count, scissors);
    if (first == 0 && count)
    {
        const std::lock_guard lock(stateMutex);
        commands[buffer].scissor = scissors[0];
    }
}

void LogImage(const char *label, size_t index, VkImageView handle, VkImageLayout layout)
{
    const auto view = views.find(handle);
    if (view == views.end())
        return;
    const auto image = images.find(view->second.image);
    if (image != images.end())
        Log("  %s %zu: image %p, %u x %u format %d, layout %d, usage 0x%x\n", label, index, view->second.image,
            image->second.extent.width, image->second.extent.height, view->second.format, layout, image->second.usage);
}

#include "present.hpp"
#include "composition.hpp"
VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkFramebuffer *result)
{
    const VkResult status = createFramebuffer(device, info, allocator, result);
    if (status == VK_SUCCESS && (info->attachmentCount >= 2 ||
        ((traceResolutionScale || probeFrameGenerationInputs) && info->attachmentCount == 1)))
    {
        const std::lock_guard lock(stateMutex);
        attachments[*result] = {info->pAttachments[0], info->attachmentCount >= 2 ? info->pAttachments[1] : VK_NULL_HANDLE};
    }
    return status;
}

VKAPI_ATTR void VKAPI_CALL DestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer,
    const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        attachments.erase(framebuffer);
        gpuProfile.framebuffers.erase(framebuffer);
    }
    destroyFramebuffer(device, framebuffer, allocator);
}

VKAPI_ATTR void VKAPI_CALL BeginRenderPass(VkCommandBuffer buffer, const VkRenderPassBeginInfo *info,
    VkSubpassContents contents)
{
    const std::lock_guard lock(stateMutex);
    auto &state = commands[buffer];
    BeginGpuPassProfile(buffer, *info, state);
#ifdef DOOM_DROPIN
    state.display=nullptr;
    state.compositeSequence=0;
    if(prepareFgCompositor && !fgDisplayPipelines.empty()){
        const auto fb=attachments.find(info->framebuffer);
        auto view=fb==attachments.end() ? views.end() : views.find(fb->second[0]);
        if(view!=views.end() && fgAcquiredTokens.count(view->second.image)){
            state.acquired=view->second.image;
            state.display=PrepareDisplayInputs(buffer,state.acquired,info->renderArea.extent,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        }
    }
#endif
    beginRenderPass(buffer, info, contents);
    state.framebuffer = info->framebuffer;
    state.renderPass = info->renderPass;
    state.extent = info->renderArea.extent;
    state.taaDraw = false;
    state.pendingColor = false;
    state.bypassed = false;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice device, const VkRenderPassCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkRenderPass *result)
{
    const VkResult status = createRenderPass(device, info, allocator, result);
    if (status == VK_SUCCESS && info->attachmentCount && info->subpassCount && info->pSubpasses[0].colorAttachmentCount)
    {
        const auto attachment = info->pSubpasses[0].pColorAttachments[0].attachment;
        if (attachment < info->attachmentCount)
        {
            const std::lock_guard lock(stateMutex);
            finalColorLayout[*result] = info->pAttachments[attachment].finalLayout;
        }
    }
    return status;
}


// Skip the redundant color export only on a live, matching resolve. Remember
// the source at draw time so even a failed evaluation can supply raw HDR.
bool CanDeferColor(CommandState &s)
{
    if(!nativeDlaa || resources.stopped || !resources.processed || !canBlitHdr ||
       activeResolveOutput.width!=s.extent.width || activeResolveOutput.height!=s.extent.height) return false;
    auto input=ResolveInputExtent(s);
    if(input.width!=activeResolveInput.width || input.height!=activeResolveInput.height) return false;
    const auto set=descriptorSets.find(s.firstGraphicsSet);
    const auto fb=attachments.find(s.framebuffer);
    const auto end=finalColorLayout.find(s.renderPass);
    if(set==descriptorSets.end() || fb==attachments.end() || end==finalColorLayout.end()) return false;
    const auto &source=set->second.images[4];
    auto src=views.find(source.imageView), dst=views.find(fb->second[0]);
    if(src==views.end() || dst==views.end() || src->second.image==dst->second.image) return false;
    auto valid=[&](const VkImageViewCreateInfo &v,VkImageUsageFlags usage){
        const auto image=images.find(v.image);
        const auto &r=v.subresourceRange;
        return image!=images.end() && v.format==VK_FORMAT_B10G11R11_UFLOAT_PACK32 &&
            image->second.format==v.format && image->second.samples==VK_SAMPLE_COUNT_1_BIT &&
            image->second.tiling==VK_IMAGE_TILING_OPTIMAL && (image->second.usage&usage)==usage &&
            image->second.extent.width==s.extent.width && image->second.extent.height==s.extent.height &&
            !r.baseMipLevel && !r.baseArrayLayer && r.levelCount==1 && r.layerCount==1;
    };
    if(!valid(src->second,VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
       !valid(dst->second,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;
    s.rawScene=src->second.image; s.hdrTarget=dst->second.image;
    s.rawLayout=source.imageLayout; s.hdrLayout=end->second; s.rawSize=input;
    return true;
}

void RecoverColor(VkCommandBuffer cmd,CommandState &s)
{
    constexpr auto all=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr auto rw=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    TransitionImage(cmd,s.rawScene,colorRange,s.rawLayout,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        rw,VK_ACCESS_TRANSFER_READ_BIT,all,transfer);
    TransitionImage(cmd,s.hdrTarget,colorRange,s.hdrLayout,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        rw,VK_ACCESS_TRANSFER_WRITE_BIT,all,transfer);
    VkImageBlit region{};
    region.srcSubresource=region.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    region.srcOffsets[1]={int(s.rawSize.width),int(s.rawSize.height),1};
    region.dstOffsets[1]={int(s.extent.width),int(s.extent.height),1};
    static const auto blit=VulkanProc<PFN_vkCmdBlitImage>("vkCmdBlitImage");
    blit(cmd,s.rawScene,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s.hdrTarget,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region,VK_FILTER_NEAREST);
    TransitionImage(cmd,s.rawScene,colorRange,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,s.rawLayout,
        VK_ACCESS_TRANSFER_READ_BIT,rw,transfer,all);
    TransitionImage(cmd,s.hdrTarget,colorRange,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,s.hdrLayout,
        VK_ACCESS_TRANSFER_WRITE_BIT,rw,transfer,all);
    s.pendingColor=false;
    resources.lastResolvedColor=VK_NULL_HANDLE;
    Log("SR unavailable after metadata draw. Restored raw scene color.\n");
}

VKAPI_ATTR void VKAPI_CALL DrawIndexed(VkCommandBuffer buffer, uint32_t indices, uint32_t instances,
    uint32_t firstIndex, int32_t offset, uint32_t firstInstance)
{
    VkPipeline alternate{}, original{};
    VkRect2D renderRect{}, displayRect{};
    {
        std::lock_guard lock(stateMutex);
        auto found=commands.find(buffer);
        if (found!=commands.end()) {
            auto &state=found->second;
            original=state.graphics;
            const auto id=tracedPipelines.find(original);
            const auto fragment=id==tracedPipelines.end()?0u:id->second;
#ifdef DOOM_DROPIN
            // On the graphics path, the blur passes write attachment 0.
            // Postprocess takes scene color at binding 5 and writes attachment 1.
            if(fragment){
                const bool post=fragment==0xD7F26D55;
                const bool blur=fragment==0xBC27C5B0 || fragment==0x819F2D6C || fragment==0x3C7A2AD1;
                if((post || blur) && attachments.count(state.framebuffer) && descriptorSets.count(state.firstGraphicsSet)){
                    auto dst=views.find(attachments.at(state.framebuffer)[post?1:0]);
                    auto src=ImageOf(descriptorSets.at(state.firstGraphicsSet).images[post?5:2]);
                    if(dst!=views.end())lineage.pass(src,dst->second.image);
                }
            }
#endif
            if ((fragment==0x43279944 || !fragment) && taaPipelines.count(original)) {
                if(!qualityTaaPasses) Log("Graphics TAA selected by DOOM\n");
                state.taaDraw=true;
                state.jitterCaptured=false;
                state.resetHistory=false;
                SelectSceneProjection(state);
                auto pass=fastTaaPipelines.find(original);
                if(pass!=fastTaaPipelines.end()) {
                    alternate=pass->second;
                    state.bypassed=true;
                    if (postScale.pass && state.jitterCaptured && ResolveInputExtent(state).width) {
                        postScale.scheduled = true;
                        // Preserve the original command state for NGX's input rectangle.
                        // Temporal outputs share one extent, including attachment 1.
                        if (fullResolutionPost && state.viewport.x == 0 && state.viewport.y == 0 &&
                            state.viewport.width == state.extent.width && state.viewport.height == state.extent.height) {
                            renderRect = state.scissor;
                            displayRect.extent = state.extent;
                            if(auto m=metadataPipelines.find(original); m!=metadataPipelines.end() && CanDeferColor(state)) {
                                alternate=m->second;
                                state.pendingColor=true;
                            }
                        }
                    }
                    ++replacedDraws;
                } else if(superResolution) {
                    Log("Resolve bypass unavailable. Frame excluded from SR and FG.\n");
                }
            } else if (auto pass=fragment==0xE6D172D9 ? qualityFinalPipelines.find(original) : qualityFinalPipelines.end();
                       pass!=qualityFinalPipelines.end()) {
                auto set=descriptorSets.find(state.firstGraphicsSet);
                const auto src=set!=descriptorSets.end() ? ImageOf(set->second.images[2]) : VK_NULL_HANDLE;
                if(const auto sample=lineage.find(src)){
                    alternate=pass->second;
#ifdef DOOM_DROPIN
                    if(!tryTwoTimesFrameGeneration && attachments.count(state.framebuffer)){
                        auto dst=views.find(attachments.at(state.framebuffer)[0]);
                        if(dst!=views.end())TrackReflexSubmission(buffer,dst->second.image);
                    }
                    const auto fg=fgDisplayPipelines.find(original);
                    if(state.display && sample->data.ready && fg!=fgDisplayPipelines.end() &&
                       state.extent.width==sample->data.output.width && state.extent.height==sample->data.output.height){
                        PushDisplayInputs(buffer,fg->second,*state.display,VK_PIPELINE_BIND_POINT_GRAPHICS);
                        alternate=fg->second.pipeline;
                        state.compositeSequence=sample->key.sequence;
                        state.compositeSource=src;
                        state.compositeSet=state.firstGraphicsSet;
                    }
#endif
                }
            }
        }
    }
    if (alternate)
        bindPipeline(buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, alternate);
    if (displayRect.extent.width) setScissor(buffer, 0, 1, &displayRect);
    drawIndexed(buffer, indices, instances, firstIndex, offset, firstInstance);
    if (displayRect.extent.width) setScissor(buffer, 0, 1, &renderRect);
    if (alternate)
        bindPipeline(buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, original);
}

VKAPI_ATTR void VKAPI_CALL EndRenderPass(VkCommandBuffer buffer)
{
    endRenderPass(buffer);
    const std::lock_guard lock(stateMutex);
    const auto command = commands.find(buffer);
    if (command == commands.end())
        return;
    auto &state = command->second;
#ifdef DOOM_DROPIN
    if(state.display){
        auto sample=lineage.find(state.compositeSource);
        if(sample && state.compositeSequence==sample->key.sequence && descriptorSets.count(state.compositeSet))
            TagCompositedFrame(buffer,state.acquired,*sample,descriptorSets.at(state.compositeSet),*state.display,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        else if(!state.compositeSequence)state.display->leased=false;
        state.display=nullptr;
    }
#endif
    GpuPassStamp(buffer, state.gpuSample, 1);
    struct CompleteGpuSample
    {
        VkCommandBuffer buffer;
        const CommandState &state;
        ~CompleteGpuSample()
        {
            if (!state.gpuStampsWritten)
            {
                GpuPassStamp(buffer, state.gpuSample, 2);
                GpuPassStamp(buffer, state.gpuSample, 3);
            }
        }
    } finishSample{buffer, state};
    if (!state.taaDraw)
        return;
    struct ColorGuard {
        VkCommandBuffer cmd;
        CommandState &state;
        ~ColorGuard(){if(state.pendingColor) RecoverColor(cmd,state);}
    } colorGuard{buffer,state};
    if (qualityProbe)
    {
        ++qualityTaaPasses;
        if (ResolveInputExtent(state).width)
            ++qualityScaledPasses;
        if (state.jitterCaptured)
            ++qualityJitterPasses;
    }
    if (gpuProfile.pool)
        gpuProfile.framebuffers.emplace(state.framebuffer, state.renderPass);

    const auto set = descriptorSets.find(command->second.firstGraphicsSet);
    const auto framebuffer = attachments.find(command->second.framebuffer);
    const auto endLayout = finalColorLayout.find(command->second.renderPass);
    if (set != descriptorSets.end() && framebuffer != attachments.end())
    {
        const auto output = views.find(framebuffer->second[0]);
        if (output != views.end())
        {
            ForgetResolve(output->second.image);
            if (superResolution && !state.bypassed) return;
            const auto image = images.find(output->second.image);
            if (image != images.end())
            {
                const auto input = ResolveInputExtent(state);
                const VkExtent2D outputExtent{image->second.extent.width, image->second.extent.height};
                if (!input.width || !input.height)
                    return;
                if (!superResolution) {
                    if (ngxDevice && evaluateExperiment && state.jitterCaptured && !state.bypassed &&
                        input.width==outputExtent.width && input.height==outputExtent.height)
                        RecordNativeResolve(buffer,state,set->second,output->second,framebuffer->second[0],
                            image->second,VK_IMAGE_LAYOUT_UNDEFINED,input);
                    return;
                }
                CreateNativeDlaaOnResolve(buffer, input, outputExtent);
                if (evaluateExperiment && endLayout != finalColorLayout.end() &&
                    (!(replaceResolve || qualityProbe) || command->second.jitterCaptured) &&
                    activeResolveInput.width == input.width && activeResolveInput.height == input.height &&
                    activeResolveOutput.width == outputExtent.width && activeResolveOutput.height == outputExtent.height)
                    RecordNativeResolve(buffer, command->second, set->second, output->second,
                        framebuffer->second[0], image->second, endLayout->second, input);
            }
        }
    }
}

void SetQualityRenderScale()
{
    using SetInteger = void (*)(void *, int, bool);
    using SetFloat = void (*)(void *, float, bool);
    const auto setInteger = reinterpret_cast<SetInteger>(timingImageBase + 0x295940);
    const auto setFloat = reinterpret_cast<SetFloat>(timingImageBase + 0x295bb0);
    setInteger(reinterpret_cast<void *>(timingImageBase + 0x672c420), 1, true);
    setFloat(reinterpret_cast<void *>(timingImageBase + 0x672c560), sceneSampling.scale(), true);
    setFloat(reinterpret_cast<void *>(timingImageBase + 0x672c600), sceneSampling.scale(), true);
}

const char *ResolveInputSetting(const unsigned char *cvar, const char *requested)
{
    // The April 2024 build stores the name at +0x50 in the shared CVar setter.
    const char *name = nullptr;
    std::memcpy(&name, cvar + 0x50, sizeof(name));
    if (!name)
        return requested;
    if (std::strcmp(name, "r_antialiasing") == 0)
        return "6";
    if (std::strcmp(name, "r_jitter") == 0)
        return "1";
    return requested;
}

int CompareResolveInputSetting(const unsigned char *cvar, const char *requested)
{
    using Compare = int (*)(const void *, const char *);
    const auto compare = reinterpret_cast<Compare>(timingImageBase + 0x33da30);
    return compare(cvar, ResolveInputSetting(cvar, requested));
}

void AssignResolveInputSetting(unsigned char *cvar, const char *requested)
{
    using Assign = void (*)(void *, const char *);
    const auto assign = reinterpret_cast<Assign>(timingImageBase + 0x33a7f0);
    assign(cvar, ResolveInputSetting(cvar, requested));
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresent(VkQueue queue, const VkPresentInfoKHR *present)
{
    static RenderFramePacer framePacer;
    std::unique_lock<std::mutex> presentLock(fgPresentMutex, std::defer_lock);
    if (tryTwoTimesFrameGeneration)
        presentLock.lock();
    if (!streamline.reflexFrameLimitActive)
        framePacer.WaitForNextFrame(FrameIntervalUs(fpsLimit,pacingFactor.load()));
    const auto fgFrame = BeforeFrameGenerationPresent(*present);
    VkPresentInfoKHR linked{};
    std::vector<VkSemaphore> waits;
    const auto ready=directFgDisplay ? FgReadyForPresent(*present,fgFrame) : VK_NULL_HANDLE;
    if(ready){
        linked=*present;
        if(linked.waitSemaphoreCount){
            waits.assign(linked.pWaitSemaphores,linked.pWaitSemaphores+linked.waitSemaphoreCount);
            waits.push_back(ready);
            linked.waitSemaphoreCount=uint32_t(waits.size());
            linked.pWaitSemaphores=waits.data();
        }else{
            linked.waitSemaphoreCount=1;
            linked.pWaitSemaphores=&ready;
        }
        present=&linked;
    }
    VkResult status;
    {
        std::unique_lock<std::mutex> queueLock(fgVulkanQueueMutex, std::defer_lock);
        if (tryTwoTimesFrameGeneration)
            queueLock.lock();
        const auto presentQueue = QueueForFrameGeneration(queue, *present);
        status = (streamline.present ? streamline.present : queuePresent)(presentQueue, present);
    }
    AfterFrameGenerationPresent(fgFrame, status, ready ? present : nullptr);
    if (rebuildResolveAtPresent.load(std::memory_order_relaxed))
    {
        static std::chrono::steady_clock::time_point nextRecovery{};
        const auto recovery = std::chrono::steady_clock::now();
        if (recovery >= nextRecovery)
        {
            nextRecovery = recovery + std::chrono::milliseconds(250);
            RebuildResolve(ngxDevice, "a scene target change or recoverable evaluation failure");
        }
    }
    using Clock = std::chrono::steady_clock;
    static auto previous = Clock::now();
    static std::array<double, 600> milliseconds{};
    static unsigned sample = 0;
    const auto now = Clock::now();
    const double elapsed = std::chrono::duration<double, std::milli>(now - previous).count();
    previous = now;
    if (status == VK_SUCCESS)
    {
        // Re-assert the engine scale only when it changes, outside a post scope.
        const auto *scale = reinterpret_cast<const float *>(timingImageBase + 0x6729780);
        if (!postScale.expanded && (std::abs(scale[0]-sceneSampling.scale())>0.0001f || std::abs(scale[1]-sceneSampling.scale())>0.0001f))
            SetQualityRenderScale();
        if (profileGpu)
        {
            const std::lock_guard lock(stateMutex);
            ReportGpuPassProfile(elapsed);
        }
        milliseconds[sample++] = elapsed;
        if (sample == milliseconds.size())
        {
            sample = 0;
            double total = 0.0;
            for (const double duration : milliseconds)
                total += duration;
            std::sort(milliseconds.begin(), milliseconds.end());
            unsigned evaluations, replacements;
            {
                const std::lock_guard lock(stateMutex);
                evaluations=resources.processed;
                replacements=replacedDraws;
            }
            Log("600 presents: %.2f FPS mean, median %.2f ms, p99 %.2f ms, NGX evaluations %u, stock resolve replacements %u\n",
                1000.0 * milliseconds.size() / total, milliseconds[milliseconds.size() / 2],
                milliseconds[milliseconds.size() * 99 / 100], evaluations, replacements);
            streamline.ReportPresentState();
            if (qualityProbe)
            {
                const std::lock_guard lock(stateMutex);
                const auto *scale = reinterpret_cast<const float *>(timingImageBase + 0x6729780);
                Log("Quality scene probe: cumulative TAA passes %u, scaled %u, jitter %u, native scale %.6f %.6f\n",
                    qualityTaaPasses, qualityScaledPasses, qualityJitterPasses, scale[0], scale[1]);
            }
        }
    }
    return status;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice device, const VkImageCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkImage *result)
{
    auto revised = *info;
    if (traceFgCompositor && revised.imageType == VK_IMAGE_TYPE_2D && revised.samples == VK_SAMPLE_COUNT_1_BIT &&
        (revised.usage & VK_IMAGE_USAGE_SAMPLED_BIT) &&
        (revised.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))
        revised.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (evaluateExperiment && device == ngxDevice && info->format == VK_FORMAT_B10G11R11_UFLOAT_PACK32 &&
        info->usage == (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        revised.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    const auto regularUsage=revised.usage;
    if(canBlitHdr && device==ngxDevice && revised.format==VK_FORMAT_B10G11R11_UFLOAT_PACK32 &&
       revised.usage==(VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_STORAGE_BIT))
        revised.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    auto status = createImage(device, &revised, allocator, result);
    if(status!=VK_SUCCESS && regularUsage!=revised.usage){
        revised.usage=regularUsage;
        status=createImage(device,&revised,allocator,result);
    }
    if (status != VK_SUCCESS && revised.usage != info->usage)
    {
        revised = *info;
        status = createImage(device, info, allocator, result);
    }
    if (status == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        images[*result] = revised;
    }
    return status;
}

VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        lineage.write(image);
        if (resources.lastResolvedColor == image) {
            resources.lastResolvedColor = VK_NULL_HANDLE;
            displayHistory.store(false);
        }
        images.erase(image);
        imageMemory.erase(image);
    }
    destroyImage(device, image, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL BindImageMemory(VkDevice device, VkImage image, VkDeviceMemory memory, VkDeviceSize offset)
{
    const VkResult result = bindImageMemory(device, image, memory, offset);
    if (result == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        imageMemory[image] = memory;
    }
    return result;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkImageView *result)
{
    const VkResult status = createImageView(device, info, allocator, result);
    if (status == VK_SUCCESS)
    {
        const std::lock_guard lock(stateMutex);
        views[*result] = *info;
    }
    return status;
}

VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice device, VkImageView view, const VkAllocationCallbacks *allocator)
{
    {
        const std::lock_guard lock(stateMutex);
        views.erase(view);
    }
    destroyImageView(device, view, allocator);
}

VKAPI_ATTR void VKAPI_CALL UpdateDescriptorSets(VkDevice device, uint32_t writesCount,
    const VkWriteDescriptorSet *writes, uint32_t copiesCount, const VkCopyDescriptorSet *copies)
{
    updateDescriptorSets(device, writesCount, writes, copiesCount, copies);
    const std::lock_guard lock(stateMutex);
    VkDescriptorSet last{};
    DescriptorData *cached=nullptr;
    auto lookup=[&](VkDescriptorSet set)->DescriptorData&{
        if(!cached || set!=last){ last=set; cached=&descriptorSets[set]; }
        return *cached;
    };
    for (uint32_t index = 0; index < writesCount; ++index)
    {
        const auto &write = writes[index];
        const auto type = write.descriptorType;
        if (write.dstArrayElement != 0 || write.descriptorCount != 1)
            continue;
        if (write.dstBinding < 2 && write.pBufferInfo &&
            (type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER || type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC))
        {
            auto &data = lookup(write.dstSet);
            data.uniforms[write.dstBinding] = *write.pBufferInfo;
            data.dynamic[write.dstBinding] = type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        }
        if (write.dstBinding == 18 && write.pImageInfo && type == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)
            lookup(write.dstSet).postprocessOutput = *write.pImageInfo;
        if (write.dstBinding >= Bindings{}.size() || !write.pImageInfo ||
            (type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER && type != VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE &&
             type != VK_DESCRIPTOR_TYPE_STORAGE_IMAGE))
            continue;
        lookup(write.dstSet).images[write.dstBinding] = *write.pImageInfo;
    }
}

#include "dispatch.hpp"

template <typename Procedure>
bool Hook(IMAGE_THUNK_DATA64 &thunk, Procedure &original, Procedure replacement)
{
    DWORD previousProtection = 0;
    if (!VirtualProtect(&thunk.u1.Function, sizeof(thunk.u1.Function), PAGE_READWRITE, &previousProtection))
        return false;
    original = reinterpret_cast<Procedure>(thunk.u1.Function);
    thunk.u1.Function = reinterpret_cast<ULONGLONG>(replacement);
    DWORD ignored;
    VirtualProtect(&thunk.u1.Function, sizeof(thunk.u1.Function), previousProtection, &ignored);
    return true;
}

void FindVulkanImports()
{
    auto *image = reinterpret_cast<unsigned char *>(GetModuleHandleW(nullptr));
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(image);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(image + dos->e_lfanew);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->FileHeader.TimeDateStamp != 0x65fc5875)
        return;
#ifdef DOOM_DROPIN
    if(!ConfigurePackage())return;
    if(taaPath && !SelectTemporalPath(image)){
        Log("Unrecognized temporal path selector. Mod inactive.\n");
        return;
    }
    directFgDisplay=directFgMotion=tryTwoTimesFrameGeneration;
#else
    wchar_t value[4]{};
    auto on=[&](const wchar_t *key){return GetEnvironmentVariableW(key,value,4)==1 && value[0]==L'1';};
    if (!on(L"DOOM_NATIVE_RESOLVE") || !GetEnvironmentVariableW(L"DOOM_STREAMLINE_PATH",nullptr,0)) return;
    const auto length=GetEnvironmentVariableW(L"DOOM_NATIVE_SHADER_DIR",shaderDirectory,std::size(shaderDirectory));
    if(!length || length>=std::size(shaderDirectory)) return;
    profileGpu=on(L"DOOM_PROBE_GPU_PROFILE");
    tryTwoTimesFrameGeneration=on(L"DOOM_PROBE_FG_2X");
    directFgDisplay=tryTwoTimesFrameGeneration && on(L"DOOM_FG_DIRECT_DISPLAY");
    directFgMotion=directFgDisplay && on(L"DOOM_FG_DIRECT_MOTION");
    testReflexFrameLimit=prepareFgCompositor=tryTwoTimesFrameGeneration;
    traceFgCompositor=tryTwoTimesFrameGeneration && on(L"DOOM_PROBE_FG_COMPOSITOR");
    if(GetEnvironmentVariableW(L"DOOM_RENDER_FRAME_LIMIT",value,4)==3 && _wtoi(value)==120)
        fpsLimit=120;
#endif
    timingImageBase = reinterpret_cast<uintptr_t>(image);
    setRenderUniform = reinterpret_cast<SetRenderUniform>(image + 0x18f6f90);
    if (evaluateExperiment && replaceResolve)
    {
        // Saved settings and live menu changes both use this setter.
        const bool assign = RedirectEngineCall(image, 0x2958bc, 0x33a7f0,
            reinterpret_cast<const void *>(AssignResolveInputSetting));
        const bool compare = assign && RedirectEngineCall(image, 0x29589a, 0x33da30,
            reinterpret_cast<const void *>(CompareResolveInputSetting));
        Log("DLSS scene input settings protected: %d\n", compare);
    }
    if (fullResolutionPost)
    {
        encodeTemporal = reinterpret_cast<EncodeTemporal>(image + 0x186b160);
        selectPostTarget = reinterpret_cast<SelectPostTarget>(image + 0x1894a90);
        const bool restore = RedirectEngineCall(image, 0x186a5a7, 0x1894a90, reinterpret_cast<const void *>(FinishQualityPost));
        const bool begin = restore && RedirectEngineCall(image, 0x186a419, 0x186b160, reinterpret_cast<const void *>(BeginQualityPost));
        encodeColorChain = reinterpret_cast<EncodeColorChain>(image + 0x18696d0);
        const bool color = !superResolution || (begin && RedirectEngineCall(image, 0x186a462, 0x18696d0,
            reinterpret_cast<const void *>(BeginColorChain)));
        const bool history = !superResolution || (color && RedirectEngineCall(image, 0x17b8306, 0x18f6f90,
            reinterpret_cast<const void *>(SetHistoryScale)));
        fullResolutionPost = begin && color && history;
        Log("Resolution handoff: temporal %d, restore %d, history %d, color %d\n", begin, restore, history, color);
    }
    if (replaceResolve || qualityProbe)
    {
#ifdef DOOM_DROPIN
        useQualitySequence=superResolution;
        paceBeforeInput=true;
        const bool adjustVt=superResolution;
#else
        const bool adjustVt=on(L"DOOM_QUALITY_VT");
        useQualitySequence=on(L"DOOM_QUALITY_SEQUENCE");
        paceBeforeInput=tryTwoTimesFrameGeneration && on(L"DOOM_EARLY_REFLEX");
#endif
        prepareViews=reinterpret_cast<PrepareViews>(image+0x1554cb0);
        if(useQualitySequence || paceBeforeInput){
            const bool installed=RedirectEngineCall(image,0x1558b08,0x1554cb0,
                reinterpret_cast<const void*>(PrepareQualityViews),EngineCallArgument::Renderer);
            if(!installed) paceBeforeInput=useQualitySequence=false;
            Log("View preparation installed %d, phases %u, early Reflex %d\n",installed,
                useQualitySequence ? sceneSampling.phases : 8u,paceBeforeInput);
        }
        if(qualityProbe && adjustVt){
            qualityVtBias=sceneSampling.mipBias();
            const bool installed=RedirectEngineCall(image,0x17b31f0,0x295bb0,reinterpret_cast<const void*>(SetTemporalVtBias));
            Log("Temporal VT bias installed %d, requested %.6f\n",installed,qualityVtBias);
        }
        buildProjection = reinterpret_cast<BuildProjection>(image + 0x1830980);
        const bool raster = RedirectEngineCall(image, 0x1830c8e, 0x1830980,
            reinterpret_cast<const void *>(CaptureRasterProjection));
        const bool stable = RedirectEngineCall(image, 0x1830ca8, 0x1830980,
            reinterpret_cast<const void *>(CaptureStableProjection));
        const bool temporal = RedirectEngineCall(image, 0x186c356, 0x18f6f90,
            reinterpret_cast<const void *>(CaptureTemporalView), EngineCallArgument::TemporalPass);
        Log("Engine projection diagnostics: raster %d, stable %d, same view %d\n", raster, stable, temporal);
    }
    auto *descriptor = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR *>(
        image + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; descriptor->Name; ++descriptor)
    {
        const auto *library = reinterpret_cast<const char *>(image + descriptor->Name);
        const bool vulkanImports = _stricmp(library, "vulkan-1.dll") == 0;
        if (!vulkanImports)
            continue;
        auto *nameThunk = reinterpret_cast<const IMAGE_THUNK_DATA64 *>(image + descriptor->OriginalFirstThunk);
        auto *addressThunk = reinterpret_cast<IMAGE_THUNK_DATA64 *>(image + descriptor->FirstThunk);
        for (; nameThunk->u1.AddressOfData; ++nameThunk, ++addressThunk)
        {
            if (IMAGE_SNAP_BY_ORDINAL64(nameThunk->u1.Ordinal))
                continue;
            const auto *import = reinterpret_cast<const IMAGE_IMPORT_BY_NAME *>(image + nameThunk->u1.AddressOfData);
            const auto *name = reinterpret_cast<const char *>(import->Name);
            if (std::strcmp(name, "vkQueuePresentKHR") == 0) Hook(*addressThunk, queuePresent, QueuePresent);
            if ((probeStreamline || evaluateExperiment) && std::strcmp(name, "vkCreateSwapchainKHR") == 0)
                Hook(*addressThunk, createSwapchain, CreateSwapchain);
            if (probeStreamline)
            {
                if (std::strcmp(name, "vkDestroyInstance") == 0) Hook(*addressThunk, destroyInstance, DestroyInstance);
                if (std::strcmp(name, "vkEnumeratePhysicalDevices") == 0) Hook(*addressThunk, enumeratePhysicalDevices, EnumeratePhysicalDevices);
                if (std::strcmp(name, "vkCreateWin32SurfaceKHR") == 0) Hook(*addressThunk, createWin32Surface, CreateWin32Surface);
                if (std::strcmp(name, "vkDestroySurfaceKHR") == 0) Hook(*addressThunk, destroySurface, DestroySurface);
                if (std::strcmp(name, "vkDestroySwapchainKHR") == 0) Hook(*addressThunk, destroySwapchain, DestroySwapchain);
                if (std::strcmp(name, "vkGetSwapchainImagesKHR") == 0) Hook(*addressThunk, getSwapchainImages, GetSwapchainImages);
                if (std::strcmp(name, "vkAcquireNextImageKHR") == 0) Hook(*addressThunk, acquireNextImage, AcquireNextImage);
                if (std::strcmp(name, "vkDeviceWaitIdle") == 0) Hook(*addressThunk, deviceWaitIdle, DeviceWaitIdle);
            }
            if (std::strcmp(name, "vkCreateShaderModule") == 0) Hook(*addressThunk, createShaderModule, CreateShaderModule);
            if (std::strcmp(name, "vkDestroyShaderModule") == 0) Hook(*addressThunk, destroyShaderModule, DestroyShaderModule);
            if (std::strcmp(name, "vkDestroyPipeline") == 0) Hook(*addressThunk, destroyPipeline, DestroyPipeline);
            if (std::strcmp(name, "vkCreateInstance") == 0) Hook(*addressThunk, createInstance, CreateInstance);
            if (std::strcmp(name, "vkCreateDevice") == 0) Hook(*addressThunk, createDevice, CreateDevice);
            if (std::strcmp(name, "vkDestroyDevice") == 0) Hook(*addressThunk, destroyDevice, DestroyDevice);
            if (std::strcmp(name, "vkCreateComputePipelines") == 0) Hook(*addressThunk, createComputePipelines, CreateComputePipelines);
            if (prepareFgCompositor && std::strcmp(name, "vkCreatePipelineLayout") == 0)
                Hook(*addressThunk, createGamePipelineLayout, CreateGamePipelineLayout);
            if (prepareFgCompositor && std::strcmp(name, "vkDestroyPipelineLayout") == 0)
                Hook(*addressThunk, destroyGamePipelineLayout, DestroyGamePipelineLayout);
            if (std::strcmp(name, "vkCreateGraphicsPipelines") == 0) Hook(*addressThunk, createGraphicsPipelines, CreateGraphicsPipelines);
            if (std::strcmp(name, "vkBeginCommandBuffer") == 0) Hook(*addressThunk, beginCommandBuffer, BeginCommandBuffer);
            if (std::strcmp(name, "vkCmdBindPipeline") == 0) Hook(*addressThunk, bindPipeline, BindPipeline);
            if (std::strcmp(name, "vkCmdBindDescriptorSets") == 0) Hook(*addressThunk, bindDescriptorSets, BindDescriptorSets);
            if (traceResolutionScale && std::strcmp(name, "vkCmdSetViewport") == 0)
                Hook(*addressThunk, setViewport, SetViewport);
            if (traceResolutionScale && std::strcmp(name, "vkCmdSetScissor") == 0)
                Hook(*addressThunk, setScissor, SetScissor);
            if (std::strcmp(name, "vkCmdDispatch") == 0) Hook(*addressThunk, dispatch, Dispatch);
            if (std::strcmp(name, "vkCreateImage") == 0) Hook(*addressThunk, createImage, CreateImage);
            if (std::strcmp(name, "vkDestroyImage") == 0) Hook(*addressThunk, destroyImage, DestroyImage);
            if (probeFrameGenerationInputs && std::strcmp(name, "vkBindImageMemory") == 0)
                Hook(*addressThunk, bindImageMemory, BindImageMemory);
            if ((tryTwoTimesFrameGeneration || paceBeforeInput) && std::strcmp(name, "vkQueueSubmit") == 0)
                Hook(*addressThunk, frameGenerationQueueSubmit, FrameGenerationQueueSubmit);
            if (std::strcmp(name, "vkCreateImageView") == 0) Hook(*addressThunk, createImageView, CreateImageView);
            if (std::strcmp(name, "vkDestroyImageView") == 0) Hook(*addressThunk, destroyImageView, DestroyImageView);
            if (std::strcmp(name, "vkUpdateDescriptorSets") == 0) Hook(*addressThunk, updateDescriptorSets, UpdateDescriptorSets);
            if (std::strcmp(name, "vkAllocateDescriptorSets") == 0) Hook(*addressThunk, allocateGameSets, AllocateGameSets);
            if (std::strcmp(name, "vkResetDescriptorPool") == 0) Hook(*addressThunk, resetGamePool, ResetGamePool);
            if (std::strcmp(name, "vkDestroyDescriptorPool") == 0) Hook(*addressThunk, destroyGamePool, DestroyGamePool);
            if (std::strcmp(name, "vkDestroyRenderPass") == 0) Hook(*addressThunk, destroyGameRenderPass, DestroyGameRenderPass);
            if (std::strcmp(name, "vkAllocateCommandBuffers") == 0) Hook(*addressThunk, allocateGameCommands, AllocateGameCommands);
            if (std::strcmp(name, "vkFreeCommandBuffers") == 0) Hook(*addressThunk, freeGameCommands, FreeGameCommands);
            if (std::strcmp(name, "vkDestroyCommandPool") == 0) Hook(*addressThunk, destroyGameCommands, DestroyGameCommands);
            if (std::strcmp(name, "vkCreateFramebuffer") == 0) Hook(*addressThunk, createFramebuffer, CreateFramebuffer);
            if (std::strcmp(name, "vkDestroyFramebuffer") == 0) Hook(*addressThunk, destroyFramebuffer, DestroyFramebuffer);
            if (std::strcmp(name, "vkCmdBeginRenderPass") == 0) Hook(*addressThunk, beginRenderPass, BeginRenderPass);
            if (std::strcmp(name, "vkCmdEndRenderPass") == 0) Hook(*addressThunk, endRenderPass, EndRenderPass);
            if (std::strcmp(name, "vkCmdDrawIndexed") == 0) Hook(*addressThunk, drawIndexed, DrawIndexed);
            if (std::strcmp(name, "vkCreateRenderPass") == 0) Hook(*addressThunk, createRenderPass, CreateRenderPass);
            if (std::strcmp(name, "vkBindBufferMemory") == 0) Hook(*addressThunk, bindBufferMemory, BindBufferMemory);
            if (std::strcmp(name, "vkDestroyBuffer") == 0) Hook(*addressThunk, destroyBuffer, DestroyBuffer);
            if (std::strcmp(name, "vkMapMemory") == 0) Hook(*addressThunk, mapMemory, MapMemory);
            if (std::strcmp(name, "vkUnmapMemory") == 0) Hook(*addressThunk, unmapMemory, UnmapMemory);
        }
    }
}

HMODULE SystemXInput()
{
    static HMODULE module = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module;
}
}

extern "C" DWORD WINAPI ForwardGetState(DWORD user, XINPUT_STATE *state)
{
    auto function = reinterpret_cast<decltype(&XInputGetState)>(GetProcAddress(SystemXInput(), "XInputGetState"));
    return function ? function(user, state) : ERROR_DEVICE_NOT_CONNECTED;
}

extern "C" DWORD WINAPI ForwardSetState(DWORD user, XINPUT_VIBRATION *state)
{
    auto function = reinterpret_cast<decltype(&XInputSetState)>(GetProcAddress(SystemXInput(), "XInputSetState"));
    return function ? function(user, state) : ERROR_DEVICE_NOT_CONNECTED;
}

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID)
{
#ifdef DOOM_DROPIN
    if(reason==DLL_PROCESS_ATTACH)loaderModule=self;
#endif
    if (reason == DLL_PROCESS_ATTACH)
        FindVulkanImports();
    return TRUE;
}
