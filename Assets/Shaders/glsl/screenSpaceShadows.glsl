--Fragment.March

// Copyright (c) 2026 DIVIDE-Studio

// Marches short rays from every visible surface towards the sun and looks for closer surfaces in the depth buffer. The rays
// spread over a small cone, so a shadow is sharpest near its caster and softens away from it.
// The pixel-space traversal follows McGuire and Mara, Efficient GPU Screen-Space Ray Tracing, JCGT 2014
// (http://jcgt.org/published/0003/04/04/). The jitter is interleaved gradient noise (Jimenez 2014).

#include "utility.frag"

#define projectionMatrix PushData0
#define directionToSun PushData1[0].xyz
#define shadowReach PushData1[0].w
#define occluderThickness PushData1[1].x
#define fadeDistance PushData1[1].y
#define shadowStrength PushData1[1].z
#define maxSampleCount PushData1[1].w
#define nearPlane PushData1[2].x
#define rayCount PushData1[2].y

// Depth difference taken for the same surface: a fixed part in metres plus a share of the view distance
#define SURFACE_BIAS_BASE 0.002f
#define SURFACE_BIAS_SLOPE 0.0008f
// Share of the reach, of the fade distance and of the screen's size over which shadows fade
#define REACH_FADE_START 0.5f
#define DISTANCE_FADE_START 0.6f
#define SCREEN_EDGE_FADE 0.04f
// Radius of the cone of rays, as a share of the distance travelled. Wider than the sun's disc, because the cards that stand in
// for grass and leaves have harder outlines than the plants do.
#define RAY_SPREAD 0.15f
#define GOLDEN_ANGLE 2.3999632f
#define GOLDEN_RATIO_FRACTION 0.6180340f

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texDepth;

// Share of the sun's light that arrives
layout(location = 0) out float _sunVisibility;

float sceneDepth(in vec2 uv, in vec2 resolution)
{
    return texelFetch(texDepth, clamp(ivec2(uv * resolution), ivec2(0), ivec2(resolution) - 1), 0).r;
}

// How far a ray has passed behind the scene. Nothing lies behind the sky, and nothing is known of the scene behind a held item.
float distanceBehind(in float depth, in float rayDistance)
{
    if (IS_SKY_DEPTH(depth))
    {
        return -rayDistance;
    }
    return IsViewAttached(depth, projectionMatrix) ? 0.f : rayDistance - ViewDistanceFromDepth(depth, projectionMatrix);
}

float interleavedGradientNoise(in vec2 pixel)
{
    return fract(52.9829189f * fract(dot(pixel, vec2(0.06711056f, 0.00583715f))));
}

vec3 viewPosition(in vec2 uv, in float viewDistance)
{
    const vec2 focal = vec2(projectionMatrix[0][0], projectionMatrix[1][1]);
    return vec3((2.f * uv - 1.f + projectionMatrix[2].xy) * viewDistance / focal, -viewDistance);
}

// The step along one axis to the neighbour that more likely belongs to the same surface: the one closer in depth. A texel in
// the outermost row or column is its own neighbour on one side. It wins that test unless the other side is exactly level, so
// it gets no normal. Neither does a texel between two held items.
vec3 surfaceStep(in vec3 position, in vec2 lower, in vec2 upper, in vec2 resolution)
{
    const float lowerDepth = sceneDepth(lower, resolution);
    const float upperDepth = sceneDepth(upper, resolution);
    const bool lowerHeld = IsViewAttached(lowerDepth, projectionMatrix);
    const bool upperHeld = IsViewAttached(upperDepth, projectionMatrix);
    if (lowerHeld && upperHeld)
    {
        return vec3(0.f);
    }
    const vec3 toLower = position - viewPosition(lower, ViewDistanceFromDepth(lowerDepth, projectionMatrix));
    const vec3 toUpper = viewPosition(upper, ViewDistanceFromDepth(upperDepth, projectionMatrix)) - position;
    return upperHeld || (!lowerHeld && abs(toLower.z) < abs(toUpper.z)) ? toLower : toUpper;
}

// The visible surface under one texel, rebuilt from the depth of the texels around it
struct Surface
{
    vec3 normal; // Points to the camera's side. Zero where the depth gives none
    float viewDistance;
    vec2 uv;
    float texelDepth; // How much the view distance changes from this texel to the next, both axes together
};

