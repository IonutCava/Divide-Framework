--Vertex

// Copyright (c) 2026 DIVIDE-Studio

#define NO_CLIP_CULL_IN
#define NO_CLIP_CULL_OUT

#include "terrainUtils.cmn"

layout(location = ATTRIB_POSITION) in vec4 inVertexData;
layout(location = ATTRIB_COLOR)    in vec4 inColourData;

layout(location = ATTRIB_FREE_START + 1) out vec4 vtx_adjacency;
layout(location = ATTRIB_FREE_START + 2) out float vtx_tileSize;
layout(location = ATTRIB_FREE_START + 3) out flat uint vtx_ringID;

void main(void)
{
    ComputeIndirectionData();

    // Calculate texture coordinates (u,v) relative to entire terrain
    const float iv = floor(dvd_VertexIndex * INV_CONTROL_VTX_PER_TILE_EDGE);
    const float iu = dvd_VertexIndex - iv * CONTROL_VTX_PER_TILE_EDGE;
    const float u = iu / (CONTROL_VTX_PER_TILE_EDGE - 1.0f);
    const float v = iv / (CONTROL_VTX_PER_TILE_EDGE - 1.0f);

    vtx_tileSize = inVertexData.z;
    vtx_adjacency = inColourData;
    vtx_ringID = uint(inVertexData.w);

    const vec2 posXZ = vec2(u, v) * vtx_tileSize + inVertexData.xy;

    gl_Position = vec4(posXZ.x, GetHeight(WorldXZtoHeightUV(posXZ)), posXZ.y, 1.f);
}

--TessellationC

#define NO_CLIP_CULL_IN
#define NO_CLIP_CULL_OUT

#include "terrainUtils.cmn"
#include "terrainTessellation.cmn"

// Most of the stuff here is from nVidia's DX11 terrain tessellation sample
layout(location = ATTRIB_FREE_START + 1) in vec4 vtx_adjacency[];
layout(location = ATTRIB_FREE_START + 2) in float vtx_tileSize[];
layout(location = ATTRIB_FREE_START + 3) in flat uint vtx_ringID[];

// Outputs
layout(vertices = TESSELLATION_OUTPUT_VERTICES) out;
layout(location = ATTRIB_FREE_START + 1) out float tcs_tileSize[];
layout(location = ATTRIB_FREE_START + 2) out flat uint tcs_ringID[];

#if defined(TOGGLE_DEBUG) || defined(TOGGLE_TESS_LEVEL)
layout(location = ATTRIB_FREE_START + 4) out vec3[5] tcs_debugColour[];
#if defined(TOGGLE_DEBUG)
#if defined(TOGGLE_NORMALS)
#undef MAX_TESS_LEVEL
#define MAX_TESS_LEVEL 1
#endif //TOGGLE_NORMALS
#endif //TOGGLE_DEBUG
#endif //TOGGLE_DEBUG || TOGGLE_TESS_LEVEL

#if !defined(MAX_TESS_LEVEL)
#define MAX_TESS_LEVEL 64
#endif //MAX_TESS_LEVEL

int NextPowerOfTwo(in int value)
{
    value = max(value, 1);
    value -= 1;
    value |= value >> 1;
    value |= value >> 2;
    value |= value >> 4;
    value |= value >> 8;
    value |= value >> 16;
    return value + 1;
}

float HeightmapTessellationLimit(in float diameter)
{
    return max(1.f, TERRAIN_HEIGHTMAP_TESS_LIMIT(diameter, float(textureSize(texHeight, 0).x), float(UV_DIV)));
}

