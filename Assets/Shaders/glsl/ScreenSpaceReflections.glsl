--Fragment

// Copyright (c) 2026 DIVIDE-Studio

// Diagnostic: rejects NaN/Inf history samples and marks them in the SSR debug view (red: colour, blue: blend).
// Leave disabled; fix NaN/Inf sources where they are produced.
//#define DEBUG_NAN_VALUES

#include "utility.frag"
#include "sceneData.cmn"
#include "iblComposition.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texDepth;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texNormal;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_3) uniform sampler2D texPreviousDepth;

// A projection matrix that maps to pixel coordinates (not [-1, +1] normalized device coordinates)
#define projToPixel PushData0
#define projectionMatrix PushData1

uniform mat4 invProjectionMatrix;
uniform mat4 invViewMatrix;
uniform mat4 previousProjectionMatrix;
uniform mat4 previousViewProjectionMatrix;
uniform uint previousDepthValid = 0u;
uniform vec2 _zPlanes;
uniform vec2 screenDimensions;
uniform uint maxScreenMips = 5u;
// Set from Configuration::Rendering::PostFX::SSR by SSRPreRenderOperator::parametersChanged. No defaults here:
// a second copy of the values only drifts from the configuration.
uniform float maxSteps;
uniform float binarySearchIterations;
uniform float jitterAmount;
uniform float maxDistance;
uniform float stride;
uniform float zThickness;
uniform float strideZCutoff;
uniform float screenEdgeFadeStart;
uniform float eyeFadeStart;
uniform float eyeFadeEnd;


layout(location = 0) out vec4 _colourOut;

// An attached node covers whatever is behind it, however close that is
float HistoryDistance(in float depth)
{
    return IsViewAttached(depth, previousProjectionMatrix) ? 0.f : ViewDistanceFromDepth(depth, previousProjectionMatrix);
}

bool SamplePreviousFrame(in vec2 uv, in float expectedDepth, in float lod, out vec3 colour, inout float confidence)
{
    if (previousDepthValid == 0u) {
        return false;
    }

    const ivec2 size = textureSize(texPreviousDepth, 0);
    const ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    const float previousDepth = texelFetch(texPreviousDepth, texel, 0).r;
    if (IS_SKY_DEPTH(previousDepth) || IsViewAttached(previousDepth, previousProjectionMatrix)) {
        return false;
    }

    const float expectedViewDepth = ViewDistanceFromDepth(expectedDepth, previousProjectionMatrix);
    const float storedViewDepth = ViewDistanceFromDepth(previousDepth, previousProjectionMatrix);
    const float depthTolerance = max(0.05f, expectedViewDepth * 0.01f);
    if (!(expectedViewDepth > 0.f && abs(storedViewDepth - expectedViewDepth) <= depthTolerance))
    {
        return false;
    }

    const vec4 hitColour = texelFetch(texScreen, texel, 0);
    if (IsDebugPixel(hitColour.a))
    {
        return false;
    }

    colour = textureLod(texScreen, uv, lod).rgb;
    if (lod > 1.f)
    {
        // Use the exact texel that passed the depth test. Even there, MSAA can resolve a background
        // depth with a mix of background and foreground colour, so check for a nearer silhouette.
        const vec4 distances = vec4(
            HistoryDistance(textureLodOffset(texPreviousDepth, uv, 0.f, ivec2(-1, 0)).r),
            HistoryDistance(textureLodOffset(texPreviousDepth, uv, 0.f, ivec2( 1, 0)).r),
            HistoryDistance(textureLodOffset(texPreviousDepth, uv, 0.f, ivec2(0, -1)).r),
            HistoryDistance(textureLodOffset(texPreviousDepth, uv, 0.f, ivec2(0,  1)).r));
        const float foregroundGap = getSSRForegroundGap(storedViewDepth, distances, texel, size);
        confidence *= getSSRHistoryConfidence(Luminance(hitColour.rgb), Luminance(colour), lod, foregroundGap / depthTolerance);
    }
    return true;
}

#define DistanceSquared(A, B) dot((A-B),(A-B))

float SceneDepth(in vec4 pqk, in bool permute)
{
    const vec2 uv = clamp((permute ? pqk.yx : pqk.xy) / screenDimensions, 0.f, 1.f);
    return textureLod(texDepth, uv, 0.f).r;
}