Surface rebuildSurface(in vec2 uv, in float viewDistance, in vec2 resolution)
{
    const vec2 texel = 1.f / resolution;
    const vec2 lower = max(uv - texel, 0.5f * texel);
    const vec2 upper = min(uv + texel, 1.f - 0.5f * texel);

    const vec3 position = viewPosition(uv, viewDistance);
    const vec3 horizontal = surfaceStep(position, vec2(lower.x, uv.y), vec2(upper.x, uv.y), resolution);
    const vec3 vertical = surfaceStep(position, vec2(uv.x, lower.y), vec2(uv.x, upper.y), resolution);
    const vec3 normal = cross(horizontal, vertical);
    const float towardsCamera = dot(normal, position) > 0.f ? -1.f : 1.f;

    Surface surface;
    // max() may return either argument for a NaN. Nothing relies on which: a NaN normal faces no ray and does not face the sun.
    surface.normal = normal * towardsCamera * inversesqrt(max(dot(normal, normal), 1e-30f));
    surface.viewDistance = viewDistance;
    surface.uv = uv;
    surface.texelDepth = abs(horizontal.z) + abs(vertical.z);
    return surface;
}

// How much of the light along one ray is blocked
float marchRay(in Surface surface, in vec3 direction, in float jitter, in vec2 resolution)
{
    const vec2 uv = surface.uv;
    const float viewDistance = surface.viewDistance;
    const vec2 focal = vec2(projectionMatrix[0][0], projectionMatrix[1][1]);
    const vec3 origin = viewPosition(uv, viewDistance);
    // Stop short of the near plane when the sun is behind the camera
    const float reach = direction.z > 0.f ? min(shadowReach, 0.95f * (viewDistance - nearPlane) / direction.z) : shadowReach;
    const vec3 end = origin + direction * reach;

    // Reciprocal view distance is linear on the screen
    const float invStart = 1.f / viewDistance;
    const float invEnd = -1.f / end.z;
    const vec2 uvStep = 0.5f * ((focal * end.xy + projectionMatrix[2].xy * end.z) * invEnd + 1.f) - uv;
    // Nothing is known past the edge of the screen
    const vec2 edge = vec2(uvStep.x > 0.f ? 1.f : 0.f, uvStep.y > 0.f ? 1.f : 0.f);
    const vec2 toEdge = abs(edge - uv) / max(abs(uvStep), vec2(1e-6f));
    const float limit = min(1.f, min(toEdge.x, toEdge.y));

    const float pixels = limit * length(uvStep * resolution);
    if (pixels < 1.f)
    {
        return 0.f;
    }

    const float samples = min(maxSampleCount, ceil(pixels));

    // Only a ray that has been in front of the scene can pass behind an occluder. A ray that leaves its surface on the far side
    // starts behind that surface, so thin cards lit from behind mostly do not shadow themselves.
    bool wasInFront = dot(surface.normal, direction) > MIN_FACING_COSINE;
    // A texel holds the depth at its centre, up to half a texel from the ray. A surface turned towards the sun allows for that
    // on all its rays, or open ground would shade itself: under a low sun the lower rays of the cone pass below it. On other
    // surfaces only rays that start in front do, because the depth between thin blades would hide their shadows.
    const bool facesSun = dot(surface.normal, directionToSun) > MIN_FACING_COSINE;
    const float texelBias = wasInFront || facesSun ? 0.5f * surface.texelDepth : 0.f;
    const float bias = SURFACE_BIAS_BASE + SURFACE_BIAS_SLOPE * viewDistance + texelBias;
    float previousDistance = viewDistance;
    for (float i = 0.f; i < samples; ++i)
    {
        const float s = limit * (i + jitter) / samples;
        const vec2 sampleUV = uv + uvStep * s;
        const float rayDistance = 1.f / mix(invStart, invEnd, s);
        const float behind = distanceBehind(sceneDepth(sampleUV, resolution), rayDistance);
        if (behind <= bias)
        {
            wasInFront = wasInFront || behind < -bias;
        }
        else if (wasInFront && behind < occluderThickness + abs(rayDistance - previousDistance))
        {
            const float travelled = s * invEnd * rayDistance;
            const vec2 fromEdge = min(sampleUV, 1.f - sampleUV);
            return (1.f - smoothstep(REACH_FADE_START, 1.f, travelled)) * Saturate(min(fromEdge.x, fromEdge.y) / SCREEN_EDGE_FADE);
        }
        previousDistance = rayDistance;
    }
    return 0.f;
}

