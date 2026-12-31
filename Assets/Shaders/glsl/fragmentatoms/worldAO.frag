// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _WORLD_AO_FRAG_
#define _WORLD_AO_FRAG_

#include "shadowUtils.frag"
#include "shadowStrength.cmn"

#if !defined(DISABLE_WORLD_AO)
// One layer per level, finest first: top-down depth of the static scene around the camera.
DESCRIPTOR_SET_RESOURCE(PER_FRAME, WORLD_AO) uniform sampler2DArray    worldAODepthMaps;

// Interpolates sky visibility instead of depth: a depth blended across a roof edge belongs to neither side.
// Blends are written as A + (B - A) * T so that equal inputs give exactly that value: open ground reads exactly 1.
float sampleWorldAOLevel(in int level, in vec2 uv, in float depth)
{
    const vec2 texel = uv * WORLD_AO_RESOLUTION - 0.5f;
    const vec2 base = floor(texel);
    const vec2 f = texel - base;
    // Gathered at the corner the four texels share, so the footprint always matches the weights. Order: (0,1) (1,1) (1,0) (0,0).
    const vec4 depths = LIGHT_DEPTH_FROM_DEVICE(textureGather(worldAODepthMaps, vec3((base + 1.f) / WORLD_AO_RESOLUTION, level)));
    const vec4 visible = step(vec4(depth), depths);
    const vec2 rows = visible.wx + (visible.zy - visible.wx) * f.x;
    return rows.x + (rows.y - rows.x) * f.y;
}

// 1 where nothing static stands between probe and the sky straight above it, 0 where something does.
// depthBias is in metres: positive values let a surface see past geometry that sits just above it.
float worldAOSkyVisibility( in vec3 probe, in float depthBias )
{
    // Coarsest level first, each finer one laid over it. Every level is sampled and nothing branches: in the alpha-tested
    // tree pass a branch per level cost several times what the fetch it skipped did.
    // Past the last level nothing is known, which counts as open sky.
    float visibility = 1.f;
    float coarseCoverage = 1.f;
    for (int level = WORLD_AO_LEVEL_COUNT - 1; level >= 0; --level)
    {
        const vec2 details = dvd_WorldAOLevelDetails[level].xy;
        const vec3 coords = (dvd_WorldAOVPMatrix[level] * vec4(probe, 1.f)).xyz;
        const vec2 fromCentre = abs(coords.xy - 0.5f) * 2.f;
        const float edge = max(fromCentre.x, fromCentre.y);
        // The coarsest level ends at its border, the others hand over before theirs. An unrendered level takes no part.
        const float inside = level + 1 < WORLD_AO_LEVEL_COUNT ? WORLD_AO_FINER_WEIGHT(edge, coarseCoverage) : float(edge < 1.f);
        const float weight = details.x > 0.f ? inside : 0.f;
        if (level + 1 == WORLD_AO_LEVEL_COUNT)
        {
            coarseCoverage = weight;
        }
        // An empty texel holds the far plane. Clamp so a fragment below the mapped height range still sees past it.
        const float depth = min(coords.z - depthBias * details.y, 1.f);
        visibility += (sampleWorldAOLevel(level, coords.xy, depth) - visibility) * weight;
    }

    return visibility;
}

// 1 where nothing static stands between the fragment and the sky straight above it, 0 where something does.
float getWorldAO(in vec4 positionDx, in vec4 positionDy)
{
    // Geometric normal from the position derivatives, flipped to face the viewer. An orthographic projection
    // (w row of 0, 0, 0, 1) views along the camera's back axis instead of from its position.
    const vec3 faceCross = cross(positionDx.xyz, positionDy.xyz);
    const vec3 toViewer = dvd_ProjectionMatrix[2][3] == 0.f ? dvd_InverseViewMatrix[2].xyz : dvd_CameraPosition - VAR._vertexW.xyz;
    const vec3 faceNormal = dot(faceCross, toViewer) < 0.f ? -faceCross : faceCross;
    const vec3 normalW = faceNormal / max(length(faceNormal), 1e-20f);
    const vec3 probe = VAR._vertexW.xyz + vec3( normalW.x, 0.f, normalW.z ) * WORLD_AO_PROBE_DISTANCE;
    return worldAOSkyVisibility( probe, WORLD_AO_DEPTH_BIAS_FOR_FACING( normalW.y ) );
}
#else //DISABLE_WORLD_AO
#define worldAOSkyVisibility(PROBE, BIAS) 1.f
#define getWorldAO(DX, DY) 1.f
#endif //DISABLE_WORLD_AO

#endif //_WORLD_AO_FRAG_