// Tessellation of a patch edge from its on-screen size at its distance from dvd_tessEye. Display and shadow passes share the
// player's eye, so shadow casters match the visible surface. Distance, unlike view depth, also covers patches behind the
// camera, which shadow cascades draw.
float EdgeTessellation(in vec3 w0, in vec3 w1, in float diameter, in mat4 worldMat)
{
    const vec3 centre = (worldMat * vec4((w0 + w1) * 0.5f, 1.f)).xyz;
    const float pixelsPerMetre = dvd_tessEye.w > 0.f ? dvd_tessEye.w : dvd_ProjectionMatrix[0][0] * dvd_ScreenDimensions.x;
    const float edgePixels = WORLD_SCALE_X * diameter * pixelsPerMetre / max(distance(centre, dvd_tessEye.xyz), 0.01f);

    return clamp(edgePixels / dvd_tessTriangleWidth, 1.f, min(float(MAX_TESS_LEVEL), HeightmapTessellationLimit(diameter)));
}


// The adjacency calculations ensure that neighbours have tessellations that agree.
// However, only power of two sizes *seem* to get correctly tessellated with no cracks.
// Clamp to the nearest larger power of two.  Any power of two works; larger means that we don't lose detail.
// Output is [4, MAX_TESS_LEVEL]. Our smaller neighbour's min tessellation is pow(2,1) = 2.  As we are twice its size, we can't go below 4.
float SmallerNeighbourAdjacencyClamp(in float tess)
{
    return float(max(4, NextPowerOfTwo(int(ceil(tess)))));
}

// Clamp to the nearest larger power of two.  Any power of two works; larger means that we don't lose detail.
// Our larger neighbour's max tessellation is MAX_TESS_LEVEL; as we are half its size, our tessellation must max out
// at MAX_TESS_LEVEL / 2, otherwise we could be over-tessellated relative to the neighbour.  Output is [2,MAX_TESS_LEVEL].
float LargerNeighbourAdjacencyClamp(in float tess)
{
    return clamp(float(NextPowerOfTwo(int(ceil(tess)))), 2.f, MAX_TESS_LEVEL * 0.5f);
}

// Both sides of a ring boundary measure the larger edge at its midpoint, which is the vertex the two smaller patches share,
// and at the height there. Any other sample height can differ between the sides and break their 2:1 level agreement.
float SmallerNeighbourAdjacencyFix(in int idx0, in int idx1, in float diameter, in mat4 worldMat) {
    vec3 p0 = gl_in[idx0].gl_Position.xyz;
    vec3 p1 = gl_in[idx1].gl_Position.xyz;
    p0.y = p1.y = GetHeight(WorldXZtoHeightUV((p0.xz + p1.xz) * 0.5f));

    return SmallerNeighbourAdjacencyClamp(EdgeTessellation(p0, p1, diameter, worldMat));
}

float LargerNeighbourAdjacencyFix(in int idx0, in int idx1, in int patchIdx, in float diameter, in mat4 worldMat) {
    vec3 p0 = gl_in[idx0].gl_Position.xyz;
    vec3 p1 = gl_in[idx1].gl_Position.xyz;

    // We move one of the corner vertices in 2D (x,z) to match where the corner vertex is 
    // on our larger neighbour.  We move p0 or p1 depending on the even/odd patch index.
    //
    // Larger neighbour
    // +-------------------+
    // +---------+
    // p0   Us   p1 ---->  +		Move p1
    // |    0    |    1    |		patchIdx % 2 
    //
    //           +---------+
    // +  <----  p0   Us   p1		Move p0
    // |    0    |    1    |		patchIdx % 2 
    //
    if (patchIdx % 2 != 0) {
        p0 += (p0 - p1);
    } else { 
        p1 += (p1 - p0);
    }

    // Having moved the vertex in (x,z), its height is no longer correct. Sample the larger edge's midpoint, as the larger
    // neighbour does.
    p0.y = p1.y = GetHeight(WorldXZtoHeightUV((p0.xz + p1.xz) * 0.5f));
    // Half the tessellation because the edge is twice as long.
    return LargerNeighbourAdjacencyClamp(0.5f * EdgeTessellation(p0, p1, 2 * diameter, worldMat));
}