const float DEPTH_PRECISION_BIAS = 1.0001f; // Keeps a ray that skims its own surface from counting as behind it

// pqk holds the ray's pixel position (possibly permuted), its homogeneous camera-space z and 1/w.
bool IsBehindScene(in vec4 pqk, in bool permute, out float sceneZ)
{
    const float sceneDepth = SceneDepth(pqk, permute);
    sceneZ = -ViewDistanceFromDepth(sceneDepth, projectionMatrix);
    return !IS_SKY_DEPTH(sceneDepth) && !IsViewAttached(sceneDepth, projectionMatrix) && pqk.z / pqk.w <= sceneZ * DEPTH_PRECISION_BIAS;
}

float PixelWorldSize(in float viewDistance)
{
    const float unitsPerPixel = 2.f / (abs(projectionMatrix[1][1]) * screenDimensions.y);
    return projectionMatrix[3][3] == 0.f ? viewDistance * unitsPerPixel : unitsPerPixel;
}

float NeighbourDistance(in ivec2 texel, in ivec2 size, in float centreDistance)
{
    const float depth = texelFetch(texDepth, clamp(texel, ivec2(0), size - 1), 0).r;
    // An attached node is no part of the surface, so it adds no step
    return IsViewAttached(depth, projectionMatrix) ? centreDistance : ViewDistanceFromDepth(depth, projectionMatrix);
}

// The change in view distance across the depth texel at an unpermuted pixel position
float SurfaceStep(in vec2 pixel, in float centreDistance)
{
    const ivec2 size = textureSize(texDepth, 0);
    const ivec2 texel = clamp(ivec2(pixel / screenDimensions * vec2(size)), ivec2(0), size - 1);
    return getSSRSurfaceStep(centreDistance, vec4(NeighbourDistance(texel + ivec2(-1,  0), size, centreDistance),
                                                  NeighbourDistance(texel + ivec2( 1,  0), size, centreDistance),
                                                  NeighbourDistance(texel + ivec2( 0, -1), size, centreDistance),
                                                  NeighbourDistance(texel + ivec2( 0,  1), size, centreDistance)));
}

float HitConfidence(in float bracketStartZ, in float bracketEndZ, in float sceneZAtEnd, in float surfaceStep)
{
    const float minSurfaceSlope = 8.f; // Pixel widths of depth per pixel, for surfaces that SurfaceStep understates
    return getSSRHitConfidence(sceneZAtEnd - bracketEndZ,
                               abs(bracketEndZ - bracketStartZ),
                               surfaceStep,
                               PixelWorldSize(-sceneZAtEnd) * minSurfaceSlope,
                               zThickness);
}

// Fades a hit on a feature thinner than one stride: whether a stride finds it depends on the jitter, which leaves teeth.
float StrideCoverage(in vec4 hitPQK, in vec4 dPQK, in float maxStrides, in float surfaceStep, in bool permute)
{
    const float sampleCount = 4.f;
    const float stepAllowance = min(surfaceStep, 0.5f * zThickness); // As in getSSRHitConfidence

    float covered = 0.f;
    for (float i = 1.f; i <= sampleCount; ++i) {
        const vec4 pqk = hitPQK + dPQK * min(i / sampleCount, maxStrides);
        const float sceneDepth = SceneDepth(pqk, permute);
        const float viewDistance = ViewDistanceFromDepth(sceneDepth, projectionMatrix);
        // The step allows for the depth buffer's staircase
        const bool behind = !IS_SKY_DEPTH(sceneDepth) && pqk.z / pqk.w <= stepAllowance - viewDistance * DEPTH_PRECISION_BIAS;
        // An attached node hides the feature there, which is no sign of its end
        covered += behind || IsViewAttached(sceneDepth, projectionMatrix) ? 1.f : 0.f;
    }
    return smoothstep(0.5f, 1.f, covered / sampleCount);
}

