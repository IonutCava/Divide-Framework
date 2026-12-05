-- Vertex

// Copyright (c) 2026 DIVIDE-Studio

#include "nodeBufferedInput.cmn"

layout(location = ATTRIB_POSITION) in vec3 quadPosition;
layout(location = ATTRIB_NORMAL) in vec4 particlePositionSize;
layout(location = ATTRIB_COLOR) in vec4 instanceColour;
layout(location = ATTRIB_FREE_START) out vec4 particleColour;

void main()
{
    ComputeIndirectionData();
    const vec4 centreWV = dvd_ViewMatrix * vec4(particlePositionSize.xyz, 1.f);
    VAR._vertexWV = centreWV + vec4(quadPosition.xy * particlePositionSize.w, 0.f, 0.f);
    VAR._vertexW = dvd_InverseViewMatrix * VAR._vertexWV;
    VAR._normalWV = vec3(0.f, 0.f, 1.f);
    VAR._texCoord = quadPosition.xy + vec2(0.5f);
    particleColour = instanceColour;
    setClipPlanes();
    gl_Position = dvd_ProjectionMatrix * VAR._vertexWV;
}

-- Fragment

#include "nodeBufferedInput.cmn"
#include "output.frag"

layout(location = ATTRIB_FREE_START) in vec4 particleColour;

void main()
{
    vec4 colour = particleColour;
#if defined(USE_UNIT0_TEXTURE)
    colour *= texture(texDiffuse0, vec3(VAR._texCoord, 0.f));
#endif
    writeScreenColour(colour, vec3(0.f), vec3(0.f, 0.f, 1.f));
}