bool SphereInFrustum(in vec3 pos, in float radius, in mat4 worldMat)
{
    // Keep edge patches alive a little longer to avoid visible popping when a tessellated patch
    // straddles the frustum boundary at steep view angles.
    const float minCmp = 0.5f;

    const vec4 posW = worldMat * vec4(pos, 1.f);
    for (int i = 0; i < 6; ++i)
    {
        if (dot(posW, dvd_frustumPlanes[i]) + radius + minCmp < 0.f)
        {
            return false;
        }
    }
    return true;
}


void main(void)
{
    PassData(0);

    if (gl_InvocationID == 0)
    {
        const vec3 centre = 0.25f * (gl_in[0].gl_Position.xyz +
                                     gl_in[1].gl_Position.xyz +
                                     gl_in[2].gl_Position.xyz +
                                     gl_in[3].gl_Position.xyz);
        const TransformData nodeTransform = dvd_Transforms[TRANSFORM_IDX]._transform;
        const mat4 worldMat = TransformMatrix(dvd_terrainWorld, nodeTransform);
        const vec4 pos0 = worldMat * gl_in[0].gl_Position;
        const vec4 pos1 = worldMat * gl_in[2].gl_Position;
        const float radius = length(pos0.xyz - pos1.xyz) * 0.5f;

        if ( !SphereInFrustum(centre, radius, worldMat) )
        {
            gl_TessLevelInner[0] = gl_TessLevelInner[1] = -1.f;
            gl_TessLevelOuter[0] = gl_TessLevelOuter[1] = -1.f;
            gl_TessLevelOuter[2] = gl_TessLevelOuter[3] = -1.f;
        }
        else
        {
#if MAX_TESS_LEVEL > 1
            const float sideLen = max(abs(gl_in[1].gl_Position.x - gl_in[0].gl_Position.x), abs(gl_in[1].gl_Position.x - gl_in[2].gl_Position.x));
            gl_TessLevelOuter[0] = EdgeTessellation(gl_in[0].gl_Position.xyz, gl_in[1].gl_Position.xyz, sideLen, worldMat);
            gl_TessLevelOuter[1] = EdgeTessellation(gl_in[3].gl_Position.xyz, gl_in[0].gl_Position.xyz, sideLen, worldMat);
            gl_TessLevelOuter[2] = EdgeTessellation(gl_in[2].gl_Position.xyz, gl_in[3].gl_Position.xyz, sideLen, worldMat);
            gl_TessLevelOuter[3] = EdgeTessellation(gl_in[1].gl_Position.xyz, gl_in[2].gl_Position.xyz, sideLen, worldMat);

            // Sadly can't disable this for reflection/refraction cases as the cracks get really obvious at certain angles
            // Edges that need adjacency adjustment are identified by the per-instance ip[0].adjacency
            // scalars, in *conjunction* with a patch ID that puts them on the edge of a tile.
            const int PatchID = gl_PrimitiveID;
            ivec2 patchXY;
            patchXY.y = PatchID / PATCHES_PER_TILE_EDGE;
            patchXY.x = PatchID - patchXY.y * PATCHES_PER_TILE_EDGE;

            // Identify patch edges that are adjacent to a patch of a different size.  The size difference
            // is encoded in _in[n].adjacency, either 0.5, 1.0 or 2.0.
            // neighbourMinusX refers to our adjacent neighbour in the direction of -ve x.  The value
            // is the neighbour's size relative to ours.  Similarly for plus and Y, etc.  You really
            // need a diagram to make sense of the adjacency conditions in the if statements. :-(
            if (patchXY.x == 0) {
                if (vtx_adjacency[0].x < 0.55f) {
                    // Deal with neighbours that are smaller.
                    gl_TessLevelOuter[0] = SmallerNeighbourAdjacencyFix(0, 1, sideLen, worldMat);
                } else if (vtx_adjacency[0].x > 1.1f) {
                    // Deal with neighbours that are larger than us.
                    gl_TessLevelOuter[0] = LargerNeighbourAdjacencyFix(0, 1, patchXY.y, sideLen, worldMat);
                }
            } else if (patchXY.x == PATCHES_PER_TILE_EDGE - 1) {
                if (vtx_adjacency[0].z < 0.55f) {
                    gl_TessLevelOuter[2] = SmallerNeighbourAdjacencyFix(2, 3, sideLen, worldMat);
                } else if (vtx_adjacency[0].z > 1.1f) {
                    gl_TessLevelOuter[2] = LargerNeighbourAdjacencyFix(3, 2, patchXY.y, sideLen, worldMat);
                }
            }

            if (patchXY.y == 0) {
                if (vtx_adjacency[0].y < 0.55f) {
                    gl_TessLevelOuter[1] = SmallerNeighbourAdjacencyFix(3, 0, sideLen, worldMat);
                } else if (vtx_adjacency[0].y > 1.1f) {
                    gl_TessLevelOuter[1] = LargerNeighbourAdjacencyFix(0, 3, patchXY.x, sideLen, worldMat); // NB: irregular index pattern - it's correct.
                }
            } else if (patchXY.y == PATCHES_PER_TILE_EDGE - 1) {
                if (vtx_adjacency[0].w < 0.55f) {
                    gl_TessLevelOuter[3] = SmallerNeighbourAdjacencyFix(1, 2, sideLen, worldMat);
                } else if (vtx_adjacency[0].w > 1.1f) {
                    gl_TessLevelOuter[3] = LargerNeighbourAdjacencyFix(1, 2, patchXY.x, sideLen, worldMat); // NB: irregular index pattern - it's correct.
                }
            }
#else //MAX_TESS_LEVEL > 1
            gl_TessLevelOuter[0] = gl_TessLevelOuter[1] = gl_TessLevelOuter[2] = gl_TessLevelOuter[3] = 1.0f;
#endif //MAX_TESS_LEVEL > 1

            gl_TessLevelInner[0] = 0.5f * (gl_TessLevelOuter[0] + gl_TessLevelOuter[3]);
            gl_TessLevelInner[1] = 0.5f * (gl_TessLevelOuter[2] + gl_TessLevelOuter[1]);
        }
    }

    barrier();

    gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position;
    // The VS displaces y for LOD calculations.  We drop it here so as not to displace twice in the DS.
    gl_out[gl_InvocationID].gl_Position.y = 0.0f;

    tcs_tileSize[gl_InvocationID] = vtx_tileSize[gl_InvocationID];
    tcs_ringID[gl_InvocationID] = vtx_ringID[gl_InvocationID];
#if defined(TOGGLE_DEBUG) || defined(TOGGLE_TESS_LEVEL)
    if (gl_TessLevelOuter[0] < 0.f) {
        tcs_debugColour[gl_InvocationID][0] = vec3(0.f);
        tcs_debugColour[gl_InvocationID][1] = vec3(0.f);
        tcs_debugColour[gl_InvocationID][2] = vec3(0.f);
        tcs_debugColour[gl_InvocationID][3] = vec3(0.f);
        tcs_debugColour[gl_InvocationID][4] = vec3(0.f);
    } else {
        // Output tessellation level (used for wireframe coloring)
        // These are one colour for each tessellation level and linear graduations between.
        const vec3 DEBUG_COLOURS[6] =
        {
            vec3(0,0,1), //  2 - blue
            vec3(0,1,1), //  4 - cyan
            vec3(0,1,0), //  8 - green
            vec3(1,1,0), // 16 - yellow
            vec3(1,0,1), // 32 - purple
            vec3(1,0,0), // 64 - red
        };

        tcs_debugColour[gl_InvocationID][0] = DEBUG_COLOURS[clamp(int(log2(max(gl_TessLevelOuter[0], 1.f))), 0, 5)];
        tcs_debugColour[gl_InvocationID][1] = DEBUG_COLOURS[clamp(int(log2(max(gl_TessLevelOuter[1], 1.f))), 0, 5)];
        tcs_debugColour[gl_InvocationID][2] = DEBUG_COLOURS[clamp(int(log2(max(gl_TessLevelOuter[2], 1.f))), 0, 5)];
        tcs_debugColour[gl_InvocationID][3] = DEBUG_COLOURS[clamp(int(log2(max(gl_TessLevelOuter[3], 1.f))), 0, 5)];
        tcs_debugColour[gl_InvocationID][4] = DEBUG_COLOURS[clamp(int(log2(max(gl_TessLevelInner[0], 1.f))), 0, 5)];
    }
#endif //TOGGLE_DEBUG
}

