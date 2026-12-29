-- Fragment

#include "utility.frag"
#include "sceneData.cmn"
#include "overlayAlpha.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texDepth;

#define VOLUME_VEC4_COUNT 5
#define SHAPE_BOX 0
// The first metre of air never bends, so things held close stay still. Matches Config::HeatHaze::MIN_SHIFT_DISTANCE
#define MIN_SHIFT_DISTANCE 1.f
#define MAX_SCREEN_SHIFT 0.05f
#define SCREEN_EDGE_FADE 0.05f

uniform mat4 projectionMatrix;
uniform mat4 invProjectionMatrix;
uniform mat4 invViewMatrix;
uniform vec4 volumes[VOLUMES_VEC4_COUNT]; // Matches HeatHaze::VolumeGPU
uniform vec4 viewParams; // x = volume count, yz = projection scale

layout(location = 0) out vec4 _colourOut;

vec3 ViewDirection(in vec2 uv)
{
    return normalize(ViewSpacePos(uv, DEPTH_NEAR, invProjectionMatrix));
}

// True if none of the texels that a filtered read at uv blends is an overlay, a held item or closer than minDistance
bool IsBackground(in vec2 uv, in float minDistance)
{
    const vec4 depths = textureGather(texDepth, uv);
    const float nearest = DEPTH_NEAREST(DEPTH_NEAREST(depths.x, depths.y), DEPTH_NEAREST(depths.z, depths.w));
    const vec4 alphas = textureGather(texScreen, uv, 3);
    return !IsViewAttached(nearest, projectionMatrix) &&
           ViewDistanceFromDepth(nearest, projectionMatrix) > minDistance * abs(ViewDirection(uv).z) &&
           !IsOverlay(max(max(alphas.x, alphas.y), max(alphas.z, alphas.w)));
}

// Ref: "Hash Functions for GPU Rendering", Jarzynski and Olano, JCGT 2020 (pcg3d)
vec2 Hash(in ivec3 cell)
{
    uvec3 v = uvec3(cell) * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    return vec2(v.xy >> 16u) * (2.f / 65535.f) - 1.f;
}

vec2 ValueNoise(in vec3 position)
{
    const vec3 base = floor(position);
    const ivec3 cell = ivec3(base);
    const vec3 f = position - base;
    const vec3 w = f * f * (3.f - 2.f * f);

    const vec2 z0 = mix(mix(Hash(cell), Hash(cell + ivec3(1, 0, 0)), w.x),
                        mix(Hash(cell + ivec3(0, 1, 0)), Hash(cell + ivec3(1, 1, 0)), w.x), w.y);
    const vec2 z1 = mix(mix(Hash(cell + ivec3(0, 0, 1)), Hash(cell + ivec3(1, 0, 1)), w.x),
                        mix(Hash(cell + ivec3(0, 1, 1)), Hash(cell + ivec3(1, 1, 1)), w.x), w.y);
    return mix(z0, z1, w.z);
}

vec2 Ripples(in vec3 position, in float rise)
{
    const vec3 stretch = vec3(1.f, 0.5f, 1.f);
    const vec2 broad = ValueNoise((position - vec3(0.f, rise, 0.f)) * stretch);
    const vec2 fine  = ValueNoise((position - vec3(0.f, rise * 1.6f, 0.f)) * stretch * 2.1f + 17.f);
    return broad * 0.7f + fine * 0.3f;
}

// Start and end distance of the ray inside a unit box or sphere. Empty if end <= start
vec2 IntersectVolume(in vec3 origin, in vec3 ray, in bool isBox)
{
    if (isBox)
    {
        const vec3 invRay = 1.f / mix(ray, vec3(1e-7f), lessThan(abs(ray), vec3(1e-7f)));
        const vec3 a = (-1.f - origin) * invRay;
        const vec3 b = ( 1.f - origin) * invRay;
        const vec3 near = min(a, b);
        const vec3 far = max(a, b);
        return vec2(max(max(near.x, near.y), near.z), min(min(far.x, far.y), far.z));
    }

    const float rayLengthSq = dot(ray, ray);
    const float closest = -dot(origin, ray) / rayLengthSq;
    const vec3 closestPoint = origin + ray * closest;
    const float halfChordSq = (1.f - dot(closestPoint, closestPoint)) / rayLengthSq;
    const float halfChord = halfChordSq > 0.f ? sqrt(halfChordSq) : 0.f;
    return vec2(closest - halfChord, closest + halfChord);
}