//ref: http://casual-effects.blogspot.com/2014/08/screen-space-ray-tracing.html
//ref: https://github.com/theFrenchDutch/synthese_image/blob/5fb8264447f555a4b498a125f931060302345839/Shaders/deferred_SSR.glsl
bool FindSSRHit(in vec3 csOrig,       // Camera-space ray origin, which must be within the view volume
                in vec3 csDir,        // Unit length camera-space ray direction
                in float jitter,      // Number between 0 and 1 for how far to bump the ray in stride units to conceal banding artifacts
                out vec2 hitPixel,    // Pixel coordinates of the first intersection with the scene
                out vec3 hitPoint,    // Camera space location of the ray hit
                out float hitConfidence, // 1 for a ray that stops at the surface, falling to 0 for one that passes behind it
                out float iterations)
{
    // Clip to the near plane
    const float rayLength = ((csOrig.z + csDir.z * maxDistance) > -_zPlanes.x)
                                     ? (-_zPlanes.x - csOrig.z) / csDir.z
                                     : maxDistance;
    hitPixel = vec2(0.f);
    hitPoint = csOrig;
    hitConfidence = 0.f;
    iterations = 0.f;
    if (rayLength <= 0.f) {
        return false;
    }

    const vec3 csEndPoint = csOrig + csDir * rayLength;

    // Project into homogeneous clip space
    const vec4 H0 = projToPixel * vec4(csOrig, 1.f);
    const vec4 H1 = projToPixel * vec4(csEndPoint, 1.f);
    float k0 = 1.f / H0.w, k1 = 1.f / H1.w;

    // The interpolated homogeneous version of the camera-space points  
    vec3 Q0 = csOrig * k0, Q1 = csEndPoint * k1;

    // Screen-space endpoints
    vec2 P0 = H0.xy * k0, P1 = H1.xy * k1;

    // If the line is degenerate, make it cover at least one pixel
    // to avoid handling zero-pixel extent as a special case later
    P1 += vec2((DistanceSquared(P0, P1) < 0.0001f) ? 0.01f : 0.f);
    vec2 delta = P1 - P0;

    // Permute so that the primary iteration is in x to collapse
    // all quadrant-specific DDA cases later
    bool permute = false;
    if (abs(delta.x) < abs(delta.y)) {
        // This is a more-vertical line
        permute = true;
        delta = delta.yx;
        P0 = P0.yx;
        P1 = P1.yx;
    }

    const float stepDir = sign(delta.x);
    const float invdx = stepDir / delta.x;

    // Track the derivatives of Q and k
    vec3  dQ = (Q1 - Q0) * invdx;
    float dk = (k1 - k0) * invdx;
    vec2  dP = vec2(stepDir, delta.y * invdx);

    const float strideScaler = 1.f - min(1.f, -csOrig.z / strideZCutoff);
    const float pixelStride = 1.f + strideScaler * stride;

    // Scale derivatives by the desired pixel stride, keeping at least one
    // segment of short rays after applying the jitter.
    dP *= pixelStride; dQ *= pixelStride; dk *= pixelStride;
    const float jitterSteps = clamp(jitter, 0.f, max(0.f, abs(delta.x) / pixelStride - 1.f));
    P0 += dP * jitterSteps; Q0 += dQ * jitterSteps; k0 += dk * jitterSteps;

    // Adjust end condition for iteration direction
    const float end = P1.x * stepDir;

    const vec2 pixelStart = permute ? P0.yx : P0.xy;
    const vec2 pixelStep = permute ? dP.yx : dP.xy;
    const vec2 startUV = pixelStart / screenDimensions;
    if (!IsInScreenRect(startUV)) {
        return false;
    }
    float progressLimit = (end - P0.x * stepDir) / pixelStride;
    for (int axis = 0; axis < 2; ++axis) {
        if (pixelStep[axis] > 0.f) {
            progressLimit = min(progressLimit, (screenDimensions[axis] - pixelStart[axis]) / pixelStep[axis]);
        } else if (pixelStep[axis] < 0.f) {
            progressLimit = min(progressLimit, -pixelStart[axis] / pixelStep[axis]);
        }
    }

    // March in strides until one ends behind the scene, then narrow that stride down to the crossing.
    // A ray deeper behind a surface than zThickness is assumed to have room to pass behind it and marches on.
    // The first stride that qualifies decides the result: searching on after a rejected crossing finds hits
    // that depend on where the strides happen to land, which shows up as noise.
    vec4 pqk = vec4(P0, Q0.z, k0);
    const vec4 dPQK = vec4(dP, dQ.z, dk);
    float progress = 0.f;
    vec4 lower = pqk;
    float lowerProgress = 0.f;
    float upperSceneZ = 0.f;
    bool intersect = false;
    for (float i = 0.f; i < maxSteps && !intersect; ++i) {
        const float stepFraction = min(1.f, progressLimit - progress);
        if (stepFraction <= 0.f) {
            break;
        }

        const vec4 next = pqk + dPQK * stepFraction;
        intersect = IsBehindScene(next, permute, upperSceneZ) &&
                    max(pqk.z / pqk.w, next.z / next.w) >= upperSceneZ - zThickness;
        lower = pqk;
        lowerProgress = progress;
        pqk = next;
        progress += stepFraction;
        iterations += 1.f;
    }

    if (intersect) {
        // Binary search refinement: the upper end stays behind the scene.
        if (pixelStride > 1.f) {
            vec4 upper = pqk;
            float upperProgress = progress;
            for (float j = 0.f; j < binarySearchIterations; ++j) {
                const vec4 midpoint = (lower + upper) * 0.5f;
                const float midpointProgress = (lowerProgress + upperProgress) * 0.5f;
                float midpointSceneZ = 0.f;
                if (IsBehindScene(midpoint, permute, midpointSceneZ)) {
                    upper = midpoint;
                    upperProgress = midpointProgress;
                    upperSceneZ = midpointSceneZ;
                } else {
                    lower = midpoint;
                    lowerProgress = midpointProgress;
                }
            }
            pqk = upper;
            progress = upperProgress;
        }

        const float surfaceStep = SurfaceStep(permute ? pqk.yx : pqk.xy, -upperSceneZ);
        hitConfidence = HitConfidence(lower.z / lower.w, pqk.z / pqk.w, upperSceneZ, surfaceStep);
        if (hitConfidence > 0.f) {
            hitConfidence *= StrideCoverage(pqk, dPQK, progressLimit - progress, surfaceStep, permute);
        }
        intersect = hitConfidence > 0.f;
    }

    hitPixel = (permute ? pqk.yx : pqk.xy) / screenDimensions;
    Q0.xy += dQ.xy * progress;
    Q0.z = pqk.z;
    hitPoint = Q0 / pqk.w;
    
    return intersect;
}