--TessellationE

#define NO_CLIP_CULL_IN
#if defined(TOGGLE_DEBUG) || defined(TOGGLE_TESS_LEVEL)
#define NO_CLIP_CULL_OUT
#endif //TOGGLE_DEBUG || TOGGLE_TESS_LEVEL

layout(quads, fractional_even_spacing, cw) in;

#include "terrainUtils.cmn"
#include "sceneData.cmn"

layout(location = ATTRIB_FREE_START + 1) in float tcs_tileSize[];
layout(location = ATTRIB_FREE_START + 2) in flat uint tcs_ringID[];

#if defined(TOGGLE_DEBUG) || defined(TOGGLE_TESS_LEVEL)
#if defined(TOGGLE_DEBUG)
layout(location = ATTRIB_FREE_START + 1) out float tes_tileSize;
layout(location = ATTRIB_FREE_START + 2) out flat uint tes_ringID;
layout(location = ATTRIB_FREE_START + 3) out float tes_PatternValue;
#endif //TOGGLE_DEBUG

layout(location = ATTRIB_FREE_START + 4) in vec3[5] tcs_debugColour[];
layout(location = ATTRIB_FREE_START + 4) out vec3  tes_debugColour;
#endif //TOGGLE_DEBUG || TOGGLE_TESS_LEVEL

