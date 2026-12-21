// All render-space inputs occupy the upper-left subrectangle of a display-size
// allocation. Never use the scissor's extra guard pixel as a valid texel.
ivec2 renderSize(ivec2 allocation, vec2 scale)
{
    return clamp(ivec2(floor(vec2(allocation) * scale + 0.5)), ivec2(1), allocation);
}

ivec2 renderPixel(vec2 displayUV, ivec2 valid)
{
    return clamp(ivec2(displayUV * vec2(valid)), ivec2(0), valid - 1);
}

float sceneZ(float depth, vec4 projection)
{
    float d = depth + projection.z;
    float z = abs(d) > 1e-8 ? projection.w / d : 65504.0;
    return clamp(z < 1.0 ? 10.0 * z : z, 0.0, 65504.0);
}

// Return current - previous in the game's render-texture UV convention.
// Use the actual depth sample's center for the ray and motion fetch.
vec2 sceneMotion(ivec2 p, float z)
{
    vec2 v = texelFetch(objectMotion, p, 0).xy;
    if (v.x >= 1.0) {
        vec2 uv = (vec2(p) + 0.5) / vec2(textureSize(sceneDepth, 0));
        vec2 pos = uv * camera.scale.zw;
        vec3 ray = mix(mix(camera.topLeft.xyz, camera.topRight.xyz, pos.x),
                       mix(camera.bottomLeft.xyz, camera.bottomRight.xyz, pos.x), pos.y);
        vec4 world = vec4(camera.origin.xyz + ray * z, 1.0);
        float w = dot(frame.previousW, world);
        if (abs(w) <= 1e-8) return vec2(0);
        vec2 prev = vec2(dot(frame.previousX, world), dot(frame.previousY, world)) / w;
        v = uv - prev * camera.scale.xy;
    }
    return any(isnan(v)) || any(isinf(v)) ? vec2(0) : v;
}

#ifndef DENSE_MOTION
// Convert to the output grid once, before the camera shutter and speed cap.
// Both the per-pixel inverse length and the tile maximum use this same metric.
vec2 displayVelocity(ivec2 p, float z)
{
    vec2 v = sceneMotion(p, z) * camera.scale.zw * frame.blur.z;
    float speed = length(v);
    if (speed > 0.0) v *= clamp(frame.blur.w / speed, 0.0, 1.0);
    return v * frame.blur.xy;
}
#endif