float ComputeBlendFactorForIntersection(in float iterationCount,
                                        in vec2 hitPixel,
                                        in vec3 hitPoint,
                                        in vec3 vsRayOrigin,
                                        in vec3 vsRayDirection)
{
    float alpha = 1.f;
    {// Fade ray hits that approach the maximum iterations
        alpha *= 1.f - pow(iterationCount / maxSteps, 8.f);
    }
    {// Fade ray hits that approach the screen edge
        const float screenFade = clamp(screenEdgeFadeStart, 0.f, 1.f);

        const vec2 hitPixelNDC = 2.f * hitPixel - 1.f;
        const float maxDimension = min(1.f, max(abs(hitPixelNDC.x), abs(hitPixelNDC.y)));
        alpha *= screenFade < 1.f
            ? 1.f - (max(0.f, maxDimension - screenFade) / (1.f - screenFade))
            : (maxDimension < 1.f ? 1.f : 0.f);
    }
    {// Fade ray hits based on how much they face the camera
        if (eyeFadeEnd > eyeFadeStart) {
            const float eyeDirection = clamp(vsRayDirection.z, eyeFadeStart, eyeFadeEnd);
            alpha *= 1.f - ((eyeDirection - eyeFadeStart) / (eyeFadeEnd - eyeFadeStart));
        } else {
            alpha *= vsRayDirection.z < eyeFadeStart ? 1.f : 0.f;
        }
    }
    {// Fade ray hits that approach the maximum distance. A reflection does not get dimmer with distance before that.
        alpha *= 1.f - smoothstep(0.8f * maxDistance, maxDistance, distance(vsRayOrigin, hitPoint));
    }

    return alpha;
}

bool PreviousFrameUV(in vec4 clip, out vec2 uv) {
    uv = vec2(0.f);
    if (!(clip.w > 0.f)) {
        return false;
    }
    const vec3 ndc = clip.xyz / clip.w;
    uv = 0.5f * ndc.xy + 0.5f;
    return IsInFrustum(vec3(uv, ndc.z));
}

vec3 CameraIncidentDirection(in vec3 viewPosition) {
    return projectionMatrix[3][3] == 0.f ? normalize(viewPosition) : vec3(0.f, 0.f, -1.f);
}

