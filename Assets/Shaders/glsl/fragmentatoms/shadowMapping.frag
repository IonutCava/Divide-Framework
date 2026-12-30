// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _SHADOW_MAPPING_FRAG_
#define _SHADOW_MAPPING_FRAG_

DESCRIPTOR_SET_RESOURCE(PER_FRAME, SHADOW_LAYERED) uniform sampler2DArray    layeredDepthMaps;

#include "shadowUtils.frag"
#include "shadowStrength.cmn"
#include "spotShadowProjection.cmn"
#include "csmShadow.cmn"
#include "softShadows.cmn"
#include "viewAttachment.cmn"

float shadowClearance()
{
    return VAR._viewAttached != 0u ? VIEW_ATTACHED_SHADOW_CLEARANCE : 0.f;
}

float chebyshevUpperBound( in vec2 moments, in float distance, in float minVariance )
{
    // Compute and clamp minimum variance to avoid numeric issues that may occur during filtering
    const float variance = max( moments.y - Squared( moments.x ), minVariance );
    // Compute probabilistic upper bound.
    const float mD = moments.x - distance;

    const float p_max = variance / (variance + Squared( mD ));

    // Reduce light bleed
    const float p = SHADOW_REDUCE_LIGHT_BLEED( p_max, dvd_LightBleedBias );

    return max( p, (distance <= moments.x ? 1.f : 0.f) );
}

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

#if !defined(DISABLE_SHADOW_MAPPING)

#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
DESCRIPTOR_SET_RESOURCE(PER_FRAME, SHADOW_SINGLE) uniform sampler2DArray    singleDepthMaps;
#endif //DISABLE_SHADOW_MAPPING_SPOT

#if !defined(DISABLE_SHADOW_MAPPING_POINT)
DESCRIPTOR_SET_RESOURCE(PER_FRAME, SHADOW_CUBE) uniform samplerCubeArray  cubeDepthMaps;
#endif //DISABLE_SHADOW_MAPPING_POINT

#if !defined(DISABLE_SHADOW_MAPPING_CSM)
// Mip-filtered moments over the pixel's footprint, widened to at least widthUV along each of its principal axes
// (eigenvectors of [a b; b c]) so anisotropic filtering never narrows the requested width on the minor axis.
vec2 sampleMomentsOverWidth(in vec3 coords, in vec2 uvDx, in vec2 uvDy, in float widthUV, out bool widened)
{
    const float a = uvDx.x * uvDx.x + uvDy.x * uvDy.x;
    const float b = uvDx.x * uvDx.y + uvDy.x * uvDy.y;
    const float c = uvDx.y * uvDx.y + uvDy.y * uvDy.y;
    const float halfTrace = 0.5f * (a + c);
    const float axisSpread = sqrt(Squared(0.5f * (a - c)) + b * b);
    const float minorSq = halfTrace - axisSpread;
    const float widthSq = Squared(widthUV);
    widened = widthSq > minorSq;
    if (!widened)
    {
        return textureGrad(layeredDepthMaps, coords, uvDx, uvDy).rg;
    }

    const float majorSq = halfTrace + axisSpread;
    const vec2 majorVector = a >= c ? vec2(majorSq - c, b) : vec2(b, majorSq - a);
    const float majorLengthSq = dot(majorVector, majorVector);
    const vec2 majorAxis = majorLengthSq > 0.f ? majorVector * inversesqrt(majorLengthSq) : vec2(1.f, 0.f);
    const vec2 minorAxis = vec2(-majorAxis.y, majorAxis.x);
    return textureGrad(layeredDepthMaps, coords, majorAxis * sqrt(max(majorSq, widthSq)), minorAxis * widthUV).rg;
}

// Places under a wide filter, in filter widths from its centre
const vec2 CSM_FILTER_TAP_OFFSETS[CSM_FILTER_TAPS] = vec2[](
    vec2(0.15f, 0.35f), vec2(0.35f, -0.15f), vec2(-0.15f, -0.35f), vec2(-0.35f, 0.15f)
);

// A single wide tap would magnify the texels of a coarse mip into visible blocks
vec2 sampleMomentsOverPenumbra(in vec3 coords, in vec2 uvDx, in vec2 uvDy, in float widthUV)
{
    bool widened;
    vec2 moments = vec2(0.f);
    for (int i = 0; i < CSM_FILTER_TAPS; ++i)
    {
        const vec3 tapCoords = vec3(coords.xy + CSM_FILTER_TAP_OFFSETS[i] * widthUV, coords.z);
        moments += sampleMomentsOverWidth(tapCoords, uvDx, uvDy, 0.5f * widthUV, widened);
    }
    return moments / CSM_FILTER_TAPS;
}

// Length of the pixel footprint's major axis: the one sampleMomentsOverWidth filters along.
float footprintMajorUV(in vec2 uvDx, in vec2 uvDy)
{
    const float a = uvDx.x * uvDx.x + uvDy.x * uvDy.x;
    const float b = uvDx.x * uvDx.y + uvDy.x * uvDy.y;
    const float c = uvDx.y * uvDx.y + uvDy.y * uvDy.y;
    return sqrt(0.5f * (a + c) + sqrt(Squared(0.5f * (a - c)) + b * b));
}

DESCRIPTOR_SET_RESOURCE(PER_FRAME, CSM_CASTER_DEPTH) uniform sampler2DArray layeredCasterDepths;

// Materials with transparency skip it: mostly foliage, which layers many costly fragments out in the open.
#if !defined(HAS_TRANSPARENCY)
#define CSM_CASTER_CHECK_WIDE
#endif

