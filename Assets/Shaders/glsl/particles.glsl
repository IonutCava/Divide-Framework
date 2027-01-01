-- Vertex

// Copyright (c) 2026 DIVIDE-Studio

#include "nodeBufferedInput.cmn"

layout(location = ATTRIB_POSITION) in vec3 quadPosition;
layout(location = ATTRIB_NORMAL) in vec4 particlePositionSize;
layout(location = ATTRIB_COLOR) in vec4 instanceColour;
layout(location = ATTRIB_FREE_START) out vec4 particleColour;

// Above 0, instanceColour holds the velocity (128 = at rest) and the age instead of a colour
#define dvd_TravelPerStep PushData0[1].x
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

#define dvd_EmissionGain PushData0[0].z
#define dvd_NearFade PushData0[1].yz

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

void main()
{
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
    if (dvd_NearFade.y > 0.f)
    {
        const float fade = Saturate((length(VAR._vertexWV.xyz) - dvd_NearFade.x) / max(dvd_NearFade.y - dvd_NearFade.x, 1e-4f));
        colour.a *= fade * fade * (3.f - 2.f * fade);
    }
    colour.rgb *= lighting;
    writeScreenColour(colour, vec3(0.f), vec3(0.f, 0.f, 1.f));
}
