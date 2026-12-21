struct FgCompositorCapture
{
    ResolveSnapshot readback;
    VkCommandBuffer command{};
    VkImage output{};
    VkQueue submittedQueue{};
    std::array<uint32_t, 5> header{};

    void Reset()
    {
        readback.Release();
        command = VK_NULL_HANDLE;
        output = VK_NULL_HANDLE;
        submittedQueue = VK_NULL_HANDLE;
    }

    void Record(VkCommandBuffer buffer, const Bindings &bound, VkExtent2D extent, const FgDisplayInputs *prepared)
    {
        constexpr wchar_t request[] = L"capture-fg-compositor.request";
        if (!traceFgCompositor || command || !extent.width || !extent.height ||
            GetFileAttributesW(request) == INVALID_FILE_ATTRIBUTES)
            return;
        std::array<const VkImageViewCreateInfo *, 5> inputs{};
        const size_t count = prepared ? 5 : 3;
        std::array<VkImageViewCreateInfo, 2> preparedViews{};
        for (size_t index = 0; index < count; ++index)
        {
            if (prepared && index < preparedViews.size())
            {
                const auto &target = prepared->targets[index];
                auto &view = preparedViews[index];
                view.image = target.image;
                view.format = target.format;
                view.subresourceRange = colorRange;
                inputs[index] = &view;
                continue;
            }
            const auto view = views.find(bound[index < 3 ? index + 2 : index - 1].imageView);
            if (view == views.end())
                return;
            inputs[index] = &view->second;
            if (index != 2)
            {
                const auto description = images.find(view->second.image);
                if (description == images.end() || !(description->second.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
                    description->second.extent.width != extent.width || description->second.extent.height != extent.height)
                    return;
            }
        }
        if (!fgAcquiredTokens.count(inputs[2]->image) || !streamline.compositorReadbackAvailable)
            return;
        DeleteFileW(request);
        if (!readback.Allocate(extent, {extent.width, extent.height * (static_cast<uint32_t>(count) - 1)}))
        {
            readback.Release();
            Log("Frame Generation compositor: readback allocation failed\n");
            return;
        }
        command = buffer;
        output = inputs[2]->image;
        header = {extent.width, extent.height, static_cast<uint32_t>(inputs[0]->format),
            static_cast<uint32_t>(inputs[1]->format), static_cast<uint32_t>(streamline.presentationFormat)};
        constexpr auto transfer = VK_PIPELINE_STAGE_TRANSFER_BIT;
        constexpr auto all = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        const auto copyImage = VulkanProc<PFN_vkCmdCopyImageToBuffer>("vkCmdCopyImageToBuffer");
        for (size_t index = 0; index < count; ++index)
        {
            const auto &view = *inputs[index];
            const auto layout = prepared && index < preparedViews.size() ?
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : bound[index < 3 ? index + 2 : index - 1].imageLayout;
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, view.subresourceRange.baseMipLevel,
                1, view.subresourceRange.baseArrayLayer, 1};
            TransitionImage(buffer, view.image, range, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, all, transfer);
            VkBufferImageCopy copy{};
            copy.bufferOffset = readback.InputBytes() * index;
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, range.baseMipLevel, range.baseArrayLayer, 1};
            copy.imageExtent = {extent.width, extent.height, 1};
            copyImage(buffer, view.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
            TransitionImage(buffer, view.image, range, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, layout,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, transfer, all);
        }
        const VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
        VulkanProc<PFN_vkCmdPipelineBarrier>("vkCmdPipelineBarrier")(buffer, transfer, VK_PIPELINE_STAGE_HOST_BIT,
            0, 1, &host, 0, nullptr, 0, nullptr);
    }

    void Save()
    {
        const auto bytes = readback.InputBytes() + readback.OutputBytes();
        void *contents = nullptr;
        if (VulkanProc<PFN_vkQueueWaitIdle>("vkQueueWaitIdle")(submittedQueue) == VK_SUCCESS &&
            VulkanProc<PFN_vkMapMemory>("vkMapMemory")(ngxDevice, readback.memory, 0, bytes, 0, &contents) == VK_SUCCESS)
        {
            if (auto *file = std::fopen("fg-compositor-frame.bin", "wb"))
            {
                const bool written = std::fwrite(header.data(), sizeof(uint32_t), header.size(), file) == header.size() &&
                    std::fwrite(contents, 1, static_cast<size_t>(bytes), file) == bytes;
                std::fclose(file);
                if (written)
                    Log("Captured same-frame scene, UI and final color at %u x %u, formats %u/%u/%u\n",
                        header[0], header[1], header[2], header[3], header[4]);
            }
            VulkanProc<PFN_vkUnmapMemory>("vkUnmapMemory")(ngxDevice, readback.memory);
        }
        Reset();
    }
};

FgCompositorCapture fgCompositorCapture;
