-- Vertex
// Copyright (c) 2026 DIVIDE-Studio
// Shows what the probes of one lighting volume work with. Both views pull their vertices from its buffers.
// GI_DEBUG_WORLD: the simplified triangles the probes look at, in the one colour each surface has for them.
// GI_DEBUG_PROBES: one ball per probe with the light it stores for each direction.
#include "nodeDataInput.cmn"

#if defined(GI_DEBUG_WORLD)
#include "giField.cmn"

layout(location = ATTRIB_FREE_START + 0) flat out vec3 _colour;

void main()
{
    vec3 p[3];
    const int triangle = dvd_VertexIndex / 3;
    giTriangle(triangle, vec3(0.f), p[0], p[1], p[2]);

    const int surface = giTriangleSurface(triangle);
    vec3 normal = cross(p[1] - p[0], p[2] - p[0]);
    normal = dot(normal, normal) > 0.f ? normalize(normal) : vec3(0.f, 1.f, 0.f);
    // Shade by direction only, so that edges show without hiding the colour.
    const vec3 emission = giEmission(surface);
    const float peak = max(1.f, max(emission.r, max(emission.g, emission.b)));
    _colour = giAlbedo(surface) * dot(abs(normal), vec3(.7f, 1.f, .85f)) + emission / peak;
    gl_Position = dvd_ViewProjectionMatrix * vec4(p[dvd_VertexIndex % 3], 1.f);
}
#else //GI_DEBUG_WORLD
#include "giVolumes.cmn"

// This pass has no light data, so the volume's record arrives as constants.
#define GI_CENTRE PushData0[0].xyz
#define GI_SPACING PushData0[0].w
#define GI_AXES mat3(PushData0[1].xyz, PushData0[2].xyz, PushData0[3].xyz)
#define GI_CELLS floatBitsToInt(PushData1[0].xyz)
#define GI_LIGHT floatBitsToInt(PushData1[1].x)
#define GI_CAPTURE_BASE floatBitsToInt(PushData1[1].y)

layout(location = ATTRIB_FREE_START + 0) flat out uvec4 _x;
layout(location = ATTRIB_FREE_START + 1) flat out uvec4 _y;
layout(location = ATTRIB_FREE_START + 2) flat out uvec4 _z;
layout(location = ATTRIB_FREE_START + 3) out vec2 _uv;
layout(location = ATTRIB_FREE_START + 4) flat out uint _waiting;

void main()
{
    gl_Position = vec4(2.f, 2.f, DEPTH_NEAR, 1.f); // Outside the picture
    _uv = vec2(0.f);
    _waiting = 0u;

    const int probe = dvd_VertexIndex / 6;
    const ivec3 cells = GI_CELLS;
    const ivec3 cell = ivec3(probe % cells.x, probe / cells.x % cells.y, probe / (cells.x * cells.y)) - cells / 2;
    const int light = GI_LIGHT + 3 * probe;
    _x = giProbes[light];
    _y = giProbes[light + 1];
    _z = giProbes[light + 2];
    // A probe inside something solid never holds light.
    if (_x.w == 0u)
    {
        return;
    }
    _waiting = _x.w == giKey(cell) ? 0u : 1u;

    const uint header = giProbes[GI_CAPTURE_BASE + GI_CAPTURE_ELEMENTS * probe].x;
    const vec2 corners[6] = vec2[6](vec2(-1.f, -1.f), vec2(1.f, -1.f), vec2(-1.f, 1.f), vec2(-1.f, 1.f), vec2(1.f, -1.f), vec2(1.f, 1.f));
    _uv = corners[dvd_VertexIndex % 6];
    vec4 view = dvd_ViewMatrix * vec4(GI_CENTRE + GI_AXES * ((vec3(cell) + .5f) * GI_SPACING) + giOffset(header, GI_SPACING), 1.f);
    view.xy += _uv * min(.08f * GI_SPACING, .3f);
    gl_Position = dvd_ProjectionMatrix * view;
}
#endif //GI_DEBUG_WORLD

-- Fragment

#include "utility.frag"

layout(location = 0) out vec4 _colourOut;

#if defined(GI_DEBUG_WORLD)
layout(location = ATTRIB_FREE_START + 0) flat in vec3 _colour;

void main()
{
    _colourOut = vec4(pow(min(_colour, vec3(1.f)), vec3(1.f / 2.2f)), 1.f);
}
#else //GI_DEBUG_WORLD
#include "nodeDataInput.cmn"
#include "giVolumes.cmn"

layout(location = ATTRIB_FREE_START + 0) flat in uvec4 _x;
layout(location = ATTRIB_FREE_START + 1) flat in uvec4 _y;
layout(location = ATTRIB_FREE_START + 2) flat in uvec4 _z;
layout(location = ATTRIB_FREE_START + 3) in vec2 _uv;
layout(location = ATTRIB_FREE_START + 4) flat in uint _waiting;

#define GI_EXPOSURE PushData1[2].x

void main()
{
    const float square = dot(_uv, _uv);
    if (square > 1.f)
    {
        discard;
    }
    vec3 colour = vec3(.35f, 0.f, .45f);
    if (_waiting == 0u)
    {
        const vec3 normal = normalize(mat3(dvd_InverseViewMatrix) * vec3(_uv, sqrt(1.f - square)));
        const vec3 light = max(giIrradiance(_x, _y, _z, normal), vec3(0.f)) * GI_EXPOSURE;
        colour = pow(light / (1.f + light), vec3(1.f / 2.2f));
    }
    _colourOut = vec4(colour, 1.f);
}
#endif //GI_DEBUG_WORLD