float marchToSun(in vec2 uv, in float viewDistance, in vec2 resolution)
{
    const Surface surface = rebuildSurface(uv, viewDistance, resolution);
    const float jitter = interleavedGradientNoise(gl_FragCoord.xy);
    if (rayCount < 2.f)
    {
        return marchRay(surface, directionToSun, jitter, resolution);
    }

    // Rays sit on a golden angle spiral that every pixel turns differently
    const float turn = TWO_M_PI * interleavedGradientNoise(gl_FragCoord.yx + 47.f);
    const vec3 side = normalize(cross(directionToSun, abs(directionToSun.y) < 0.9f ? vec3(0.f, 1.f, 0.f) : vec3(1.f, 0.f, 0.f)));
    const vec3 up = cross(side, directionToSun);
    float blocked = 0.f;
    for (float ray = 0.f; ray < rayCount; ++ray)
    {
        const float radius = RAY_SPREAD * sqrt((ray + 0.5f) / rayCount);
        const float angle = turn + ray * GOLDEN_ANGLE;
        const vec3 direction = normalize(directionToSun + radius * (cos(angle) * side + sin(angle) * up));
        blocked += marchRay(surface, direction, fract(jitter + ray * GOLDEN_RATIO_FRACTION), resolution);
    }
    return blocked / rayCount;
}

void main()
{
    _sunVisibility = 1.f;

    const vec2 resolution = vec2(textureSize(texDepth, 0));
    const float depth = texelFetch(texDepth, ivec2(gl_FragCoord.xy), 0).r;
    if (IS_SKY_DEPTH(depth) || IsViewAttached(depth, projectionMatrix))
    {
        return;
    }
    const float viewDistance = ViewDistanceFromDepth(depth, projectionMatrix);
    if (viewDistance >= fadeDistance)
    {
        return;
    }

    const float fade = 1.f - smoothstep(DISTANCE_FADE_START * fadeDistance, fadeDistance, viewDistance);
    _sunVisibility = 1.f - shadowStrength * fade * marchToSun(VAR._texCoord, viewDistance, resolution);
}

--Fragment.Filter

// The march's jitter covers its whole range within any 3x3 pixels, so averaging that many turns the noise into a soft edge

#include "utility.frag"

#define projectionMatrix PushData0

// Depth difference at which a neighbour no longer counts as the same surface: a fixed part in metres plus a share of the view distance
#define SAME_SURFACE_BASE 0.03f
#define SAME_SURFACE_SLOPE 0.02f

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texDepth;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texMarch;

// Green: share of the sun's light that arrives. Red belongs to SSAO and is masked out.
layout(location = 0) out vec2 _sunVisibility;

void main()
{
    const ivec2 centre = ivec2(gl_FragCoord.xy);
    const ivec2 last = textureSize(texDepth, 0) - 1;
    const float depth = texelFetch(texDepth, centre, 0).r;
    if (IsViewAttached(depth, projectionMatrix))
    {
        _sunVisibility = vec2(1.f);
        return;
    }
    const float viewDistance = ViewDistanceFromDepth(depth, projectionMatrix);
    const float invTolerance = 1.f / (SAME_SURFACE_BASE + SAME_SURFACE_SLOPE * viewDistance);

    float sum = 0.f;
    float weights = 0.f;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const ivec2 texel = clamp(centre + ivec2(x, y), ivec2(0), last);
            const float texelDepth = texelFetch(texDepth, texel, 0).r;
            const float difference = ViewDistanceFromDepth(texelDepth, projectionMatrix) - viewDistance;
            const float weight = IsViewAttached(texelDepth, projectionMatrix) ? 0.f : max(1.f - abs(difference) * invTolerance, 0.f);
            sum += weight * texelFetch(texMarch, texel, 0).r;
            weights += weight;
        }
    }
    // The centre always counts in full
    _sunVisibility = vec2(1.f, sum / weights);
}