// The 2x2 unfiltered caster depths around a texel position: the share in front of the receiver's plane, and how far in front they lie on average
vec2 casterOcclusion(in vec2 texel, in vec2 centre, in float layer, in vec2 size, in float receiverDepth, in vec2 depthPerTexel)
{
    const vec2 base = floor(texel);
    const vec2 f = texel - base;
    // Gather at the shared corner so the texels match f despite the sampler's subtexel rounding.
    const vec4 depths = textureGather(layeredCasterDepths, vec3((base + 1.f) / size, layer), 0);
    // Gather order: (0, 1), (1, 1), (1, 0), (0, 0).
    const vec2 offset = base - centre;
    const vec4 predicted = receiverDepth + vec4(dot(depthPerTexel, offset + vec2(0.f, 1.f)),
                                                dot(depthPerTexel, offset + vec2(1.f, 1.f)),
                                                dot(depthPerTexel, offset + vec2(1.f, 0.f)),
                                                dot(depthPerTexel, offset));
    const vec4 occlusion = CSM_CASTER_OCCLUSION(predicted, depths, CSM_CASTER_DEPTH_TOLERANCE);
    const vec4 weights = vec4((1.f - f.x) * f.y, f.x * f.y, f.x * (1.f - f.y), (1.f - f.x) * (1.f - f.y));
    return vec2(dot(weights, occlusion), dot(weights, max(predicted - depths, 0.f)));
}

// Visibility bound from the unfiltered caster depths under the filter, tested against the receiver's plane.
// lightU, lightV and lightZ are the world-space gradients of the shadow map's u, v and depth.
// mean is the mean depth under the filter, after the uv it was read at. roofed is the weight of the strict check across it.
// Below fullTexels of filter width the bound holds in full: one for hard shadows, CSM_MIN_FILTER_TEXELS for soft ones.
float casterDepthBound(in vec3 coords, in float receiverDepth, in vec3 mean, in vec3 lightU, in vec3 lightV, in vec3 lightZ,
                       in vec3 normal, in float filterTexels, in float fullTexels, in float roofed)
{
    const vec2 size = vec2(textureSize(layeredCasterDepths, 0).xy);

    // Solve the receiver's plane for depth over u and v.
    const vec3 vCrossN = cross(lightV, normal);
    const vec2 depthPerTexel = vec2(dot(lightZ, vCrossN), dot(lightZ, cross(normal, lightU))) / (dot(lightU, vCrossN) * size);
    const vec2 texel = coords.xy * size - 0.5f;
    const vec2 centre = casterOcclusion(texel, texel, coords.z, size, receiverDepth, depthPerTexel);
#if defined(CSM_CASTER_CHECK_WIDE)
    vec2 casters = centre;
    for (int i = 0; i < CSM_FILTER_TAPS; ++i)
    {
        casters += casterOcclusion(texel + CSM_FILTER_TAP_OFFSETS[i] * filterTexels, texel, coords.z, size, receiverDepth, depthPerTexel);
    }
    const float placesOccluded = casters.x / (CSM_FILTER_TAPS + 1);
    const float occluded = fullTexels > 1.f ? placesOccluded : centre.x;
    const float placesBound = CSM_CASTER_WIDE_BOUND(placesOccluded);
    // Under the open sky the places may miss gaps between leaves, but those still show in the mean
    const float meanGap = CSM_CASTER_MEAN_GAP(receiverDepth, depthPerTexel, (mean.xy - coords.xy) * size, mean.z);
    const float litShare = CSM_CASTER_LIT_SHARE(meanGap, casters.x, casters.y);
    const float wideBound = mix(max(placesBound, CSM_CASTER_OPEN_BOUND(litShare)), placesBound, roofed);
#else //CSM_CASTER_CHECK_WIDE
    const float occluded = centre.x;
    const float wideBound = 1.f;
#endif //CSM_CASTER_CHECK_WIDE
    // Nearly edge-on to the light, or degenerate (NaN fails the test): leave it to the moments.
    const float slope = abs(depthPerTexel.x) + abs(depthPerTexel.y);
    return slope < CSM_CASTER_MAX_SLOPE ? mix(wideBound, CSM_CASTER_BOUND(occluded), CSM_CASTER_BOUND_WEIGHT(filterTexels, fullTexels)) : 1.f;
}

float directionalPenumbraMetres(in vec4 softness, in vec3 coords, in vec2 uvDx, in vec2 uvDy, in float receiverDepth,
                                in float depthPerMetre, in float uvPerMetre, in float maxPenumbraMetres, in float minVariance)
{
    const float searchMetres = SOFT_SHADOW_PENUMBRA_METRES(softness.x, softness.y, maxPenumbraMetres);
    bool widened;
    const vec2 moments = sampleMomentsOverWidth(coords, uvDx, uvDy, searchMetres * uvPerMetre, widened);
    const float variance = max(moments.y - Squared(moments.x), minVariance);
    const float blockerDepth = SOFT_SHADOW_BLOCKER_DISTANCE(moments.x, variance, receiverDepth, minVariance);
    float blockerMetres = min(blockerDepth / depthPerMetre, softness.y);
    // Depths behind the receiver can drive the search mean up to the receiver and inflate V / d.
    // Where variance dominates, check for a nearer blocker in the pixel's own footprint.
    const float gap = receiverDepth - moments.x;
    if (widened && blockerDepth > 0.f && variance > Squared(gap))
    {
        const vec2 localMoments = textureGrad(layeredDepthMaps, coords, uvDx, uvDy).rg;
        const float localVariance = max(localMoments.y - Squared(localMoments.x), minVariance);
        const float localDepth = SOFT_SHADOW_BLOCKER_DISTANCE(localMoments.x, localVariance, receiverDepth, minVariance);
        if (localDepth > 0.f)
        {
            const float limitMetres = SOFT_SHADOW_LOCAL_LIMIT(blockerMetres, localDepth / depthPerMetre, gap / depthPerMetre);
            const float localVisibility = localVariance / (localVariance + Squared(receiverDepth - localMoments.x));
            const float weight = SOFT_SHADOW_LOCAL_WEIGHT(localVisibility);
            blockerMetres = mix(blockerMetres, limitMetres, CSM_BLEND_SMOOTH_WEIGHT(weight));
        }
    }
    return SOFT_SHADOW_PENUMBRA_METRES(softness.x, blockerMetres, maxPenumbraMetres);
}

