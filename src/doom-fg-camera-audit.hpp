using CameraUniform = std::array<std::array<float, 4>, 7>;

float ReprojectionError(const sl::float4x4 &matrix, const CameraUniform &camera,
    const std::array<std::array<float, 4>, 4> &frame, VkExtent2D output)
{
    float sum = 0.0f;
    const auto interpolate = [](float a, float b, float t) { return a + t * (b - a); };
    for (const float u : {0.2f, 0.5f, 0.8f})
    {
        for (const float v : {0.25f, 0.5f, 0.75f})
        {
            for (const float z : {0.1f, 0.7f, 0.95f})
            {
                const float linearDepth = camera[0][3] / (z + camera[0][2]);
                std::array<float, 4> world{0, 0, 0, 1};
                for (size_t axis = 0; axis < 3; ++axis)
                {
                    const float top = interpolate(camera[1][axis], camera[2][axis], u);
                    const float bottom = interpolate(camera[4][axis], camera[5][axis], u);
                    world[axis] = camera[6][axis] + linearDepth * interpolate(top, bottom, v);
                }
                std::array<float, 4> previousClip{};
                const float currentClip[]{2.0f * u - 1.0f, 1.0f - 2.0f * v, z, 1.0f};
                float previousW = 0.0f, previousX = 0.0f, previousY = 0.0f;
                for (size_t index = 0; index < 4; ++index)
                {
                    previousW += world[index] * frame[1][index];
                    previousX += world[index] * frame[2][index];
                    previousY += world[index] * frame[3][index];
                    const auto &row = matrix[index];
                    previousClip[0] += currentClip[index] * row.x;
                    previousClip[1] += currentClip[index] * row.y;
                    previousClip[2] += currentClip[index] * row.z;
                    previousClip[3] += currentClip[index] * row.w;
                }
                if (std::abs(previousW) < 0.001f || std::abs(previousClip[3]) < 0.001f)
                    return -1.0f;
                const float x = (0.5f + 0.5f * previousClip[0] / previousClip[3] - previousX / previousW) * output.width;
                const float y = (0.5f - 0.5f * previousClip[1] / previousClip[3] - previousY / previousW) * output.height;
                sum += x * x + y * y;
            }
        }
    }
    return std::sqrt(sum / 27.0f);
}

void AuditFgCamera(const sl::Constants &values, const CommandState &state, const DescriptorData &bound,
    const CameraUniform &camera, const FrameGenerationCamera &history, const sl::float4x4 &current, const sl::float4x4 &poseEstimate)
{
    static const bool enabled = [] {
        wchar_t value[2]{};
        return GetEnvironmentVariableW(L"DOOM_PROBE_FG_CAMERA_AUDIT", value, 2) == 1 && value[0] == L'1';
    }();
    if (!enabled)
        return;
    std::array<std::array<float, 4>, 4> frame{};
    const auto *uniform = MappedUniform(state, bound, sizeof(frame));
    if (!uniform)
        return;
    std::memcpy(frame.data(), uniform, sizeof(frame));
    static unsigned sample = 0;
    const unsigned index = ++sample;
    const auto &forward = current[2];
    const auto &previous = history.valid ? history.viewToWorld[2] : forward;
    const float alignment = forward.x * previous.x + forward.y * previous.y + forward.z * previous.z;
    if (values.reset != sl::eTrue && index > 10 && index % 30 != 0 && !(alignment < 0.99998f && index % 3 == 0))
        return;
    const float actualUpAlignment = values.cameraUp.x * (camera[1][0] - camera[4][0]) +
        values.cameraUp.y * (camera[1][1] - camera[4][1]) + values.cameraUp.z * (camera[1][2] - camera[4][2]);
    const float angle = std::acos(std::clamp(alignment, -1.0f, 1.0f)) * 57.295779513f;
    Log("FG camera audit %u: turn %.4f deg, engine vs. SDK %.3f px, before %.3f px, up alignment %.3f, projection %.4f %.4f, "
        "viewport %.5f %.5f %.5f %.5f, reset %d\n", index, angle,
        ReprojectionError(values.clipToPrevClip, camera, frame, state.extent),
        ReprojectionError(poseEstimate, camera, frame, state.extent), actualUpAlignment,
        state.stableProjection[0], state.stableProjection[5], camera[3][0], camera[3][1],
        camera[3][2], camera[3][3], values.reset == sl::eTrue);
}
