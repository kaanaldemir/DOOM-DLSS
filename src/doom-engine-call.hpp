// Diagnostic callbacks at verified direct calls in the April 2024 Vulkan build.
enum class EngineCallArgument { None, TickDuration, TemporalPass, Renderer };

bool RedirectEngineCall(unsigned char *image, uint32_t callRva, uint32_t expectedRva,
    const void *callback, EngineCallArgument extra = EngineCallArgument::None)
{
    auto *site = image + callRva;
    int32_t originalOffset;
    std::memcpy(&originalOffset, site + 1, sizeof(originalOffset));
    if (site[0] != 0xe8 || int64_t{callRva} + 5 + originalOffset != expectedRva)
        return false;

    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    const uintptr_t granularity = system.dwAllocationGranularity;
    const uintptr_t origin = reinterpret_cast<uintptr_t>(site);
    const uintptr_t limit = origin + 0x70000000;
    uintptr_t address = (origin + granularity - 1) & ~(granularity - 1);
    unsigned char *stub = nullptr;
    while (address < limit)
    {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<void *>(address), &region, sizeof(region)))
            return false;
        if (region.State == MEM_FREE)
        {
            stub = static_cast<unsigned char *>(VirtualAlloc(reinterpret_cast<void *>(address),
                system.dwPageSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
            if (stub)
                break;
        }
        const auto end = reinterpret_cast<uintptr_t>(region.BaseAddress) + region.RegionSize;
        address = (end + granularity - 1) & ~(granularity - 1);
    }
    if (!stub)
        return false;

    auto *cursor = stub;
    if (extra != EngineCallArgument::None)
    {
        constexpr unsigned char moveDuration[] = {0x44, 0x89, 0xe2}; // mov edx, r12d
        constexpr unsigned char movePass[] = {0x49, 0x89, 0xf9}; // mov r9, rdi
        constexpr unsigned char moveRenderer[] = {0x49, 0x89, 0xd8}; // mov r8, rbx
        std::memcpy(cursor, extra == EngineCallArgument::Renderer ? moveRenderer :
            extra == EngineCallArgument::TickDuration ? moveDuration : movePass,
            sizeof(moveDuration));
        cursor += sizeof(moveDuration);
    }
    constexpr unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
    std::memcpy(cursor, jump, sizeof(jump));
    std::memcpy(cursor + sizeof(jump), &callback, sizeof(callback));
    DWORD protection = 0;
    if (!VirtualProtect(stub, system.dwPageSize, PAGE_EXECUTE_READ, &protection) ||
        !VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &protection))
    {
        VirtualFree(stub, 0, MEM_RELEASE);
        return false;
    }
    FlushInstructionCache(GetCurrentProcess(), stub, system.dwPageSize);
    const auto offset = static_cast<int32_t>(reinterpret_cast<uintptr_t>(stub) - origin - 5);
    std::memcpy(site + 1, &offset, sizeof(offset));
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    DWORD ignored = 0;
    VirtualProtect(site, 5, protection, &ignored);
    return true;
}

using BuildProjection = void (*)(const void *, float *, int, int, bool);
// The renderer writes frameNumber & 7 to the first view before this call.
// Both the raster view and temporal pass are copies made downstream.
using PrepareViews = void(*)(void*,void*);
PrepareViews prepareViews{};
bool useQualitySequence{};
float qualityVtBias{};
void SetTemporalVtBias(void *cvar,float value,bool force)
{
    // This call site selects 0 (native) or -1 (temporal). Replace just
    // that temporal assignment, preserving the engine's update cadence.
    if(value==-1.f && cvar==reinterpret_cast<void*>(timingImageBase+0x66e0760))
        value=qualityVtBias;
    reinterpret_cast<void(*)(void*,float,bool)>(timingImageBase+0x295bb0)(cvar,value,force);
}
void PrepareQualityViews(unsigned char *list,void *output,const unsigned char *renderer)
{
    int count{};
    std::memcpy(&count,list+8,sizeof(count));
    if(count>0 && *reinterpret_cast<const int*>(timingImageBase+0x66dd230)==6){
        unsigned char *primary{};
        uint32_t frameNumber{};
        std::memcpy(&primary,list,sizeof(primary));
        std::memcpy(&frameNumber,renderer+0x10,sizeof(frameNumber));
        if(primary && primary[0x852]==(frameNumber&7) && primary[0x851]<=1){
            if(useQualitySequence) primary[0x852]=static_cast<unsigned char>(frameNumber%sceneSampling.phases);
        }
    }
    prepareViews(list,output);
    if(paceBeforeInput && count>0) PaceBeforeInput();
}
BuildProjection buildProjection = nullptr;
struct ProjectionSample
{
    const void *view = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    float x = 0;
    float y = 0;
    uint64_t index = 0;
    unsigned char phase = 0;
};

std::array<ProjectionSample, 32> engineProjections{};
uint64_t projectionIndex = 0;
thread_local ProjectionSample rasterProjection;
thread_local const unsigned char *temporalView = nullptr;
using SetRenderUniform = void (*)(void *, const void *, const float *);
SetRenderUniform setRenderUniform = nullptr;

void CaptureRasterProjection(const void *view, float *matrix, int width, int height, bool alternate)
{
    buildProjection(view, matrix, width, height, alternate);
    rasterProjection = {};
    if (width <= 0 || height <= 0 || std::abs(matrix[14]) < 0.01f)
        return;
    rasterProjection.view = view;
    rasterProjection.phase = static_cast<const unsigned char *>(view)[0x832];
    rasterProjection.width = static_cast<uint32_t>(width);
    rasterProjection.height = static_cast<uint32_t>(height);
    rasterProjection.x = matrix[2] / matrix[14];
    rasterProjection.y = -matrix[6] / matrix[14];
}

void CaptureTemporalView(void *renderer, const void *uniform, const float *weights, const unsigned char *pass)
{
    setRenderUniform(renderer, uniform, weights);
    std::memcpy(&temporalView, pass + 0x28, sizeof(temporalView));
    static std::atomic<unsigned> observations{0};
    if (observations.load(std::memory_order_relaxed) < 8 && temporalView)
    {
        observations.fetch_add(1, std::memory_order_relaxed);
        Log("TAA render state on thread %lu, phase %u\n", GetCurrentThreadId(), temporalView[0x832]);
    }
}

void CaptureStableProjection(const void *view, float *matrix, int width, int height, bool alternate)
{
    buildProjection(view, matrix, width, height, alternate);
    if (!rasterProjection.width || std::abs(matrix[14]) < 0.01f)
        return;
    auto sample = rasterProjection;
    rasterProjection = {};
    sample.x -= matrix[2] / matrix[14];
    sample.y += matrix[6] / matrix[14];
    if (!(std::abs(sample.x) < 0.01f && std::abs(sample.y) < 0.01f))
        return;
    const std::lock_guard lock(stateMutex);
    sample.index = ++projectionIndex;
    engineProjections[sample.index % engineProjections.size()] = sample;
    if (sample.index <= 16)
        Log("Engine projection %llu: %u x %u, %.5f %.5f pixels\n", sample.index,
            sample.width, sample.height, sample.x * sample.width * 0.5f, sample.y * sample.height * 0.5f);
}