// Whether the shadow map may hold this surface's own depth from behind
#if defined(HAS_TRANSPARENCY)
// A card can be two one-sided sheets, back to back
#define SHADOW_RECEIVER_IS_TWO_SIDED true
#elif defined(_NODE_BUFFERED_INPUT_CMN_)
#define SHADOW_RECEIVER_IS_TWO_SIDED dvd_IsDoubleSided(dvd_Materials[MATERIAL_IDX])
#else //HAS_TRANSPARENCY
#define SHADOW_RECEIVER_IS_TWO_SIDED false
#endif //HAS_TRANSPARENCY

// The receiver's face normal, on the side that keeps the lookup clear of the receiver's own depth
vec3 shadowReceiverNormal(in vec3 normalWV, in vec3 lightTravel, in vec3 positionDx, in vec3 positionDy)
{
    const vec3 faceCross = cross(positionDx, positionDy);
    const vec3 face = faceCross * inversesqrt(max(dot(faceCross, faceCross), 1e-30f));
    const vec3 shading = mat3(dvd_InverseViewMatrix) * normalWV;
    return CSM_RECEIVER_NORMAL(SHADOW_RECEIVER_IS_TWO_SIDED, face, shading, lightTravel);
}

bool sampleDirectionalShadow(in CSMShadowProperties properties, in int split, in float TanAcosNdotL,
                             in float referenceGradientSq, in vec3 normal, in vec4 positionDx, in vec4 positionDy,
                             in float maxPenumbraMetres, in float roofed, out float visibility, out float penumbraMetres)
{
    penumbraMetres = 0.f;
    const mat4 lightVP = properties.dvd_shadowLightVP[split];
    const vec4 sc = lightVP * VAR._vertexW;
    const vec3 shadowCoord = Homogenize(sc);

    if (IsInFrustum(shadowCoord))
    {
        const vec4 crtDetails = properties.dvd_shadowLightDetails;
        // Preserve cascade 0's world-space variance and bias in this orthographic depth range.
        const vec3 depthGradient = vec3(lightVP[0].z, lightVP[1].z, lightVP[2].z);
        const float scaleSq = CSM_DEPTH_SCALE_SQUARED(dot(depthGradient, depthGradient), referenceGradientSq);
        const float baseBias = clamp(crtDetails.z * TanAcosNdotL, 0.f, 0.00001f);
        const float bias = CSM_DEPTH_BIAS_FOR_SCALE(baseBias, sqrt(scaleSq));
        const float currentDepth = shadowCoord.z - bias - shadowClearance() * sqrt(dot(depthGradient, depthGradient));
        const vec4 scDx = lightVP * positionDx;
        const vec4 scDy = lightVP * positionDy;
        const vec2 uvDx = (scDx.xy - shadowCoord.xy * scDx.w) / sc.w;
        const vec2 uvDy = (scDy.xy - shadowCoord.xy * scDy.w) / sc.w;
        // Move the lookup off the receiver's own surface
        const vec3 lightU = vec3(lightVP[0].x, lightVP[1].x, lightVP[2].x);
        const vec3 lightV = vec3(lightVP[0].y, lightVP[1].y, lightVP[2].y);
        const float uvPerMetre = length(lightU);
        // The caster depths are an attachment of the same render target, so their texels are the same size
        const float resolution = float(textureSize(layeredDepthMaps, 0).x);
        const vec3 offset = normal * CSM_RECEIVER_OFFSET_TEXELS(dot(normal, properties.dvd_shadowLightDirection.xyz)) / (uvPerMetre * resolution);
        const vec3 lookupOffset = vec3(dot(lightU, offset), dot(lightV, offset), dot(depthGradient, offset));
        const vec3 coords = vec3(shadowCoord.xy + lookupOffset.xy * CSM_MOMENTS_OFFSET_SCALE, crtDetails.y + split);
        const float receiverDepth = currentDepth + lookupOffset.z * CSM_MOMENTS_OFFSET_SCALE;
        const float minVariance = CSM_MIN_VARIANCE_FOR_SCALE(dvd_MinVariance, scaleSq);
        const vec4 softness = properties.dvd_shadowLightSoftness;
        // The moments' filter width along its major axis, which the caster depths must cover.
        float filterUV = footprintMajorUV(uvDx, uvDy);
        float fullTexels = 1.f;
        vec2 moments;
        if (maxPenumbraMetres > 0.f)
        {
            penumbraMetres = directionalPenumbraMetres(softness, coords, uvDx, uvDy, receiverDepth, sqrt(dot(depthGradient, depthGradient)),
                                                       uvPerMetre, maxPenumbraMetres, minVariance);
            const float widthUV = max(penumbraMetres * uvPerMetre, CSM_MIN_FILTER_TEXELS / resolution);
            moments = sampleMomentsOverPenumbra(coords, uvDx, uvDy, widthUV);
            filterUV = max(filterUV, widthUV);
            fullTexels = CSM_MIN_FILTER_TEXELS;
        }
        else
        {
            moments = textureGrad(layeredDepthMaps, coords, uvDx, uvDy).rg;
        }
        visibility = chebyshevUpperBound(moments, receiverDepth, minVariance);
        // softness.w = 1 once the blur has written the caster depths. Uniform per light.
        if (softness.w > 0.f)
        {
            const vec3 casterCoords = vec3(shadowCoord.xy + lookupOffset.xy, coords.z);
            visibility = min(visibility, casterDepthBound(casterCoords, currentDepth + lookupOffset.z, vec3(coords.xy, moments.x),
                                                          lightU, lightV, depthGradient, normal, filterUV * resolution, fullTexels, roofed));
        }
        return true;
    }

    visibility = 1.f;
    return false;
}
#endif // !DISABLE_SHADOW_MAPPING_CSM

