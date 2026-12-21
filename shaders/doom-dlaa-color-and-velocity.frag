#version 450
#extension GL_GOOGLE_include_directive : require

#ifdef TEMPORAL_COMPUTE
layout(local_size_x=8, local_size_y=8) in;
layout(set=0,binding=8,rg16f) uniform writeonly image2D velocityTarget;
#else
layout(location = 0) out vec4 sceneFallback;
layout(location = 1) out vec2 blurMetadata;
#endif

layout(set = 0, binding = 0, std140) uniform Frame {
    vec4 texelSize;
    vec4 previousW;
    vec4 previousX;
    vec4 previousY;
    vec4 pixelToViewport;
    vec4 unused[8];
    vec4 blur;
} frame;

layout(set = 0, binding = 1, std140) uniform Camera {
    vec4 projectionDepth;
    vec4 topLeft;
    vec4 topRight;
    vec4 scale;
    vec4 bottomLeft;
    vec4 bottomRight;
    vec4 origin;
} camera;

layout(set = 0, binding = 2) uniform sampler2D sceneDepth;
layout(set = 0, binding = 3) uniform sampler2D objectMotion;
layout(set = 0, binding = 4) uniform sampler2D sceneColor;

#include "view-grid.glsl"
void main()
{
    ivec2 size = textureSize(sceneDepth, 0);
    ivec2 valid = renderSize(size, camera.scale.xy);
#ifdef TEMPORAL_COMPUTE
    ivec2 outputPixel = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(outputPixel, imageSize(velocityTarget)))) return;
    ivec2 center = renderPixel((vec2(outputPixel)+0.5) / vec2(size), valid);
#else
    ivec2 center = renderPixel(gl_FragCoord.xy / vec2(size), valid);
    // This color attachment is subsequently replaced by the HDR resolve.
    sceneFallback = vec4(texelFetch(sceneColor, center, 0).rgb, 0.0);
#endif
    const ivec2 offsets[4] = ivec2[4](ivec2(-1), ivec2(1,-1), ivec2(-1,1), ivec2(1));
    float nearest = 2.0;
    ivec2 pixel = center;
    for (int i = 0; i < 4; ++i) {
        ivec2 p = clamp(center + offsets[i], ivec2(0), valid - 1);
        float d = texelFetch(sceneDepth, p, 0).r;
        if (d < nearest) { nearest = d; pixel = p; }
    }
    float z = sceneZ(nearest, camera.projectionDepth);
    float speed = length(displayVelocity(pixel, z));
    vec2 metadata = vec2(1.0 / max(speed, 1.0 / 65504.0), z);
#ifdef TEMPORAL_COMPUTE
    imageStore(velocityTarget,outputPixel,vec4(metadata,0,0));
#else
    blurMetadata = metadata;
#endif
}