void main()
{
    const vec2 uv = VAR._texCoord;
    const vec4 screenColour = texelFetch(texScreen, ivec2(gl_FragCoord.xy), 0);
    _colourOut = screenColour;

    const float depth = texelFetch(texDepth, ivec2(gl_FragCoord.xy), 0).r;
    if (IsOverlay(screenColour.a) || IsViewAttached(depth, projectionMatrix))
    {
        return;
    }

    const vec3 viewDirection = ViewDirection(uv);
    const float sceneDistance = ViewDistanceFromDepth(depth, projectionMatrix) / abs(viewDirection.z);
    const vec3 ray = mat3(invViewMatrix) * viewDirection;
    const float time = float(dvd_GameTimeMS) * 0.001f;

    vec2 shift = vec2(0.f);
    float farthestEntry = 0.f;

    const int volumeCount = int(viewParams.x);
    for (int i = 0; i < volumeCount; ++i)
    {
        const int base = i * VOLUME_VEC4_COUNT;
        const vec4 rowX = volumes[base + 0];
        const vec4 rowY = volumes[base + 1];
        const vec4 rowZ = volumes[base + 2];
        const vec4 halfExtentsAndShape = volumes[base + 3];
        const vec4 params = volumes[base + 4]; // x = strength, y = speed, z = 1 / ripple size, w = edge softness

        const vec3 localOrigin = vec3(rowX.w, rowY.w, rowZ.w);
        const vec3 localRay = vec3(dot(rowX.xyz, ray), dot(rowY.xyz, ray), dot(rowZ.xyz, ray));
        const bool isBox = int(halfExtentsAndShape.w) == SHAPE_BOX;

        const vec2 span = IntersectVolume(localOrigin, localRay, isBox);
        const float entry = max(span.x, MIN_SHIFT_DISTANCE);
        const float exit = min(span.y, sceneDistance);
        if (exit <= entry)
        {
            continue;
        }

        const float middle = 0.5f * (entry + exit);
        const vec3 local = localOrigin + localRay * middle;
        const float depthInside = isBox ? 1.f - max(max(abs(local.x), abs(local.y)), abs(local.z)) : 1.f - length(local);

        // Taken from the whole span, so the pattern does not jump where the background's depth does
        const vec3 rippleLocal = localOrigin + localRay * 0.5f * (entry + max(span.y, entry));
        const vec3 halfExtents = halfExtentsAndShape.xyz;
        const float largestExtent = max(max(halfExtents.x, halfExtents.y), halfExtents.z);

        // Things just behind the hot air shift less than things far behind it
        const float behind = Saturate((sceneDistance - middle) / largestExtent);
        const float weight = smoothstep(0.f, params.w, depthInside) * behind * params.x / middle;

        shift += Ripples(rippleLocal * halfExtents * params.z, time * params.y * params.z) * weight;
        if (weight > 0.f)
        {
            farthestEntry = max(farthestEntry, entry);
        }
    }

    const vec2 edge = min(uv, 1.f - uv) / SCREEN_EDGE_FADE;
    shift *= 0.5f * viewParams.yz * Saturate(min(edge.x, edge.y));
    if (dot(shift, shift) == 0.f)
    {
        return;
    }

    const vec2 shiftedUV = uv + clamp(shift, vec2(-MAX_SCREEN_SHIFT), vec2(MAX_SCREEN_SHIFT));
    if (IsBackground(shiftedUV, farthestEntry))
    {
        _colourOut.rgb = textureLod(texScreen, shiftedUV, 0.f).rgb;
    }
}