#if !defined(DISABLE_SHADOW_MAPPING_CSM)
// Visibility of an arbitrary world-space point (e.g. a raymarch sample): no surface normal, derivatives or cascade blending.
float getVolumeShadowDirectional(in int shadowIndex, in vec3 positionW)
{
    const float viewDepth = dot(dvd_CSMCameraViewDepthRow, vec4(positionW, 1.f));
    for (int split = 0; split < MAX_CSM_SPLITS_PER_LIGHT; ++split)
    {
        const float splitEnd = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightPosition[split].w;
        if (splitEnd > 0.f && viewDepth > -splitEnd)
        {
            const mat4 lightVP = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightVP[split];
            const vec3 shadowCoord = Homogenize(lightVP * vec4(positionW, 1.f));
            if (!IsInFrustum(shadowCoord))
            {
                return 1.f;
            }

            const vec4 crtDetails = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightDetails;
            const vec3 depthGradient = vec3(lightVP[0].z, lightVP[1].z, lightVP[2].z);
            const mat4 referenceVP = dvd_CSMShadowTransforms[shadowIndex].dvd_shadowLightVP[0];
            const vec3 referenceGradient = vec3(referenceVP[0].z, referenceVP[1].z, referenceVP[2].z);
            const float scaleSq = CSM_DEPTH_SCALE_SQUARED(dot(depthGradient, depthGradient), max(dot(referenceGradient, referenceGradient), 1e-20f));
            const float bias = CSM_DEPTH_BIAS_FOR_SCALE(crtDetails.z, sqrt(scaleSq));
            const vec2 moments = textureLod(layeredDepthMaps, vec3(shadowCoord.xy, crtDetails.y + split), 0.f).rg;
            const float visibility = chebyshevUpperBound(moments, shadowCoord.z - bias, CSM_MIN_VARIANCE_FOR_SCALE(dvd_MinVariance, scaleSq));
            return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(visibility, crtDetails.w));
        }
    }

    return 1.f;
}
#endif // !DISABLE_SHADOW_MAPPING_CSM

// penumbraFraction: penumbra width over the shared cap, comparable across cascades (SHADOW_PENUMBRA debug view).
float directionalShadowVisibility(in int shadowIndex, in float TanAcosNdotL, in vec3 normalWV, in vec4 positionDx, in vec4 positionDy, out float penumbraFraction)
{
    penumbraFraction = 0.f;
#if !defined(DISABLE_SHADOW_MAPPING_CSM)
    const CSMShadowProperties properties = dvd_CSMShadowTransforms[shadowIndex];
    const int split = getCSMSlice(properties.dvd_shadowLightPosition);
    if (split >= MAX_CSM_SPLITS_PER_LIGHT)
    {
        return 1.f;
    }

    const mat4 referenceVP = properties.dvd_shadowLightVP[0];
    const vec3 referenceGradient = vec3(referenceVP[0].z, referenceVP[1].z, referenceVP[2].z);
    const float referenceGradientSq = max(dot(referenceGradient, referenceGradient), 1e-20f);
    // Penumbra cap in metres shared by every cascade (0 if hard), computed per light on the CPU.
    const float maxPenumbraMetres = properties.dvd_shadowLightSoftness.z;
    const vec3 normal = shadowReceiverNormal(normalWV, properties.dvd_shadowLightDirection.xyz, positionDx.xyz, positionDy.xyz);
    // World AO holds no trees, so the ground below them does not count as roofed
#if defined(CSM_CASTER_CHECK_WIDE)
    const float roofed = 1.f - getWorldAO(positionDx, positionDy);
#else //CSM_CASTER_CHECK_WIDE
    const float roofed = 0.f;
#endif //CSM_CASTER_CHECK_WIDE
    float visibility;
    float penumbraMetres;
    const bool currentValid = sampleDirectionalShadow(properties, split, TanAcosNdotL, referenceGradientSq,
                                                       normal, positionDx, positionDy, maxPenumbraMetres, roofed, visibility, penumbraMetres);

    if (split + 1 < MAX_CSM_SPLITS_PER_LIGHT && properties.dvd_shadowLightPosition[split + 1].w > 0.f)
    {
        const float depth = -dot(dvd_CSMCameraViewDepthRow, VAR._vertexW) / VAR._vertexW.w;
        const float previousEnd = split > 0 ? properties.dvd_shadowLightPosition[split - 1].w : 0.f;
        const float splitEnd = properties.dvd_shadowLightPosition[split].w;
        const float blendStart = CSM_BLEND_START(previousEnd, splitEnd);
        const float linearWeight = CSM_BLEND_LINEAR_WEIGHT(depth, blendStart, splitEnd);
        if (linearWeight > 0.f)
        {
            float nextVisibility;
            float nextPenumbraMetres;
            if (sampleDirectionalShadow(properties, split + 1, TanAcosNdotL, referenceGradientSq,
                                        normal, positionDx, positionDy, maxPenumbraMetres, roofed, nextVisibility, nextPenumbraMetres))
            {
                const float weight = CSM_BLEND_SMOOTH_WEIGHT(linearWeight);
                visibility = currentValid ? mix(visibility, nextVisibility, weight) : nextVisibility;
                penumbraMetres = currentValid ? mix(penumbraMetres, nextPenumbraMetres, weight) : nextPenumbraMetres;
            }
        }
    }

    penumbraFraction = maxPenumbraMetres > 0.f ? penumbraMetres / maxPenumbraMetres : 0.f;
    return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(visibility, properties.dvd_shadowLightDetails.w));
#else
    return 1.f;
#endif // !DISABLE_SHADOW_MAPPING_CSM
}