#define Bilerp(v0, v1, v2, v3, i) lerp(lerp(v0, v3, i.x), lerp(v1, v2, i.x), i.y)

#if defined(TOGGLE_DEBUG) || defined(TOGGLE_TESS_LEVEL)
#define BilerpColour(c0, c1, c2, c3, UV) lerp(lerp(c0, c1, UV.y), lerp(c2, c3, UV.y), UV.x)

vec3 LerpDebugColours(in vec3 cIn[5], vec2 uv) {
    if (uv.x < 0.5f && uv.y < 0.5f) {
        return BilerpColour(0.5f * (cIn[0] + cIn[1]), cIn[0], cIn[1], cIn[4], 2 * uv);
    } else if (uv.x < 0.5f && uv.y >= 0.5f) {
        return BilerpColour(cIn[0], 0.5f * (cIn[0] + cIn[3]), cIn[4], cIn[3], 2 * (uv - vec2(0.f, 0.5f)));
    } else if (uv.x >= 0.5f && uv.y < 0.5f) {
        return BilerpColour(cIn[1], cIn[4], 0.5f * (cIn[2] + cIn[1]), cIn[2], 2 * (uv - vec2(0.5f, 0.f)));
    } else {// x >= 0.5f && y >= 0.5f
        return BilerpColour(cIn[4], cIn[3], cIn[2], 0.5f * (cIn[2] + cIn[3]), 2 * (uv - vec2(0.5f, 0.5f)));
    }
}
#endif //TOGGLE_DEBUG || TOGGLE_TESS_LEVEL

