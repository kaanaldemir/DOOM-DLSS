// GPU profiling is opt-in and only used in the isolated game. Each query is used once.
struct GpuPassProfile
{
    static constexpr uint32_t samplesPerBatch = 120;
    static constexpr uint32_t batches = 24;
    static constexpr uint32_t stamps = 4;
    static constexpr uint32_t queries = batches * samplesPerBatch * stamps;

    VkQueryPool pool{};
    float nanosecondsPerTick = 0.0f;
    uint64_t timestampMask = 0;
    bool active = false;
    unsigned consecutiveFastPresents = 0;
    uint32_t recorded = 0;
    uint32_t reported = 0;
    std::array<bool, batches * samplesPerBatch> evaluated{};
    std::unordered_map<VkFramebuffer, VkRenderPass> framebuffers;
};

GpuPassProfile gpuProfile;

void StartGpuPassProfile(VkPhysicalDevice physical, VkDevice device, const VkDeviceCreateInfo &info)
{
    VkPhysicalDeviceProperties properties{};
    VulkanProc<PFN_vkGetPhysicalDeviceProperties>("vkGetPhysicalDeviceProperties")(physical, &properties);
    if (!properties.limits.timestampComputeAndGraphics || properties.limits.timestampPeriod <= 0.0f)
        return;
    const auto getFamilies = VulkanProc<PFN_vkGetPhysicalDeviceQueueFamilyProperties>("vkGetPhysicalDeviceQueueFamilyProperties");
    uint32_t count = 0;
    getFamilies(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    getFamilies(physical, &count, families.data());
    unsigned bits = 64;
    for (uint32_t index = 0; index < info.queueCreateInfoCount; ++index)
    {
        const auto &family = info.pQueueCreateInfos[index];
        bits = std::min(bits, families.at(family.queueFamilyIndex).timestampValidBits);
    }
    if (!bits)
        return;
    const VkQueryPoolCreateInfo create{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0,
        VK_QUERY_TYPE_TIMESTAMP, GpuPassProfile::queries};
    if (VulkanProc<PFN_vkCreateQueryPool>("vkCreateQueryPool")(device, &create, nullptr, &gpuProfile.pool) == VK_SUCCESS)
    {
        gpuProfile.nanosecondsPerTick = properties.limits.timestampPeriod;
        gpuProfile.timestampMask = bits == 64 ? UINT64_MAX : (uint64_t{1} << bits) - 1;
        Log("GPU profiling ready, %u valid timestamp bits, %.3f ns/tick\n", bits, gpuProfile.nanosecondsPerTick);
    }
}

void GpuPassStamp(VkCommandBuffer command, int slot, uint32_t offset)
{
    if (slot < 0)
        return;
    static const auto timestamp = VulkanProc<PFN_vkCmdWriteTimestamp>("vkCmdWriteTimestamp");
    timestamp(command, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, gpuProfile.pool,
        static_cast<uint32_t>(slot) * GpuPassProfile::stamps + offset);
}

void BeginGpuPassProfile(VkCommandBuffer command, const VkRenderPassBeginInfo &info, CommandState &state)
{
    state.gpuSample = -1;
    state.gpuStampsWritten = false;
    if (!gpuProfile.pool || !gpuProfile.active || gpuProfile.recorded >= gpuProfile.evaluated.size())
        return;
    const auto tracked = gpuProfile.framebuffers.find(info.framebuffer);
    if (tracked == gpuProfile.framebuffers.end() || tracked->second != info.renderPass)
        return;
    if (gpuProfile.recorded == 0)
        VulkanProc<PFN_vkCmdResetQueryPool>("vkCmdResetQueryPool")(command, gpuProfile.pool, 0, GpuPassProfile::queries);
    state.gpuSample = static_cast<int>(gpuProfile.recorded++);
    GpuPassStamp(command, state.gpuSample, 0);
}

void ReportGpuPassProfile(double presentMilliseconds)
{
    if (!gpuProfile.pool)
        return;
    if (!gpuProfile.active)
    {
        gpuProfile.consecutiveFastPresents = presentMilliseconds < 20.0 ? gpuProfile.consecutiveFastPresents + 1 : 0;
        gpuProfile.active = gpuProfile.consecutiveFastPresents >= 180 && !gpuProfile.framebuffers.empty();
        if (gpuProfile.active)
            Log("GPU profiling active after 180 consecutive gameplay-rate presents\n");
    }
    constexpr uint32_t count = GpuPassProfile::samplesPerBatch;
    constexpr uint32_t stamps = GpuPassProfile::stamps;
    if (gpuProfile.recorded - gpuProfile.reported < count)
        return;
    std::array<uint64_t, count * stamps> ticks{};
    static const auto results = VulkanProc<PFN_vkGetQueryPoolResults>("vkGetQueryPoolResults");
    if (results(ngxDevice, gpuProfile.pool, gpuProfile.reported * stamps, count * stamps, sizeof(ticks),
        ticks.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
        return;
    std::array<std::vector<double>, 4> values;
    for (uint32_t index = 0; index < count; ++index)
    {
        const auto *frame = ticks.data() + index * stamps;
        const auto milliseconds = [frame](unsigned start, unsigned stop) {
            const uint64_t elapsed = (frame[stop] - frame[start]) & gpuProfile.timestampMask;
            return static_cast<double>(elapsed) * gpuProfile.nanosecondsPerTick / 1e6;
        };
        if (gpuProfile.evaluated[gpuProfile.reported + index])
        {
            values[1].push_back(milliseconds(0, 1));
            values[2].push_back(milliseconds(1, 2));
            values[3].push_back(milliseconds(2, 3));
        }
        else
            values[0].push_back(milliseconds(0, 1));
    }
    gpuProfile.reported += count;
    const auto median = [&values](unsigned index) {
        auto &series = values[index];
        std::sort(series.begin(), series.end());
        return series.empty() ? 0.0 : series[series.size() / 2];
    };
    if (!values[0].empty())
        Log("GPU stock TAA: %.3f ms (%zu passes)\n", median(0), values[0].size());
    if (!values[1].empty())
        Log("GPU %s: passthrough/blur %.3f ms, dense motion and barriers %.3f ms, NGX %.3f ms (%zu passes)\n",
            mode->label, median(1), median(2), median(3), values[1].size());
}