float getShadowMultiplierDirectional(in int shadowIndex, in float TanAcosNdotL, in vec3 normalWV, in vec4 positionDx, in vec4 positionDy)
{
    float penumbraFraction;
    return directionalShadowVisibility(shadowIndex, TanAcosNdotL, normalWV, positionDx, positionDy, penumbraFraction);
}

#if !defined(DISABLE_SHADOW_MAPPING_POINT) || !defined(DISABLE_SHADOW_MAPPING_SPOT)
struct LocalShadow
{
    vec3 ray;
    float farPlane;
    vec4 details;
    vec3 planeNormal;
    float pixelWidthSq;
    float bias;
    int spotIndex;
};

// Project a tap onto the receiver plane before comparing radial distances. Face-local
// cube offsets would rotate the kernel abruptly where the dominant axis changes.
vec2 localShadowTap(in LocalShadow shadow, in vec3 offset, out float depth, out float reliability)
{
    const vec3 ray = shadow.ray + offset;
    const float plane = dot(shadow.planeNormal, shadow.ray);
    const float denom = dot(shadow.planeNormal, ray);
    // Near a grazing receiver a neighbouring ray can miss the plane entirely.
    // Reject unreliable intersections instead of comparing at an invented distance.
    const float t = abs(denom) > 1e-3f * abs(plane) ? plane / denom : 0.f;
    reliability = 1.f - smoothstep(0.35f, 0.5f, abs(t - 1.f));
    if (reliability <= 0.f)
    {
        depth = -1.f;
        return vec2(1.f);
    }
    depth = length(ray) * t / shadow.farPlane - shadow.bias;
#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
    if (shadow.spotIndex >= 0)
    {
        const mat4 vp = dvd_SpotShadowTransforms[shadow.spotIndex].dvd_shadowLightVP;
        const vec4 sc = vp * (VAR._vertexW + vec4(offset, 0.f));
        if (!SPOT_SHADOW_INSIDE_FRUSTUM(sc.x, sc.y, sc.z, sc.w))
        {
            depth = -1.f;
            return vec2(1.f);
        }
        return textureLod(singleDepthMaps, vec3(sc.xy / sc.w, shadow.details.y), 0.f).rg;
    }
#endif
#if !defined(DISABLE_SHADOW_MAPPING_POINT)
    return textureLod(cubeDepthMaps, vec4(ray, shadow.details.y), 0.f).rg;
#else
    return vec2(1.f);
#endif
}

// A moving camera should see the same pattern on a static receiver. Project
// onto oblique axes so floors and walls both vary in two dimensions.
vec4 localShadowNoise(in vec3 position, in float pixelWidthSq)
{
    const float octave = LOCAL_SHADOW_OCTAVE(pixelWidthSq);
    const vec3 anchor = LOCAL_SHADOW_ANCHOR(position, octave);
    const vec4 wave = vec4(dot(anchor, vec3( 0.19f, 0.11f, 0.13f)),
                           dot(anchor, vec3(-0.11f, 0.19f, 0.17f)),
                           dot(anchor, vec3(-0.10f, 0.07f, 0.14f)),
                           dot(anchor, vec3( 0.09f, 0.13f, 0.05f)));
    return LOCAL_SHADOW_NOISE(wave, octave);
}

vec3 localDiscTangent(in vec3 axis, in int spotIndex)
{
#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
    if (spotIndex >= 0)
    {
        // Remove the texture bias to recover the camera right axis across the entire cone.
        const vec3 right = (vec4(1.f, 0.f, 0.f, -0.5f) * dvd_SpotShadowTransforms[spotIndex].dvd_shadowLightVP).xyz;
        return normalize(cross(axis, right));
    }
#endif
    // Rotate -Y onto the ray. The only singularity is directly above the source.
    // Rationalise 1 / (1 - y) near +Y to avoid cancellation.
    const float k = axis.y > 0.f ? (1.f + axis.y) / max(dot(axis.xz, axis.xz), 1e-20f) : 1.f / (1.f - axis.y);
    return vec3(1.f - axis.x * axis.x * k, axis.x, -axis.x * axis.z * k);
}

float localShadowBound(in float mean, in float variance, in float depth, in float depthStep)
{
    const float delta = LOCAL_SHADOW_DELTA(mean, depth, depthStep);
    const float bound = variance / (variance + Squared(delta));
    return SHADOW_REDUCE_LIGHT_BLEED(bound, dvd_LightBleedBias);
}

#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS) && !defined(OIT_PASS) && !defined(TRANSPARENCY_PASS) && !defined(ALPHA_TEST_PASS)
#define LOCAL_SHADOW_CONTACT_TRACE

// Return the displacement from the fetched caster to the query, in world space.
// Depth belongs to the texel centre even when the projected ray crosses a pixel edge.
float localCaster(in vec4 clip, in vec3 point, out vec3 normal, out vec3 displacement)
{
    normal = displacement = vec3(0.f);
    if (clip.w <= 0.f || clip.z < 0.f || clip.z >= clip.w)
    {
        return 0.f;
    }
    const vec2 size = vec2(textureSize(texSceneNormals, 0));
    const vec2 pixel = (clip.xy * (0.5f / clip.w) + 0.5f) * size;
    const vec2 border = min(pixel, size - pixel);
    const float edge = min(border.x, border.y);
    if (edge <= 0.f)
    {
        return 0.f;
    }
    const vec4 data = texelFetch(texSceneNormals, ivec2(pixel), 0);
    if (data.a <= 0.f)
    {
        return 0.f;
    }
    const vec2 focal = vec2(dvd_ProjectionMatrix[0][0], dvd_ProjectionMatrix[1][1]) * size * 0.5f;
    const vec2 offset = LOCAL_SHADOW_TEXEL_OFFSET(pixel, data.a, focal);
    normal = mat3(dvd_InverseViewMatrix) * unpackNormal(data.xy);
    displacement = (point - dvd_CameraPosition) * ((clip.w - data.a) / clip.w)
                 + mat3(dvd_InverseViewMatrix) * vec3(offset, 0.f);
    return smoothstep(0.f, 4.f, edge);
}