void main()
{
    // Calculate the vertex position using the four original points and interpolate depending on the tessellation coordinates.
    const vec3 pos = Bilerp(gl_in[0].gl_Position.xyz,
                            gl_in[1].gl_Position.xyz,
                            gl_in[2].gl_Position.xyz,
                            gl_in[3].gl_Position.xyz,
                            gl_TessCoord.xy);
    _out._texCoord = WorldXZtoHeightUV(pos.xz);
    // Copy out of the coherent buffer first: NVIDIA's GLSL compiler rejects passing its members to unqualified parameters (C1317)
    TransformData nodeTransform = dvd_Transforms[TRANSFORM_IDX]._transform;
    _out._vertexW = Transform(dvd_terrainWorld * vec4(pos.x, GetHeight(_out._texCoord), pos.z, 1.0f), nodeTransform);
    _out._vertexWV = dvd_ViewMatrix * _out._vertexW;
#if !defined(NO_CLIP_CULL_OUT)
    setClipPlanes(); //Only need world vertex position for clipping
#endif //!NO_CLIP_CULL_OUT

    _out._normalW = WORLD_Y_AXIS;
    _out._tbnWV = mat3(1.f);
    _out._indirectionIDs = _in[0]._indirectionIDs;
    _out._SelectionFlag = dvd_SelectionFlag(dvd_Transforms[TRANSFORM_IDX]);
    _out._LoDLevel = tcs_ringID[0];

#if defined(TOGGLE_DEBUG) || defined(TOGGLE_TESS_LEVEL)
    tes_debugColour = LerpDebugColours(tcs_debugColour[0], gl_TessCoord.xy);
#endif //TOGGLE_DEBUG || TOGGLE_TESS_LEVEL

#if defined(TOGGLE_DEBUG)
    const int PatchID = gl_PrimitiveID;
    ivec2 patchXY;
    patchXY.y = PatchID / PATCHES_PER_TILE_EDGE;
    patchXY.x = PatchID - patchXY.y * PATCHES_PER_TILE_EDGE;

    tes_tileSize = tcs_tileSize[0];
    tes_ringID = tcs_ringID[0];
    tes_PatternValue = 0.5f * ((patchXY.x + patchXY.y) % 2);

    gl_Position = _out._vertexW;
#else //TOGGLE_DEBUG
    gl_Position = dvd_ProjectionMatrix * _out._vertexWV;
#endif //TOGGLE_DEBUG
}

--Geometry

#define NO_CLIP_CULL_IN
#include "terrainUtils.cmn"

layout(triangles) in;

layout(location = ATTRIB_FREE_START + 1) in float tes_tileSize[];
layout(location = ATTRIB_FREE_START + 2) in flat uint tes_ringID[];
layout(location = ATTRIB_FREE_START + 3) in float tes_PatternValue[];
layout(location = ATTRIB_FREE_START + 4) in vec3 tes_debugColour[];

layout(location = ATTRIB_FREE_START + 1) out vec3 gs_wireColor;
layout(location = ATTRIB_FREE_START + 2) noperspective out vec4 gs_edgeDist;  //w - patternValue

#if defined(TOGGLE_NORMALS)
layout(line_strip, max_vertices = 18) out;
#else //TOGGLE_NORMALS
layout(triangle_strip, max_vertices = 4) out;
#endif //TOGGLE_NORMALS

void EmitTerrainVertex(in int i, in vec4 positionW, in vec3 colour, in vec3 edge_dist)
{
    PassData(i);
    _out._vertexW = positionW;
#if defined(TOGGLE_NORMALS)
    _out._vertexWV = dvd_ViewMatrix * positionW;
#endif
    setClipPlanes();
    gl_Position = dvd_ViewProjectionMatrix * positionW;
    _out._LoDLevel = tes_ringID[i];
    gs_wireColor = colour;
    gs_edgeDist = vec4(i == 0 ? edge_dist.x : 0.0,
                       i == 1 ? edge_dist.y : 0.0,
                       i >= 2 ? edge_dist.z : 0.0,
                       tes_PatternValue[i]);
    EmitVertex();
}

#if defined(TOGGLE_NORMALS)
void EmitAxis(in int i, in vec3 direction, in vec3 colour)
{
    const float sizeFactor = 0.75f;
    const vec4 origin = gl_in[i].gl_Position;
    EmitTerrainVertex(i, origin, colour, vec3(0.0));
    EmitTerrainVertex(i, origin + vec4(direction * sizeFactor, 0.0), colour, vec3(0.0));
    EndPrimitive();
}
#endif

