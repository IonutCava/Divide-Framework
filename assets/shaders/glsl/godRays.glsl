-- Fragment.Occlusion

#include "utility.frag"
#include "godRays.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texDepth;

layout(location = 0) out vec3 _colourOut;

void main()
{
    const float depth = texture(texDepth, VAR._texCoord).r;
    // The sky writes depth = 1 - Z_TEST_SIGMA / w, so this keeps the sky and drops all but the farthest geometry.
    const float skyMask = depth >= INV_Z_TEST_SIGMA ? 1.f : 0.f;
    const vec2 toLight = (VAR._texCoord - dvd_lightScreenPos) * vec2(dvd_aspectRatio, 1.f);
    _colourOut = dvd_lightColour.rgb * skyMask * GOD_RAYS_SUN_FALLOFF(length(toLight), dvd_haloRadius);
}

-- Fragment.RadialBlur

#include "utility.frag"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texOcclusion;

layout(location = 0) out vec3 _colourOut;

void main()
{
    vec2 texCoord = VAR._texCoord;
    const vec2 delta = (dvd_lightScreenPos.xy - texCoord) * dvd_density * (1.f / float(dvd_sampleCount));

    vec3 colour = vec3(0.f);
    float illuminationDecay = 1.f;

    for (uint i = 0u; i < dvd_sampleCount; ++i)
    {
        texCoord += delta;
        const vec3 sampleColour = texture(texOcclusion, clamp(texCoord, vec2(0.f), vec2(1.f))).rgb;
        colour += sampleColour * illuminationDecay * dvd_weight;
        illuminationDecay *= dvd_decay;
    }

    _colourOut = colour * dvd_exposure;
}