// A central shadow map stores only the first blocker seen from the light.
// Search from the receiver for a second surface hidden behind that blocker.
vec4 localContactPlane(in LocalShadow shadow, in float gap, in float receiver, out float confidence)
{
    const vec3 stepWorld = -shadow.ray * (gap / (8.f * receiver));
    const vec4 origin = dvd_ViewProjectionMatrix * VAR._vertexW;
    const vec4 stride = dvd_ViewProjectionMatrix * vec4(stepWorld, 0.f);
    const vec3 receiverNormal = shadow.planeNormal * inversesqrt(max(dot(shadow.planeNormal, shadow.planeNormal), 1e-30f));
    vec4 plane = vec4(0.f);
    confidence = 0.f;
    for (int i = 1; i <= 5; ++i)
    {
        const vec4 clip = origin + float(i) * stride;
        const vec3 offset = float(i) * stepWorld;
        vec3 n;
        vec3 displacement;
        const float coverage = localCaster(clip, VAR._vertexW.xyz + offset, n, displacement);
        // A tilted shading normal on the receiver can look like a second wall.
        // Test separation from the geometric plane, allowing for half-float depth storage.
        const vec3 toReceiver = displacement - offset;
        const float separation = abs(dot(toReceiver, receiverNormal));
        const float distinct = smoothstep(0.0005f * origin.w, 0.001f * origin.w, separation);
        const float distance = dot(toReceiver, n);
        const float stepDepth = -dot(stepWorld, n);
        if (distance > 0.f && stepDepth > 0.f && coverage > 0.f)
        {
            // Measure penetration in light-ray steps. View depth alone grows arbitrarily
            // large at grazing angles even when the same wall crosses the segment.
            const float crossing = distance / stepDepth;
            const float penetration = float(i) - crossing;
            // A foreshortened face may fall entirely between probes. Admit the preceding
            // probe, then fade to the shadow map as the face disappears from view.
            const float facing = (dot(dvd_CameraPosition - VAR._vertexW.xyz, n) + distance) / origin.w;
            const float foreshortening = 1.f - smoothstep(0.25f, 0.5f, facing);
            const float support = smoothstep(-0.03f - foreshortening, 0.03f, penetration) * (1.f - smoothstep(1.f, 1.5f, penetration));
            const float weight = coverage * distinct * support * (1.f - smoothstep(0.45f, 0.7f, crossing / 8.f))
                                 * smoothstep(0.02f, 0.205f, facing);
            if (weight > confidence)
            {
                plane = vec4(n, distance);
                confidence = weight;
            }
        }
    }
    return plane;
}

// A plane alone extends beyond the wall. Require visible caster depth at
// the intersection with this particular point on the emitter.
float localContactOcclusion(in vec4 plane, in vec3 ray, in float pixelWidth, in vec3 offset)
{
    const float denom = dot(ray + offset, plane.xyz);
    const float distance = plane.w + dot(offset, plane.xyz);
    if (distance <= 0.f || distance >= denom)
    {
        return 0.f;
    }
    const vec3 point = VAR._vertexW.xyz + offset - (ray + offset) * (distance / denom);
    const vec4 clip = dvd_ViewProjectionMatrix * vec4(point, 1.f);
    vec3 n;
    vec3 displacement;
    const float coverage = localCaster(clip, point, n, displacement);
    const float agreement = smoothstep(0.995f, 0.9999f, dot(n, plane.xyz));
    const float error = abs(dot(displacement, plane.xyz));
    return coverage * agreement * (1.f - smoothstep(pixelWidth, 2.5f * pixelWidth, error));
}
#endif