void main(void)
{
    // Calculate edge distances for wireframe
#if !defined(TOGGLE_NORMALS)
    vec3 edge_dist = vec3(0.0);
    {
        vec4 pos0 = dvd_ViewProjectionMatrix * gl_in[0].gl_Position;
        vec4 pos1 = dvd_ViewProjectionMatrix * gl_in[1].gl_Position;
        vec4 pos2 = dvd_ViewProjectionMatrix * gl_in[2].gl_Position;

        vec2 p0 = vec2(dvd_ViewPort.zw * (pos0.xy / pos0.w));
        vec2 p1 = vec2(dvd_ViewPort.zw * (pos1.xy / pos1.w));
        vec2 p2 = vec2(dvd_ViewPort.zw * (pos2.xy / pos2.w));

        float a = length(p1 - p2);
        float b = length(p2 - p0);
        float c = length(p1 - p0);
        float alpha = acos((b * b + c * c - a * a) / (2.0 * b * c));
        float beta = acos((a * a + c * c - b * b) / (2.0 * a * c));
        edge_dist.x = abs(c * sin(beta));
        edge_dist.y = abs(c * sin(alpha));
        edge_dist.z = abs(b * sin(alpha));
    }
#endif

    const int count = gl_in.length();

#if defined(TOGGLE_NORMALS)
    const TransformData nodeTransform = dvd_Transforms[_in[0]._indirectionIDs._transformIdx]._transform;
    for (int i = 0; i < count; ++i)
    {
        const vec3 N = getNormal(_in[i]._texCoord, nodeTransform);
        const vec3 axis = abs(N.y) < 0.999f ? WORLD_Y_AXIS : WORLD_Z_AXIS;
        const vec3 T = normalize(cross(axis, N));
        const vec3 B = cross(N, T);

        EmitAxis(i, N, vec3(0.0, 0.0, 1.0));
        EmitAxis(i, B, vec3(0.0, 1.0, 0.0));
        EmitAxis(i, T, vec3(1.0, 0.0, 0.0));
    }
#else //TOGGLE_NORMALS
    for (int i = 0; i < count; ++i)
    {
        EmitTerrainVertex(i, gl_in[i].gl_Position, tes_debugColour[i], edge_dist);
    }
    EmitTerrainVertex(0, gl_in[0].gl_Position, tes_debugColour[0], edge_dist);
    EndPrimitive();

#endif //TOGGLE_NORMALS
}

--Fragment

layout(early_fragment_tests) in;

#if defined(TOGGLE_DEBUG)

layout(location = ATTRIB_FREE_START + 1) in vec3 gs_wireColor;
layout(location = ATTRIB_FREE_START + 2) noperspective in vec4 gs_edgeDist;  //w - patternValue

#else //TOGGLE_DEBUG

#if defined(TOGGLE_TESS_LEVEL)
layout(location = ATTRIB_FREE_START + 4) in vec3 tes_debugColour;
#endif //TOGGLE_TESS_LEVEL

#endif //TOGGLE_DEBUG

#define NO_OCCLUSION_TEX
#define NO_METALNESS_TEX
#define NO_ROUGHNESS_TEX

#include "terrainUtils.cmn" 
#include "output.frag"
#include "BRDF.frag"
#include "decals.frag"
#include "terrainSplatting.frag"

#if defined (TOGGLE_LODS)
#include "turboColormap.frag"
#endif //TOGGLE_LODS

