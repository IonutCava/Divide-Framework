-- Vertex

// Copyright (c) 2026 DIVIDE-Studio

#include "nodeBufferedInput.cmn"

layout(location = ATTRIB_POSITION) in vec3 quadPosition;
layout(location = ATTRIB_NORMAL) in vec4 particlePositionSize;
layout(location = ATTRIB_COLOR) in vec4 instanceColour;
layout(location = ATTRIB_FREE_START) out vec4 particleColour;
// xyz = base of the flame volume, w = its radius
layout(location = ATTRIB_FREE_START + 1) flat out vec4 flameBase;

// Above 0, instanceColour holds the velocity (128 = at rest) and the age instead of a colour
#define dvd_TravelPerStep PushData0[1].x
// Above 0, each particle is a ray-marched flame this tall
#define dvd_FlameHeight PushData0[1].w
#define dvd_ColourStart PushData0[2]
#define dvd_ColourEnd PushData0[3]

void main()
{
    ComputeIndirectionData();
    vec2 offset = quadPosition.xy * particlePositionSize.w;
    particleColour = instanceColour;
    if (dvd_TravelPerStep > 0.f)
    {
        // Stretched in the image plane, so travel towards the eye is foreshortened
        const vec3 travel = (round(instanceColour.rgb * 255.f) - 128.f) * dvd_TravelPerStep;
        const vec2 travelV = (dvd_ViewMatrix * vec4(travel, 0.f)).xy;
        const float travelLength = length(travelV);
        const vec2 along = travelLength > 1e-6f ? travelV / travelLength : vec2(0.f, 1.f);
        offset = particlePositionSize.w * quadPosition.x * vec2(along.y, -along.x)
               + (travelLength + particlePositionSize.w) * quadPosition.y * along;
        particleColour = mix(dvd_ColourStart, dvd_ColourEnd, instanceColour.a);
    }
    VAR._vertexWV = dvd_ViewMatrix * vec4(particlePositionSize.xyz, 1.f) + vec4(offset, 0.f, 0.f);
    flameBase = vec4(particlePositionSize.xyz, 0.5f * particlePositionSize.w);
    if (dvd_FlameHeight > 0.f)
    {
        // A quad around the volume's bounding sphere, pulled to its near side so that the ray march decides what the
        // scene hides. The extra radius covers the sway of the tips.
        const float halfHeight = 0.5f * dvd_FlameHeight;
        const float reach = length(vec2(halfHeight, 1.6f * flameBase.w));
        const vec3 centreWV = (dvd_ViewMatrix * vec4(particlePositionSize.xyz + vec3(0.f, halfHeight, 0.f), 1.f)).xyz;
        const float centreDistance = max(length(centreWV), 1e-4f);
        const vec3 towards = centreWV / centreDistance;
        const vec3 side = normalize(cross(towards, vec3(0.f, 1.f, 0.f)));
        const vec3 up = cross(side, towards);
        VAR._vertexWV = vec4(centreWV - towards * min(reach, 0.7f * centreDistance)
                             + (quadPosition.x * side + quadPosition.y * up) * 2.f * reach, 1.f);
    }
    VAR._vertexW = dvd_InverseViewMatrix * VAR._vertexWV;
    VAR._normalWV = vec3(0.f, 0.f, 1.f);
    VAR._texCoord = quadPosition.xy + vec2(0.5f);
    setClipPlanes();
    gl_Position = dvd_ProjectionMatrix * VAR._vertexWV;
}

-- Fragment

#include "nodeBufferedInput.cmn"
#include "output.frag"

layout(location = ATTRIB_FREE_START) in vec4 particleColour;
layout(location = ATTRIB_FREE_START + 1) flat in vec4 flameBase;

#include "flameVolume.frag"

#define dvd_EmissionGain PushData0[0].z
#define dvd_NearFade PushData0[1].yz
#define dvd_FlameHeight PushData0[1].w

#if defined(MAIN_DISPLAY_PASS)
#include "lightInput.cmn"
#include "spotAttenuation.cmn"
#include "worldAO.frag"

// Matches Config::Particles::MAX_GAIN
#define MAX_PARTICLE_GAIN 128.f
#define dvd_SkyMask (PushData0[0].y > 0.f)
#define dvd_LocalLightGain PushData0[0].w