float localShadowVisibility(in LocalShadow shadow, in vec2 centre, in vec3 halfU, in vec3 halfV,
                            in vec3 dx, in vec3 dy)
{
    const float receiver = length(shadow.ray) / shadow.farPlane;
    const float depth = receiver - shadow.bias;
    // Near grazing incidence the footprint spans real depth variation even on a flat
    // receiver. Retain the original variance and floor there to avoid self-shadowing.
    const float normalSq = dot(shadow.planeNormal, shadow.planeNormal);
    const float cosineSq = Squared(dot(shadow.ray, shadow.planeNormal)) / max(normalSq * dot(shadow.ray, shadow.ray), 1e-30f);
#if defined(PREFILTERED_SPOT_SHADOWS)
    // The blur mixes real depths before lookup, including at narrow contact edges.
    const bool prefiltered = shadow.spotIndex >= 0;
#else
    const bool prefiltered = false;
#endif
    const float correction = prefiltered ? 0.f : smoothstep(0.02f, 0.09f, cosineSq);
    const float depthStep = prefiltered ? 0.f : LOCAL_SHADOW_DEPTH_STEP;
    const float momentScale = LOCAL_SHADOW_MOMENT_SCALE(correction);
    const float minVariance = mix(LOCAL_SHADOW_GRAZING_VARIANCE(dvd_MinVariance), LOCAL_SHADOW_MIN_VARIANCE(receiver, dvd_MinVariance), correction);
    const float centreVariance = LOCAL_SHADOW_VARIANCE(centre.x, centre.y, momentScale, minVariance);
    const float hard = localShadowBound(centre.x, centreVariance, depth, depthStep);
    const float radius = shadow.details.x;
    if (radius <= 0.f || receiver <= 1e-6f)
    {
        return hard;
    }

    vec3 u = halfU;
    vec3 v = halfV;
    const bool rectangle = dot(u, u) > 0.f;
    if (!rectangle)
    {
        const vec3 axis = normalize(shadow.ray);
        u = localDiscTangent(axis, shadow.spotIndex) * radius;
        v = cross(axis, u);
    }

    // Search both sides of the shadow edge. Estimate each blocker separately so a
    // distant background cannot mask a foreground caster in the combined mean.
    // The corners must cover the full filter cap, even for a small source
    // close to a blocker. Keep four inner taps for narrow contact shadows.
    const float search = LOCAL_SHADOW_SEARCH(receiver, radius, shadow.farPlane);
    float gapSum = 0.f;
    float weight = 0.f;
    for (int i = 0; i < 9; ++i)
    {
        const bool corner = i % 2 == 0;
        // A disc's diagonal is one radius. A rectangle reaches its full half-extent on both axes.
        const vec2 grid = vec2(i % 3 - 1, i / 3 - 1) * (corner && !rectangle ? 0.70710678f : 1.f);
        const float offsetScale = corner ? search : min(0.5f * search, 1.f);
        float tapDepth = depth;
        float reliability = 1.f;
        vec2 moments = centre;
        if (i != 4)
        {
            moments = localShadowTap(shadow, (u * grid.x + v * grid.y) * offsetScale, tapDepth, reliability);
        }
        const float variance = LOCAL_SHADOW_VARIANCE(moments.x, moments.y, momentScale, minVariance);
        const float gap = LOCAL_SHADOW_GAP(moments.x, variance, tapDepth, minVariance);
        if (gap > 0.f)
        {
            // A neighbouring wall at a corner is only just in front of the
            // extrapolated receiver. Its shadow cannot reach back to this pixel.
            // Express off-axis gaps as a fraction of their own receiver depth
            // before combining them at the centre of the footprint.
            const float radialGap = gap * receiver / max(tapDepth + shadow.bias, 1e-6f);
            const float reach = LOCAL_SHADOW_SCALE(radialGap, receiver, radius, shadow.farPlane);
            const float proximity = i == 4 ? 1.f : smoothstep(0.35f * offsetScale, offsetScale, reach);
            const float confidence = reliability * proximity * (1.f - localShadowBound(moments.x, variance, tapDepth, depthStep));
            gapSum += radialGap * confidence;
            weight += confidence;
        }
    }
    if (weight <= 0.f)
    {
        return hard;
    }

    // Retain the nearest contact on the shadowed side of a mixed footprint.
    const float wideGap = gapSum / weight;
    const float local = LOCAL_SHADOW_GAP(centre.x, centreVariance, depth, minVariance);
    const float gap = mix(wideGap, min(wideGap, local), SOFT_SHADOW_LOCAL_WEIGHT(hard));
    const float scale = LOCAL_SHADOW_SCALE(gap, receiver, radius, shadow.farPlane);
#if defined(LOCAL_SHADOW_CONTACT_TRACE)
    const float pixelSq = max(shadow.pixelWidthSq, 1e-10f);
    const float nearWeight = LOCAL_SHADOW_CONTACT_WEIGHT(gap, receiver);
    const float traceGap = LOCAL_SHADOW_TRACE_GAP(gap, wideGap, receiver, nearWeight);
    const float width = LOCAL_SHADOW_SCALE(traceGap, receiver, radius, shadow.farPlane) * radius;
    const float support = smoothstep(pixelSq, 9.f * pixelSq, width * width);
    vec4 plane = vec4(0.f);
    float confidence = 0.f;
    float footprint = 0.f;
    if (!prefiltered && hard < 1.f && support > 0.f && dvd_ProjectionMatrix[3][3] == 0.f && VAR._viewAttached == 0u)
    {
        plane = localContactPlane(shadow, traceGap, receiver, confidence);
        // Project both distances onto the wall normal. The search range alone
        // cannot distinguish a nearby wall from an ordinary penumbra.
        const float lightDistance = max(dot(shadow.ray, plane.xyz), 1e-8f);
        confidence *= support * LOCAL_SHADOW_CONTACT_SUPPORT(hard, plane.w, lightDistance);
        // Near the wall base, displaced rays can land on the floor texel instead of
        // the caster. Collapse to the pixel centre before the footprint straddles it.
        const float span = abs(dot(dx, plane.xyz)) + abs(dot(dy, plane.xyz));
        footprint = smoothstep(0.75f, 1.5f, plane.w / max(span, 1e-8f));
    }
#endif
    float visibility = 0.f;
    float valid = 0.f;
    const vec4 noise = localShadowNoise(VAR._vertexW.xyz, shadow.pixelWidthSq);
    ivec2 gridSize = ivec2(dvd_shadowSettings.x == 16 ? 4 : 8, 4);
    if (rectangle && dot(halfV, halfV) > dot(halfU, halfU))
    {
        gridSize = gridSize.yx;
    }
    const vec2 cellSize = 2.f / vec2(gridSize);
    const int sampleCount = gridSize.x * gridSize.y;
    for (int i = 0; i < sampleCount; ++i)
    {
        const ivec2 cell = ivec2(i % gridSize.x, i / gridSize.x);
        // Irrational strides decorrelate neighbouring cells. Mirror alternate
        // shifts and fold at cell edges so a tap never jumps across its cell.
        const vec2 offset = vec2(cell) * vec2(0.41421356f, 0.61803399f) + vec2(cell.yx) * vec2(0.75487767f, 0.56984029f);
        const vec2 phase = noise.xy + mix(-noise.zw, noise.zw, vec2(cell.yx & 1));
        const vec2 jitter = LOCAL_SHADOW_WAVE(offset + phase);
        vec2 p = (vec2(cell) + jitter) * cellSize - 1.f;
        if (!rectangle)
        {
            p *= sqrt(1.f - 0.5f * p.yx * p.yx);
        }
        float tapDepth;
        float reliability;
        const vec3 sourceOffset = u * p.x + v * p.y;
        const vec2 moments = localShadowTap(shadow, sourceOffset * scale, tapDepth, reliability);
        if (tapDepth >= 0.f)
        {
            const float variance = LOCAL_SHADOW_VARIANCE(moments.x, moments.y, momentScale, minVariance);
            float sampleVisibility = localShadowBound(moments.x, variance, tapDepth, depthStep);
#if defined(LOCAL_SHADOW_CONTACT_TRACE)
            if (confidence > 0.f && sampleVisibility > 0.f)
            {
                // Odd strides visit each subpixel band once at either sample count.
                const vec2 stride = sampleCount == 16 ? vec2(7.f, 13.f) : vec2(13.f, 23.f);
                const vec2 subpixel = fract((float(i) + 0.5f) * stride / float(sampleCount)) - 0.5f;
                const vec3 receiverOffset = footprint * (dx * subpixel.x + dy * subpixel.y);
                sampleVisibility *= 1.f - confidence * localContactOcclusion(plane, shadow.ray - sourceOffset, sqrt(pixelSq), receiverOffset);
            }
#endif
            visibility += reliability * sampleVisibility;
            valid += reliability;
        }
    }
    // Normalising the gap alone would give a single marginal tap full influence.
    return valid > 0.f ? mix(hard, visibility / valid, min(valid, 1.f) * smoothstep(0.f, 1.f, weight)) : hard;
}
#endif