void main(void) {

    const vec4 positionDx = dFdx(VAR._vertexW);
    const vec4 positionDy = dFdy(VAR._vertexW);
    vec3 normalWV = WORLD_Y_AXIS;
    const vec4 albedo = BuildTerrainData(normalWV);

    vec4 colourOut = vec4(0.f, 0.f, 0.f, 1.f);

#if defined (TOGGLE_LODS)
    switch (VAR._LoDLevel) {
        case 0  : colourOut.r  = 1.f; break;
        case 1  : colourOut.g  = 1.f; break;
        case 2  : colourOut.b  = 1.f; break;
        case 3  : colourOut.gb = vec2(1.f, 1.f); break;
        case 4  : colourOut.rb = vec2(1.f, 1.f); break;
        default : colourOut.rgb = turboColormap(float(VAR._LoDLevel)); break;
    }
#else  //TOGGLE_LODS
#if defined(TOGGLE_TESS_LEVEL)
    colourOut.rgb = tes_debugColour;
#else //TOGGLE_TESS_LEVEL
#if defined(TOGGLE_BLEND_MAP)
    for (int i = 0; i < MAX_TEXTURE_LAYERS; ++i) {
        colourOut.rgb += GetBlend(vec3(VAR._texCoord, i)).rgb;
    }
#else //TOGGLE_BLEND_MAP
    const NodeMaterialData materialData = dvd_Materials[MATERIAL_IDX];
    const DecalResult decals = evaluateDecals(materialData, VAR._vertexW.xyz, normalWV, positionDx.xyz, positionDy.xyz);
    const vec3 decalAlbedo = DecalApply3(decals._albedo, albedo.rgb);
    normalWV = decals._normalWV;
    const vec3 viewVec = computeViewDirectionWV();
    const float NdotV = max(dot(normalWV, viewVec), 0.f);
#if defined( SHADE_RELIEF_NORMALS )
    // The terrain pre-pass stores its roughness without specular anti-aliasing. Match it.
    const float normalDerivativesSq = 0.f;
#else
    const float normalDerivativesSq = vertexNormalDerivativesSq();
#endif
    const PBRMaterial material = initMaterialProperties( materialData,          //matData
                                                         decalAlbedo,           //albedo
                                                         VAR._texCoord,         //uv
                                                         normalWV,              //N
                                                         NdotV,                 //nDotV
                                                         normalDerivativesSq,   //normalDerivativesSq
                                                         decals._roughness,     //decalRoughness
                                                         decals._metalness,     //decalMetalness
                                                         decals._occlusion,     //decalOcclusion
                                                         decals._emissive );    //decalEmissive
    const IBLGradients gradients = IBL_GRADIENTS(vec3(0.f), vec2(0.f));
    colourOut = getPixelColour(vec4(decalAlbedo, 1.f), materialData, normalWV, material, viewVec, gradients, positionDx, positionDy);
#endif //TOGGLE_BLEND_MAP
#endif //TOGGLE_TESS_LEVEL

#if defined (TOGGLE_DEBUG)

#if defined(TOGGLE_NORMALS)
    colourOut.rgb = gs_wireColor;
#else //TOGGLE_NORMALS
    colourOut.rgb *= (0.5f * gs_edgeDist.w);

    #define LineWidth 0.75f
    #define D min(min(gs_edgeDist.x, gs_edgeDist.y), gs_edgeDist.z)
    colourOut = mix(vec4(gs_wireColor, 1.f), colourOut, smoothstep(LineWidth - 1, LineWidth + 1, D));
#endif //TOGGLE_NORMALS

#endif //TOGGLE_DEBUG

#endif //TOGGLE_LODS
    writeScreenColour(colourOut, vec3( 0.f ), normalWV);
}

--Fragment.PrePass

#include "terrainUtils.cmn" 
#define DECAL_RECEIVER
#include "prePass.frag"
#include "terrainSplatting.frag"

void main(void) {

#if defined( RELIEF_FORWARD_ONLY )
    // Reflections and ambient occlusion are off, so only the colour pass marches and derives the relief normal and
    // roughness. Contact traces for local shadows still read this normal and accept the smooth surface.
    writeGBuffer( GetTerrainSurfaceNormalWV(), 1.f );
#else
    const vec4 normalWVAndRoughness = GetTerrainNormalWVAndRoughness();
    writeGBuffer( dvd_Materials[MATERIAL_IDX], normalWVAndRoughness.xyz, normalWVAndRoughness.w );
#endif
}

--Fragment.Shadow

void main() {
}

--Fragment.Shadow.VSM

#include "vsm.frag"
layout(location = 0) out vec2 _colourOut;

void main() {
    _colourOut = computeMoments();
}