void main() {
    float reflBlend = 0.f;
    vec3 ambientReflected = vec3(0.f);

    if (dvd_MaterialDebugFlag == DEBUG_NONE ||
        dvd_MaterialDebugFlag == DEBUG_SSR ||
        dvd_MaterialDebugFlag == DEBUG_SSR_BLEND)
    {
        const float depth = textureLod(texDepth, VAR._texCoord, 0.f).r;
        if (!IS_SKY_DEPTH(depth) && !IsViewAttached(depth, projectionMatrix)) {
            const vec3 dataIn = textureLod(texNormal, VAR._texCoord, 0.f).rgb;
            const float roughness = dataIn.b;
            // The material pass gives the hit no weight on a rough surface, so its ray is not worth marching.
            if (getSSRWeight(1.f, roughness) > 0.f)
            {
                const vec3 vsNormal = normalize(unpackNormal(dataIn.rg));
                const vec3 vsPos = ViewSpacePos(VAR._texCoord, depth, invProjectionMatrix);
                const vec3 vsRayDir = CameraIncidentDirection(vsPos);
                const vec3 vsReflect = reflect(vsRayDir, vsNormal);
                const vec2 uv2 = VAR._texCoord * screenDimensions;
                const float jitter = mod((uv2.x + uv2.y) * 0.25f, 1.f);

                vec2 hitPixel = vec2(0.f);
                vec3 hitPoint = vec3(0.f);
                float hitConfidence = 0.f;
                float iterations = 0;
                if (FindSSRHit(vsPos, vsReflect, jitter * jitterAmount, hitPixel, hitPoint, hitConfidence, iterations)) {
                    const ivec2 depthSize = textureSize(texDepth, 0);
                    const ivec2 hitTexel = clamp(ivec2(hitPixel * vec2(depthSize)), ivec2(0), depthSize - 1);
                    const float hitDepth = texelFetch(texDepth, hitTexel, 0).r;
                    const vec2 hitUV = (vec2(hitTexel) + 0.5f) / vec2(depthSize);
                    const vec4 hitWorld = invViewMatrix * vec4(ViewSpacePos(hitUV, hitDepth, invProjectionMatrix), 1.f);
                    const vec4 prevClip = previousViewProjectionMatrix * hitWorld;
                    vec2 prevUV;
                    // The depth slab also accepts a ray that slips behind a visible surface. That surface faces the
                    // camera, away from the ray, so it cannot be what the ray would really reach. Confidence ramps up
                    // with how squarely the surface faces the ray, so a silhouette fades out instead of flickering.
                    const vec3 vsHitNormal = normalize(unpackNormal(textureLod(texNormal, hitUV, 0.f).rg));
                    const float hitFacing = -dot(vsHitNormal, vsReflect);
                    vec3 ssr;
                    if (!IS_SKY_DEPTH(hitDepth) && hitFacing > 0.f &&
                        PreviousFrameUV(prevClip, prevUV) &&
                        SamplePreviousFrame(prevUV, prevClip.z / prevClip.w, roughness * maxScreenMips, ssr, hitConfidence))
                    {
                        // The material pass applies this confidence to the unweighted colour.
                        const float blend = ComputeBlendFactorForIntersection(iterations, hitPixel, hitPoint, vsPos, vsReflect) *
                                            smoothstep(0.f, 0.1f, hitFacing) * hitConfidence;
                        ambientReflected = ssr;
                        reflBlend = blend;
#if defined(DEBUG_NAN_VALUES)
                        // The lit result is copied to SCREEN_PREV and sampled here next frame, so one NaN/Inf would
                        // self-sustain: rough surfaces sample coarse mips and reflect their own black pixels forever.
                        const bool badBlend = !IsFinite(blend);
                        const bool badColour = !IsFinite(ssr);
                        if (badBlend || badColour)
                        {
                            ambientReflected = dvd_MaterialDebugFlag == DEBUG_SSR
                                             ? (badColour ? vec3(1.f, 0.f, 0.f) : vec3(0.f, 0.f, 1.f))
                                             : vec3(0.f);
                            reflBlend = dvd_MaterialDebugFlag == DEBUG_SSR ? 1.f : 0.f;
                        }
#endif //DEBUG_NAN_VALUES
                    }
                }
            }
        }
    }

    _colourOut = vec4(ambientReflected, reflBlend);
}