float getShadowMultiplierSpot(in int shadowIndex, in float TanAcosNdotL, in vec4 positionDx, in vec4 positionDy)
{
#if !defined(DISABLE_SHADOW_MAPPING_SPOT)
    const SpotShadowProperties properties = dvd_SpotShadowTransforms[shadowIndex];
    const mat4 lightVP = properties.dvd_shadowLightVP;
    const vec4 sc = lightVP * VAR._vertexW;
    if (!SPOT_SHADOW_INSIDE_FRUSTUM(sc.x, sc.y, sc.z, sc.w))
    {
        return 1.f;
    }
    const vec3 shadowCoord = sc.xyz / sc.w;
    const vec4 crtDetails = properties.dvd_shadowLightDetails;
    const vec4 scDx = lightVP * positionDx;
    const vec4 scDy = lightVP * positionDy;
    const vec2 uvDx = (scDx.xy - shadowCoord.xy * scDx.w) / sc.w;
    const vec2 uvDy = (scDy.xy - shadowCoord.xy * scDy.w) / sc.w;
    const vec2 moments = textureGrad(singleDepthMaps, vec3(shadowCoord.xy, crtDetails.y), uvDx, uvDy).rg;
    const vec4 source = properties.dvd_shadowLightPosition;
    const LocalShadow shadow = LocalShadow(VAR._vertexW.xyz - source.xyz, source.w, crtDetails, cross(positionDx.xyz, positionDy.xyz),
                                           max(dot(positionDx.xyz, positionDx.xyz), dot(positionDy.xyz, positionDy.xyz)),
                                           clamp(crtDetails.z * TanAcosNdotL, 0.f, 0.01f) + shadowClearance() / source.w, shadowIndex);
    const float ret = localShadowVisibility(shadow, moments, vec3(0.f), vec3(0.f), positionDx.xyz, positionDy.xyz);
    return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(ret, crtDetails.w));
#else
    return 1.f;
#endif
}

float getShadowMultiplierPoint(in int shadowIndex, in float TanAcosNdotL, in vec4 positionDx, in vec4 positionDy,
                               in vec3 halfU, in vec3 halfV)
{
#if !defined(DISABLE_SHADOW_MAPPING_POINT)
    const PointShadowProperties properties = dvd_PointShadowTransforms[shadowIndex];
    const vec4 crtDetails = properties.dvd_shadowLightDetails;
    const vec4 source = properties.dvd_shadowLightPosition;
    const vec3 planeNormal = cross(positionDx.xyz, positionDy.xyz);
    vec3 ray = VAR._vertexW.xyz - source.xyz;
    // At grazing incidence a rectangle can illuminate a face even when its
    // centre is coplanar. Move the lookup one cube texel onto the visible side.
    if (dot(halfU, halfU) > 0.f && crtDetails.x > 0.f)
    {
        const vec3 n = planeNormal * inversesqrt(max(dot(planeNormal, planeNormal), 1e-20f));
        const float distanceToLight = length(ray);
        const float grazing = 1.f - smoothstep(0.02f, 0.12f, abs(dot(n, ray)) / max(distanceToLight, 1e-6f));
        const float texel = 2.f * distanceToLight / float(textureSize(cubeDepthMaps, 0).x);
        ray += n * sign(dot(n, dvd_CameraPosition - VAR._vertexW.xyz)) * (grazing * texel);
    }
    const vec2 moments = textureGrad(cubeDepthMaps, vec4(ray, crtDetails.y), positionDx.xyz, positionDy.xyz).rg;
    const LocalShadow shadow = LocalShadow(ray, source.w, crtDetails, planeNormal,
                                           max(dot(positionDx.xyz, positionDx.xyz), dot(positionDy.xyz, positionDy.xyz)),
                                           clamp(crtDetails.z * TanAcosNdotL, 0.f, 0.01f) + shadowClearance() / source.w, -1);
    const float ret = localShadowVisibility(shadow, moments, halfU, halfV, positionDx.xyz, positionDy.xyz);
    return Saturate(SHADOW_VISIBILITY_WITH_STRENGTH(ret, crtDetails.w));
#else
    return 1.f;
#endif
}

#else //DISABLE_SHADOW_MAPPING

#define getCSMSlice(PROPS) 0
#define getShadowMultiplierDirectional(I, T, N, DX, DY) 1.f
#define directionalShadowVisibility(I, T, N, DX, DY, P) 1.f
#define getShadowMultiplierPoint(I, T, DX, DY, U, V) 1.f
#define getShadowMultiplierSpot(I, T, DX, DY) 1.f

#endif //DISABLE_SHADOW_MAPPING

#endif //_SHADOW_MAPPING_FRAG_