// Unshadowed point and spot light scattered evenly in every direction. Rectangle lights are left out.
vec3 localParticleLight()
{
    const LightGrid grid = lightGrid[GetClusterIndex(gl_FragCoord)];
    vec3 radiance = vec3(0.f);
    for (uint i = 0u; i < grid._countPoint + grid._countSpot; ++i)
    {
        const Light light = dvd_LightSource[globalLightIndexList[grid._offset + i] + DIRECTIONAL_LIGHT_COUNT];
        const vec3 toLight = light._positionWV.xyz - VAR._vertexWV.xyz;
        const float distanceSq = dot(toLight, toLight);
        if (i < grid._countPoint)
        {
            const float rangeSq = Squared(light._positionWV.w);
            if (light._colour.w <= 0.f && distanceSq < rangeSq)
            {
                const float falloff = 1.f - distanceSq / rangeSq;
                radiance += light._colour.rgb * Squared(falloff);
            }
        }
        else
        {
            const float theta = dot(-light._directionWV.xyz, toLight) * inversesqrt(max(distanceSq, 1e-8f));
            radiance += light._colour.rgb * SpotAttenuation(theta, light._directionWV.w, light._colour.w,
                                                           light._positionWV.w, SpotConeSlantHeight(light), distanceSq);
        }
    }
    return radiance;
}

#if !defined(OIT_PASS)
DESCRIPTOR_SET_RESOURCE(PER_PASS, DEPTH) uniform sampler2D texDepth;
#endif //!OIT_PASS
#define dvd_SoftDistance PushData0[0].x
#endif //MAIN_DISPLAY_PASS

float nearFade()
{
    return dvd_NearFade.y > 0.f ? smoothstep(dvd_NearFade.x, max(dvd_NearFade.y, dvd_NearFade.x + 1e-4f), length(VAR._vertexWV.xyz)) : 1.f;
}

void main()
{
    if (dvd_FlameHeight > 0.f)
    {
        float sceneReach = 1e6f;
#if defined(MAIN_DISPLAY_PASS)
        const ivec2 sceneTexel = clamp(ivec2(gl_FragCoord.xy), ivec2(0), textureSize(texDepth, 0) - 1);
        const float sceneDepth = ViewDistanceFromDepth(texelFetch(texDepth, sceneTexel, 0).r, dvd_ProjectionMatrix);
        // View depth to distance along the ray
        sceneReach = sceneDepth * length(VAR._vertexWV.xyz) / max(-VAR._vertexWV.z, 1e-4f);
#endif //MAIN_DISPLAY_PASS
        const vec4 flame = marchFlame(dvd_CameraPosition, normalize(VAR._vertexW.xyz - dvd_CameraPosition), sceneReach, flameBase, dvd_FlameHeight);
        writeScreenColour(vec4(flame.rgb * dvd_EmissionGain, flame.a * nearFade()), vec3(0.f), vec3(0.f, 0.f, 1.f));
        return;
    }

    vec4 colour = particleColour;
    vec3 lighting = vec3(dvd_EmissionGain);
#if defined(USE_UNIT0_TEXTURE)
    colour *= texture(texDiffuse0, vec3(VAR._texCoord, 0.f));
#endif
#if defined(MAIN_DISPLAY_PASS)
    // Soft particles: fade out where the quad nears the opaque depth behind it, in view-space world units.
    if (dvd_SoftDistance > 0.f)
    {
        const ivec2 texel = clamp(ivec2(gl_FragCoord.xy), ivec2(0), textureSize(texDepth, 0) - 1);
        const float sceneDistance = ViewDistanceFromDepth(texelFetch(texDepth, texel, 0).r, dvd_ProjectionMatrix);
        const float particleDistance = ViewDistanceFromDepth(gl_FragCoord.z, dvd_ProjectionMatrix);
        colour.a *= Saturate((sceneDistance - particleDistance) / dvd_SoftDistance);
    }
#if !defined(DISABLE_WORLD_AO)
    if (dvd_SkyMask)
    {
        colour.a *= worldAOSkyVisibility(VAR._vertexW.xyz, 0.05f);
    }
#endif //!DISABLE_WORLD_AO
    if (dvd_LocalLightGain > 0.f && colour.a > 0.f)
    {
        // Scaled down as a whole to stay within the largest gain, which keeps the hue
        const vec3 scatter = localParticleLight();
        const float peak = max(max(scatter.r, scatter.g), scatter.b);
        lighting += min(dvd_LocalLightGain, (MAX_PARTICLE_GAIN - dvd_EmissionGain) / max(peak, 1e-6f)) * scatter;
    }
#endif //MAIN_DISPLAY_PASS
    colour.a *= nearFade();
    colour.rgb *= lighting;
    writeScreenColour(colour, vec3(0.f), vec3(0.f, 0.f, 1.f));
}
