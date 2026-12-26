--Compute
// Copyright (c) 2026 DIVIDE-Studio
// Updates the probes of one lighting volume. Each probe looks at a simplified world once and keeps the surfaces it saw.
// Every step then lights those surfaces again with the current sun, sky and lamps, plus the light the probes held before.
#include "giVolumes.cmn"
#include "giCapture.cmn"
#include "giField.cmn"

// PushData0 is the inverse view matrix: lamps arrive in view space.
#define GI_VOLUME int(PushData1[0].x)
#define GI_STEP int(PushData1[0].y)
#define GI_PHASE int(PushData1[0].z)
#define GI_OPTIONS uint(PushData1[0].w)
#define GI_TRIANGLES int(PushData1[1].x)
// Work allowed for this step's captures, in triangles visited
#define GI_BUDGET PushData1[1].y
// Counts the updates of all volumes
#define GI_UPDATE uint(PushData1[1].z)

const int GI_PHASE_LAMPS = 0;
const int GI_PHASE_PREPARE = 1;
const int GI_PHASE_PLAN = 2;
const int GI_PHASE_CAPTURE = 3;
const int GI_PHASE_CLEAR_SHADOWS = 4;
const int GI_PHASE_SHADOWS = 5;
const int GI_PHASE_RELIGHT = 6;

const uint GI_CAPTURING = 1u;    // Some probes still wait for their fine view
const uint GI_NEW_GEOMETRY = 2u; // The simplified world changed since the last step
const uint GI_NEW_SKY = 4u;      // The sky changed a moment ago

DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_PASS, VISIBLE_INSTANCE_COUNTS, std430) COMP_ONLY_W buffer dvd_GIFeedbackBlock
{
    uvec4 giFeedback[];
};

#define GI_LANE int(gl_LocalInvocationID.x)

const int GI_SUN_SIZE = 512;
const int GI_LAMP_SIZE = 128;
const int GI_LAMPS = 8;
const uint GI_SHADOW_EMPTY = 0x7f7fffffu;
const int GI_SUN_ELEMENTS = GI_SUN_SIZE * GI_SUN_SIZE / 4;
const int GI_LAMP_ELEMENTS = 6 * GI_LAMP_SIZE * GI_LAMP_SIZE / 4;
const int GI_SHADOW_ELEMENTS = GI_SUN_ELEMENTS + GI_LAMPS * GI_LAMP_ELEMENTS;
// Added to depths along the sun's axis to keep them positive
const float GI_SUN_DEPTH = 2048.f;

// What a volume's block holds. LightingVolumeBlock in C++ must match.
#define GI_SUN_RECORDS (giBlock)
#define GI_HISTORY (giBlock + 2)
#define GI_CAPTURES (GI_HISTORY + 6 * giProbeCount)
#define GI_SHADOW (GI_CAPTURES + GI_CAPTURE_ELEMENTS * giProbeCount)
#define GI_LAMP_CACHE (GI_SHADOW + GI_SHADOW_ELEMENTS)
#define GI_PLAN (GI_LAMP_CACHE + 12)
#define GI_CYCLES (GI_PLAN + 6)

// The lamp cache: a header, the world position each stored cube was drawn from, the sun the map was drawn for, the last
// change of the lights and eight 16-bit places in the light list. The header holds four slot bits per lamp, the slots to
// redraw this step, the slots with a cube and whether to redraw the sun.
#define GI_DRAWN_LAMP(SLOT) (GI_LAMP_CACHE + 1 + (SLOT))
#define GI_DRAWN_SUN (GI_LAMP_CACHE + 9)
#define GI_LIGHT_CHANGE (GI_LAMP_CACHE + 10)
#define GI_LAMP_LIST (GI_LAMP_CACHE + 11)
// Well below a shadow texel and the bias, but above the round trip through view space
const float GI_LAMP_MOVED = 1e-3f;

// The size of a capture's empty tail while it is coarse. The unfinished fine view waits there.
const int GI_PARTIAL = 1 + 3 * GI_COARSE * GI_COARSE;
const int GI_PARTIAL_STATE = GI_PARTIAL + (3 * GI_FINE * GI_FINE + 1) / 2;
// Triangles one step of a fine capture looks at. A capture group loops over all of them, so this bounds its latency.
const int GI_CHUNK = 2304;
// Reach of a capture along each axis, in metres
const float GI_REACH = 64.f;

int giVolumeIndex, giBlock, giProbeCount;
float giSpacing;
vec3 giCentre;
uvec4 giLamps = uvec4(0u);

void readVolume()
{
    giVolumeIndex = GI_VOLUME;
    const ivec4 cells = dvd_LightingVolumes[giVolumeIndex]._cells;
    giProbeCount = cells.x * cells.y * cells.z;
    giBlock = cells.w;
    giCentre = dvd_LightingVolumes[giVolumeIndex]._centre.xyz;
    giSpacing = dvd_LightingVolumes[giVolumeIndex]._centre.w;
}

ivec3 probeCell(in int probe)
{
    const ivec3 cells = dvd_LightingVolumes[giVolumeIndex]._cells.xyz;
    return ivec3(probe % cells.x, probe / cells.x % cells.y, probe / (cells.x * cells.y)) - cells / 2;
}

int captureBase(in int probe)
{
    return GI_CAPTURES + GI_CAPTURE_ELEMENTS * probe;
}

// Changes with the simplified world, so that every probe looks again.
uint captureKey(in ivec3 cell)
{
    uint h = giKey(cell) ^ (uint(dvd_LightingVolumes[giVolumeIndex]._offsets.z) * 2654435761u);
    h *= 16777619u;
    return max(1u, h ^ (h >> 15u));
}

uvec2 captured(in int base, in int pixel)
{
    const uvec4 pair = giProbes[base + 1 + pixel / 2];
    return (pixel & 1) == 0 ? pair.xy : pair.zw;
}

uint packOffset(in vec3 offset)
{
    const uvec3 q = uvec3(ivec3(round(clamp(offset / giSpacing, -.49f, .49f) * 254.f))) & 255u;
    return q.x << 8u | q.y << 16u | q.z << 24u;
}

uvec4 packAxis(in vec3 positive, in vec3 negative, in uint metadata)
{
    const vec3 a = min(positive, vec3(65504.f));
    const vec3 b = min(negative, vec3(65504.f));
    return uvec4(packHalf2x16(a.rg), packHalf2x16(b.rg), packHalf2x16(vec2(a.b, b.b)), metadata);
}

//--------------------------------------------- Lights ---------------------------------------------

bool castsShadows(in Light light)
{
    return (light._options.w & 1) != 0;
}

vec3 lampPosition(in Light light)
{
    return (PushData0 * vec4(light._positionWV.xyz, 1.f)).xyz;
}

void rectangleAxes(in Light light, out vec3 halfU, out vec3 halfV)
{
    const vec3 right = vec3(unpackHalf2x16(uint(light._options.z)), intBitsToFloat(light._options.w & ~1));
    const vec3 up = normalize(cross(right, light._directionWV.xyz));
    halfU = cross(light._directionWV.xyz, up) * light._colour.w;
    halfV = up * light._directionWV.w;
}

// Signed solid angle from the perpendicular foot to a corner on the emitter plane.
float rectangleCorner(in float x, in float y, in float height)
{
    return atan(x * y, height * sqrt(x * x + y * y + height * height));
}

// Projected emitter area over distance squared, integrated exactly over each quadrant.
vec4 rectangleAngles(in Light light, in vec3 toCentre, in vec3 halfU, in vec3 halfV, in float height)
{
    const vec2 extent = vec2(light._colour.w, light._directionWV.w);
    const vec2 centre = vec2(dot(toCentre, halfU), dot(toCentre, halfV)) / extent;
    float omega[9];
    for (int i = 0; i < 9; ++i)
    {
        const vec2 corner = centre + extent * vec2(i % 3 - 1, i / 3 - 1);
        omega[i] = rectangleCorner(corner.x, corner.y, height);
    }
    vec4 angles;
    for (int i = 0; i < 4; ++i)
    {
        const int base = i + i / 2;
        angles[i] = max(0.f, omega[base] + omega[base + 4] - omega[base + 1] - omega[base + 3]);
    }
    return angles;
}

float pointAttenuation(in float distanceToLight, in float radius)
{
    return Squared(Saturate(1.f - Squared(distanceToLight) / Squared(max(radius, M_EPSILON))));
}

float spotAttenuation(in Light light, in float distanceToLight, in float theta)
{
    const float inner = light._directionWV.w;
    const float outer = light._colour.w;
    const float cone = inner > outer ? Saturate((theta - outer) / (inner - outer)) : step(outer, theta);
    const float radius = mix(SpotConeSlantHeight(light), light._positionWV.w, 1.f - cone);
    return Saturate(1.f - Squared(distanceToLight) / Squared(max(radius, M_EPSILON))) * cone;
}

// The light list is sorted by distance to the camera. A volume keeps the lamps that reach it most, wherever the camera is.
int lightCount()
{
    return int(min(4u, DIRECTIONAL_LIGHT_COUNT) + giProbes[GI_LIGHT_CHANGE].z);
}

Light giLight(in int j)
{
    const int k = j - int(DIRECTIONAL_LIGHT_COUNT);
    return dvd_LightSource[k < 0 ? uint(j) : bitfieldExtract(giProbes[GI_LAMP_LIST][k >> 1], 16 * (k & 1), 16)];
}

uint pickLamps()
{
    const vec3 halfSize = .5f * vec3(dvd_LightingVolumes[giVolumeIndex]._cells.xyz) * giSpacing;
    float best[GI_LAMPS];
    uint place[GI_LAMPS], count = 0u;
    const uint end = DIRECTIONAL_LIGHT_COUNT + min(256u, POINT_LIGHT_COUNT + SPOT_LIGHT_COUNT);
    for (uint j = DIRECTIONAL_LIGHT_COUNT; j < end; ++j)
    {
        const Light l = dvd_LightSource[j];
        if (!castsShadows(l))
        {
            continue;
        }
        const float gap = length(max(abs(giLocal(giVolumeIndex, lampPosition(l))) - halfSize, vec3(0.f))) / max(l._positionWV.w, .001f);
        const float score = max(l._colour.r, max(l._colour.g, l._colour.b)) * (1.f - gap);
        if (score <= 0.f || (count == uint(GI_LAMPS) && score <= best[GI_LAMPS - 1]))
        {
            continue;
        }
        uint k = min(count, uint(GI_LAMPS) - 1u);
        for (; k > 0u && best[k - 1u] < score; --k)
        {
            best[k] = best[k - 1u];
            place[k] = place[k - 1u];
        }
        best[k] = score;
        place[k] = j;
        count = min(uint(GI_LAMPS), count + 1u);
    }
    uvec4 lamps = uvec4(0u);
    for (uint k = 0u; k < count; ++k)
    {
        lamps[k >> 1u] |= place[k] << (16u * (k & 1u));
    }
    giProbes[GI_LAMP_LIST] = lamps;
    return count;
}

// Decides which lamp cubes and whether the sun map need drawing. A cube depends on its lamp's position only.
void placeLamps()
{
    if (gl_WorkGroupID.x != 0u || GI_LANE != 0)
    {
        return;
    }
    const bool first = GI_STEP == 0;
    const bool newGeometry = (GI_OPTIONS & GI_NEW_GEOMETRY) != 0u;
    const uint valid = first || newGeometry ? 0u : giProbes[GI_LAMP_CACHE].z;
    uvec4 change = first ? uvec4(0u) : giProbes[GI_LIGHT_CHANGE];
    change.z = pickLamps();
    giProbes[GI_LIGHT_CHANGE] = change;

    uint slots = 0u, redraw = 0u, used = 0u, pending = 0u;
    float lamps = 0.f;
    const int count = int(change.z);
    for (int k = 0; k < count; ++k)
    {
        const Light l = giLight(k + int(DIRECTIONAL_LIGHT_COUNT));
        const vec3 position = lampPosition(l);
        lamps += dot(l._colour.rgb, vec3(1.f));
        int slot = 0;
        for (; slot < GI_LAMPS; ++slot)
        {
            if ((valid & (1u << slot)) != 0u && distance(position, uintBitsToFloat(giProbes[GI_DRAWN_LAMP(slot)].xyz)) <= GI_LAMP_MOVED)
            {
                break;
            }
        }
        if (slot == GI_LAMPS)
        {
            pending |= 1u << k;
            continue;
        }
        used |= 1u << slot;
        slots = bitfieldInsert(slots, uint(slot), 4 * k, 4);
    }
    // Every lamp owns at most one slot, so a free one always remains. Fill empty slots first and keep the cubes of lamps
    // that may return to the list.
    for (int k = 0; k < count; ++k)
    {
        if ((pending & (1u << k)) == 0u)
        {
            continue;
        }
        const uint empty = ~(used | valid) & 0xffu;
        const int slot = findLSB(empty != 0u ? empty : ~used & 0xffu);
        used |= 1u << slot;
        redraw |= 1u << slot;
        slots = bitfieldInsert(slots, uint(slot), 4 * k, 4);
        giProbes[GI_DRAWN_LAMP(slot)] = uvec4(floatBitsToUint(lampPosition(giLight(k + int(DIRECTIONAL_LIGHT_COUNT)))), 0u);
    }

    const vec4 sun = DIRECTIONAL_LIGHT_COUNT > 0u ? vec4(normalize(mat3(PushData0) * dvd_LightSource[0]._directionWV.xyz),
                                                         dot(dvd_LightSource[0]._colour.rgb, vec3(1.f))) : vec4(0.f);
    const vec4 drawn = uintBitsToFloat(giProbes[GI_DRAWN_SUN]);
    const float lastLamps = uintBitsToFloat(change.y);
    // Captures use the sun map as scratch, so it only lasts once they have ended.
    const bool capturing = (GI_OPTIONS & GI_CAPTURING) != 0u;
    const bool moved = first || newGeometry || distance(sun.xyz, drawn.xyz) > 1e-4f;
    if (capturing || moved || (GI_OPTIONS & GI_NEW_SKY) != 0u || redraw != 0u ||
        abs(sun.w - drawn.w) > .01f * drawn.w || abs(lamps - lastLamps) > .01f * lastLamps)
    {
        giProbes[GI_DRAWN_SUN] = floatBitsToUint(moved ? sun : vec4(drawn.xyz, sun.w));
        giProbes[GI_LIGHT_CHANGE] = uvec4(uint(GI_STEP), floatBitsToUint(lamps), change.z, 0u);
    }
    giProbes[GI_LAMP_CACHE] = uvec4(slots, redraw, valid | redraw, uint(capturing || moved));
}

//--------------------------------------------- Shadows ---------------------------------------------

// Cyclic coordinates on each face, in the orientation the lamp cubes use.
vec3 facePosition(in vec3 p, in int face)
{
    vec3 q = face < 2 ? p.yzx : face < 4 ? p.zxy : p;
    q.z *= (face & 1) == 0 ? 1.f : -1.f;
    return q;
}

// Homogeneous edge equations avoid dividing vertices behind the near plane.
bool coverage(in vec3 edges, in float determinant)
{
    return determinant > 0.f ? all(greaterThanEqual(edges, vec3(0.f))) : all(lessThanEqual(edges, vec3(0.f)));
}

bool outsideFace(in vec3 a, in vec3 b, in vec3 c, in float extent)
{
    const vec4 qa = vec4(a.xy, -a.xy) - a.z * extent;
    const vec4 qb = vec4(b.xy, -b.xy) - b.z * extent;
    const vec4 qc = vec4(c.xy, -c.xy) - c.z * extent;
    return any(greaterThan(min(qa, min(qb, qc)), vec4(0.f)));
}

mat3 sunBasis(in vec3 axis)
{
    const vec3 x = normalize(cross(abs(axis.y) < .95f ? vec3(0.f, 1.f, 0.f) : vec3(1.f, 0.f, 0.f), axis));
    return mat3(x, cross(axis, x), axis);
}

// The probe grid and a margin for the surfaces its outer probes see
float sunRadius()
{
    return .5f * length(vec3(dvd_LightingVolumes[giVolumeIndex]._cells.xyz)) * giSpacing + 4.f;
}

int lampBase(in int lamp, in int face)
{
    return GI_SUN_SIZE * GI_SUN_SIZE + (6 * int(bitfieldExtract(giLamps.x, 4 * lamp, 4)) + face) * GI_LAMP_SIZE * GI_LAMP_SIZE;
}

float readDepth(in int pixel)
{
    return uintBitsToFloat(giProbes[GI_SHADOW + pixel / 4][pixel % 4]);
}

void rasterShadow(in vec3 a, in vec3 b, in vec3 c, in int size, in int base, in bool sun)
{
    const vec3 A = sun ? vec3(a.xy, 1.f) : a;
    const vec3 B = sun ? vec3(b.xy, 1.f) : b;
    const vec3 C = sun ? vec3(c.xy, 1.f) : c;
    if (outsideFace(A, B, C, 1.f))
    {
        return;
    }
    const mat3 edges = mat3(cross(B, C), cross(C, A), cross(A, B));
    const float det = dot(A, edges[0]);
    if (abs(det) < 1e-10f)
    {
        return;
    }
    ivec2 lo = ivec2(0), hi = ivec2(size - 1);
    if (min(A.z, min(B.z, C.z)) > .001f)
    {
        const vec2 u = A.xy / A.z, v = B.xy / B.z, w = C.xy / C.z;
        lo = ivec2(clamp((min(u, min(v, w)) * .5f + .5f) * size, 0.f, float(size - 1)));
        hi = ivec2(clamp((max(u, max(v, w)) * .5f + .5f) * size, 0.f, float(size - 1)));
    }
    const ivec2 extent = hi - lo + 1;
    for (int k = GI_LANE; k < extent.x * extent.y; k += 64)
    {
        const ivec2 texel = lo + ivec2(k % extent.x, k / extent.x);
        const vec3 w = vec3((vec2(texel) + .5f) * (2.f / float(size)) - 1.f, 1.f) * edges;
        if (!coverage(w, det))
        {
            continue;
        }
        const float d = sun ? GI_SUN_DEPTH + dot(w, vec3(a.z, b.z, c.z)) / det : det / (w.x + w.y + w.z);
        if (d > .002f)
        {
            const int pixel = base + texel.x + size * texel.y;
            atomicMin(giProbes[GI_SHADOW + pixel / 4][pixel % 4], floatBitsToUint(d));
        }
    }
}

// One group per triangle. The shadows come from the world the probes see, whatever the camera shows.
void drawShadows()
{
    const int i = int(gl_WorkGroupID.x);
    if (i >= GI_TRIANGLES)
    {
        return;
    }
    vec3 a, b, c;
    if (DIRECTIONAL_LIGHT_COUNT > 0u && giLamps.w != 0u)
    {
        giTriangle(i, giCentre, a, b, c);
        const mat3 basis = sunBasis(normalize(mat3(PushData0) * dvd_LightSource[0]._directionWV.xyz));
        const vec3 scale = vec3(vec2(1.f / sunRadius()), 1.f);
        rasterShadow((a * basis) * scale, (b * basis) * scale, (c * basis) * scale, GI_SUN_SIZE, 0, true);
    }
    const int lamps = lightCount() - int(DIRECTIONAL_LIGHT_COUNT);
    for (int k = 0; k < lamps; ++k)
    {
        if ((giLamps.y & (1u << bitfieldExtract(giLamps.x, 4 * k, 4))) == 0u)
        {
            continue;
        }
        giTriangle(i, lampPosition(giLight(k + int(DIRECTIONAL_LIGHT_COUNT))), a, b, c);
        for (int face = 0; face < 6; ++face)
        {
            rasterShadow(facePosition(a, face), facePosition(b, face), facePosition(c, face), GI_LAMP_SIZE, lampBase(k, face), false);
        }
    }
}

float sunVisibility(in vec3 p, in mat3 basis)
{
    const vec3 q = (p - giCentre) * basis;
    const float radius = sunRadius();
    const vec2 uv = q.xy / radius;
    if (any(greaterThanEqual(abs(uv), vec2(1.f))))
    {
        return 0.f;
    }
    const ivec2 texel = min(ivec2((uv * .5f + .5f) * float(GI_SUN_SIZE)), ivec2(GI_SUN_SIZE - 1));
    const float bias = max(.05f, 1.33f * 2.f * radius / float(GI_SUN_SIZE));
    return step(q.z + GI_SUN_DEPTH - bias, readDepth(texel.x + GI_SUN_SIZE * texel.y));
}

float lampVisibility(in vec3 fromLamp, in int lamp)
{
    const vec3 size = abs(fromLamp);
    const int axis = size.x >= max(size.y, size.z) ? 0 : size.y >= size.z ? 1 : 2;
    const int face = 2 * axis + int(fromLamp[axis] < 0.f);
    const vec3 q = facePosition(fromLamp, face);
    const ivec2 texel = clamp(ivec2((q.xy / max(.0001f, q.z) * .5f + .5f) * float(GI_LAMP_SIZE)), ivec2(0), ivec2(GI_LAMP_SIZE - 1));
    // A texel covers more of the surface with distance
    const float bias = .03f + .02f * q.z;
    return step(q.z - bias, readDepth(lampBase(lamp, face) + texel.x + GI_LAMP_SIZE * texel.y));
}

//--------------------------------------------- Capture planning ---------------------------------------------

// A plan counts the probes that want a capture, first looks before fine ones and nearest to the camera first. Each capture
// then charges the buckets ahead of it against the budget and waits for a later step if they use it up. The counts are
// followed by the first looks taken, then the work granted and wanted in 1/256 first looks.
const int GI_RINGS = 9;
const float GI_RING_SIZE = 6.f;
const int GI_BUCKETS = 2 * GI_RINGS;
const int GI_PLAN_FIRST_LOOKS = GI_BUCKETS;
const int GI_PLAN_GRANTED = GI_BUCKETS + 2;
const int GI_PLAN_WANTED = GI_BUCKETS + 3;
const int GI_PLAN_ELEMENTS = 6;
const float GI_PLAN_UNIT = 256.f;
// Coarse captures that take as long as a whole fine one, per triangle visited
const float GI_FINE_WEIGHT = 6.f;

uint planCount(in int i)
{
    return giProbes[GI_PLAN + i / 4][i % 4];
}

void planAdd(in int i, in uint value)
{
    atomicAdd(giProbes[GI_PLAN + i / 4][i % 4], value);
}

int captureSteps()
{
    return max(1, (GI_TRIANGLES + GI_CHUNK - 1) / GI_CHUNK);
}

float captureWeight(in int bucket)
{
    return bucket < GI_RINGS ? 1.f : GI_FINE_WEIGHT / float(captureSteps());
}

// The priority bucket of a probe that wants work, or -1
int captureBucket(in int probe)
{
    const ivec3 cell = probeCell(probe);
    const uvec4 header = giProbes[captureBase(probe)];
    const bool seen = GI_STEP > 0 && header.w == captureKey(cell);
    if (seen && (header.x & 255u) == uint(GI_FINE))
    {
        return -1;
    }
    const float range = distance(giPlace(giVolumeIndex, cell), PushData0[3].xyz);
    return (seen ? GI_RINGS : 0) + min(GI_RINGS - 1, int(range / GI_RING_SIZE));
}

void planCaptures()
{
    const int probe = int(gl_GlobalInvocationID.x);
    if (probe >= giProbeCount)
    {
        return;
    }
    const int bucket = captureBucket(probe);
    if (bucket >= 0)
    {
        planAdd(bucket, 1u);
        planAdd(GI_PLAN_WANTED, uint(captureWeight(bucket) * GI_PLAN_UNIT + .5f));
    }
}

bool captureGranted(in int bucket, in uint key)
{
    const float allowance = GI_BUDGET / float(max(GI_TRIANGLES, 1));
    float room = allowance;
    for (int b = 0; b < bucket; ++b)
    {
        if (room <= 0.f)
        {
            return false;
        }
        room -= float(planCount(b)) * captureWeight(b);
    }
    const float weight = captureWeight(bucket);
    const uint mine = planCount(bucket);
    if (room >= float(mine) * weight)
    {
        return true;
    }
    // Allow at least one unit in the leading bucket, even with a tiny budget.
    const float units = room == allowance ? max(room / weight, 1.f) : room / weight;
    if (units < 1.f)
    {
        return false;
    }
    // Split the last bucket by a hash, so the choice is stable within a step.
    uint h = key * 2654435761u;
    h ^= h >> 16u;
    // A fixed hash can leave a tiny allowance with no probe on every step.
    if (units < 8.f)
    {
        h += uint(GI_STEP);
    }
    return h % mine < uint(units);
}

//--------------------------------------------- Capture ---------------------------------------------

shared uint zBuffer[6 * GI_FINE * GI_FINE];
shared uint captureSides[2];

// Bounds of each block of 64 triangles, in the start of the sun map. The shadow phase clears it after the captures.
void buildBlockBounds()
{
    const int block = int(gl_GlobalInvocationID.x);
    const int first = block * 64;
    if (first >= GI_TRIANGLES)
    {
        return;
    }
    vec3 lo = vec3(1e30f);
    vec3 hi = -lo;
    for (int i = first; i < min(first + 64, GI_TRIANGLES); ++i)
    {
        vec3 a, b, c;
        giTriangle(i, vec3(0.f), a, b, c);
        lo = min(lo, min(a, min(b, c)));
        hi = max(hi, max(a, max(b, c)));
    }
    giProbes[GI_SHADOW + 2 * block] = uvec4(floatBitsToUint(lo), 0u);
    giProbes[GI_SHADOW + 2 * block + 1] = uvec4(floatBitsToUint(hi), 0u);
}

bool outsideCapture(in int triangle, in vec3 centre)
{
    const int index = GI_SHADOW + 2 * (triangle / 64);
    const vec3 lo = uintBitsToFloat(giProbes[index].xyz);
    const vec3 hi = uintBitsToFloat(giProbes[index + 1].xyz);
    return any(greaterThan(max(lo - centre, centre - hi), vec3(GI_REACH + .01f)));
}

// The texels a triangle can cover. One that crosses the eye plane can cover any of them.
ivec4 texelBounds(in vec3 a, in vec3 b, in vec3 c, in int width)
{
    if (min(a.z, min(b.z, c.z)) <= .001f)
    {
        return ivec4(0, 0, width - 1, width - 1);
    }
    const vec2 u = a.xy / a.z;
    const vec2 v = b.xy / b.z;
    const vec2 w = c.xy / c.z;
    const vec2 lo = min(u, min(v, w)) * (.5f * float(width)) + .5f * float(width - 1);
    const vec2 hi = max(u, max(v, w)) * (.5f * float(width)) + .5f * float(width - 1);
    return ivec4(clamp(ceil(lo - .001f), 0.f, float(width)), clamp(floor(hi + .001f), -1.f, float(width - 1)));
}

void rasterFace(in int face, in mat3 edges, in float det, in int i, in int width, in ivec4 bounds)
{
    const int area = width * width;
    const ivec2 size = bounds.zw - bounds.xy + 1;
    if (any(lessThanEqual(size, ivec2(0))))
    {
        return;
    }
    ivec2 texel = bounds.xy;
    for (int k = 0; k < size.x * size.y; ++k)
    {
        const int t = texel.x + width * texel.y;
        const vec3 w = vec3(faceUV(texel, width), 1.f) * edges;
        const bool endRow = texel.x == bounds.z;
        texel.x = endRow ? bounds.x : texel.x + 1;
        texel.y += int(endRow);
        if (!coverage(w, det))
        {
            continue;
        }
        const float d = det / (w.x + w.y + w.z);
        if (d > .005f && d < GI_REACH)
        {
            atomicMin(zBuffer[area * face + t], (uint(d * 1023.f) << 16u) | uint(i));
        }
    }
}

// The sides on which the next texel shows the same flat surface, as bits for -u, +u, -v and +v
uint flatSides(in int pixel, in int width, in vec3 p, in vec3 normal, in float plane)
{
    const vec2 steps[4] = vec2[4](vec2(-1.f, 0.f), vec2(1.f, 0.f), vec2(0.f, -1.f), vec2(0.f, 1.f));
    const int area = width * width;
    uint sides = 0u;
    for (int s = 0; s < 4; ++s)
    {
        const vec3 v = faceVector(pixel / area, faceUV(pixel % area, width) + steps[s] * (2.f / float(width)));
        const vec3 size = abs(v);
        const int axis = size.x >= max(size.y, size.z) ? 0 : size.y >= size.z ? 1 : 2;
        const vec2 uv = (axis == 0 ? v.yz : axis == 1 ? v.zx : v.xy) / size[axis];
        const ivec2 texel = clamp(ivec2((uv * .5f + .5f) * float(width)), ivec2(0), ivec2(width - 1));
        const uint winner = zBuffer[(2 * axis + (v[axis] < 0.f ? 1 : 0)) * area + texel.x + width * texel.y];
        if (winner == 0xffffffffu)
        {
            continue;
        }
        vec3 a, b, c;
        giTriangle(int(winner & 65535u), p, a, b, c);
        const vec3 n = normalize(cross(b - a, c - a));
        if (abs(dot(n, normal)) > .95f && abs(dot(a, normal) - plane) < .1f)
        {
            sides |= 1u << uint(s);
        }
    }
    return sides;
}

// How far a probe must step to stand clear of the surfaces its first look shows. A probe inside something solid steps out
// through the nearest back.
vec3 clearOffset(in vec3 p, in bool solid)
{
    const int area = GI_COARSE * GI_COARSE;
    const float clear = .25f * giSpacing, reach = .49f * giSpacing;
    vec3 offset = vec3(0.f);
    float nearest = giSpacing;
    for (int pass = solid ? 0 : 1; pass < 2; ++pass)
    {
        for (int k = 0; k < 6 * area; ++k)
        {
            if (zBuffer[k] == 0xffffffffu)
            {
                continue;
            }
            vec3 a, b, c;
            giTriangle(int(zBuffer[k] & 65535u), p, a, b, c);
            const vec3 normal = normalize(cross(b - a, c - a));
            const float plane = dot(a, normal);
            const vec3 v = faceVector(k / area, faceUV(k % area, GI_COARSE));
            if (abs(plane / dot(v, normal)) * length(v) > 1.5f * giSpacing)
            {
                continue;
            }
            const float gap = dot(offset, normal) - plane;
            // A positive plane distance means the probe sees the back of the surface.
            if (pass == 0 && plane > 0.f && plane < nearest)
            {
                nearest = plane;
                offset = normal * (plane + clear);
            }
            if (pass == 1 && plane <= 0.f && gap < clear)
            {
                offset += normal * (clear - gap);
            }
        }
    }
    if (solid && any(greaterThan(abs(offset), vec3(reach))))
    {
        return vec3(0.f);
    }
    return clamp(offset, -reach, reach);
}

// One group per probe. The first look is coarse. The fine one takes several steps and starts where the probe stepped to.
void captureProbe()
{
    const int probe = int(gl_WorkGroupID.x);
    if (probe >= giProbeCount)
    {
        return;
    }
    const int bucket = captureBucket(probe);
    if (bucket < 0)
    {
        return;
    }
    const ivec3 cell = probeCell(probe);
    const uint key = captureKey(cell);
    const int base = captureBase(probe);
    if (!captureGranted(bucket, key))
    {
        if (GI_STEP == 0 && GI_LANE == 0)
        {
            giProbes[base] = uvec4(0u);
        }
        return;
    }
    const bool fine = bucket >= GI_RINGS;
    if (GI_LANE == 0)
    {
        planAdd(GI_PLAN_GRANTED, uint(captureWeight(bucket) * GI_PLAN_UNIT + .5f));
        if (!fine)
        {
            planAdd(GI_PLAN_FIRST_LOOKS, 1u);
        }
    }

    const int width = fine ? GI_FINE : GI_COARSE;
    const int area = width * width;
    int first = 0, last = GI_TRIANGLES, part = 0, parts = 1;
    uint moved = 0u;
    if (fine)
    {
        const uvec4 state = giProbes[base + GI_PARTIAL_STATE];
        moved = state.w;
        part = state.x == key && state.z == giProbes[base].y ? int(state.y) : 0;
        parts = captureSteps();
        // Start each probe at a different part. Probes granted together then mix parts, whose cost differs.
        first = ((part + int(key % uint(parts))) % parts) * GI_CHUNK;
        last = parts > 1 ? min(GI_TRIANGLES, first + GI_CHUNK) : GI_TRIANGLES;
    }
    const vec3 p = giPlace(giVolumeIndex, cell) + giOffset(moved, giSpacing);
    if (GI_LANE < 2)
    {
        captureSides[GI_LANE] = 0u;
    }
    for (int k = GI_LANE; k < 6 * area; k += 64)
    {
        zBuffer[k] = part > 0 ? giProbes[base + GI_PARTIAL + k / 4][k % 4] : 0xffffffffu;
    }
    barrier();
    for (int i = first + GI_LANE; i < last; i += 64)
    {
        if (outsideCapture(i, p))
        {
            continue;
        }
        vec3 a, b, c;
        giTriangle(i, p, a, b, c);
        const vec3 e0 = cross(b, c), e1 = cross(c, a), e2 = cross(a, b);
        const float det = dot(a, e0);
        if (abs(det) < 1e-9f)
        {
            continue;
        }
        for (int face = 0; face < 6; ++face)
        {
            const vec3 fa = facePosition(a, face), fb = facePosition(b, face), fc = facePosition(c, face);
            // Only texel centres are sampled. Leave a small margin for rounding.
            if (outsideFace(fa, fb, fc, 1.0001f - 1.f / float(width)))
            {
                continue;
            }
            const mat3 edges = mat3(facePosition(e0, face), facePosition(e1, face), facePosition(e2, face));
            rasterFace(face, edges, det, i, width, fine ? texelBounds(fa, fb, fc, width) : ivec4(0, 0, width - 1, width - 1));
        }
    }
    barrier();
    if (part + 1 < parts)
    {
        for (int k = GI_LANE; k < 6 * area; k += 64)
        {
            giProbes[base + GI_PARTIAL + k / 4][k % 4] = zBuffer[k];
        }
        if (GI_LANE == 0)
        {
            giProbes[base + GI_PARTIAL_STATE] = uvec4(key, uint(part + 1), giProbes[base].y, moved);
        }
        return;
    }
    for (int k = GI_LANE; k < 6 * area; k += 64)
    {
        if (zBuffer[k] != 0xffffffffu)
        {
            vec3 a, b, c;
            giTriangle(int(zBuffer[k] & 65535u), p, a, b, c);
            atomicAdd(captureSides[dot(a, cross(b - a, c - a)) > 0.f ? 1 : 0], 1u);
        }
    }
    barrier();
    // Mostly the backs of surfaces: the probe sits inside something solid.
    const bool solid = captureSides[1] * 2u > uint(6 * area);
    if (GI_LANE == 0)
    {
        giProbes[base] = uvec4(uint(width) | moved, uint(GI_STEP), solid ? 2u : uint(fine), key);
        if (!fine)
        {
            giProbes[base + GI_PARTIAL_STATE] = uvec4(0u, 0u, 0u, packOffset(clearOffset(p, solid)));
        }
    }
    for (int k = GI_LANE; k < 3 * area; k += 64)
    {
        uvec4 pair = uvec4(0u);
        for (int t = 0; t < 2; ++t)
        {
            const uint winner = zBuffer[k * 2 + t];
            if (winner == 0xffffffffu)
            {
                continue;
            }
            const int i = int(winner & 65535u);
            vec3 a, b, c;
            giTriangle(i, p, a, b, c);
            vec3 normal = normalize(cross(b - a, c - a));
            if (dot(a, normal) > 0.f)
            {
                normal = -normal;
            }
            pair[t * 2] = (winner & 0xffff0000u) | uint(giTriangleSurface(i));
            pair[t * 2 + 1] = packSnorm4x8(vec4(normal, 0.f)) | flatSides(k * 2 + t, width, p, normal, dot(a, normal)) << 24u;
        }
        giProbes[base + 1 + k] = pair;
    }
}

#include "giRelight.cmn"

layout(local_size_x = 64) in;
void main()
{
    readVolume();
    switch (GI_PHASE)
    {
        case GI_PHASE_LAMPS:
            placeLamps();
            break;
        case GI_PHASE_PREPARE:
            buildBlockBounds();
            if (gl_GlobalInvocationID.x < uint(GI_PLAN_ELEMENTS))
            {
                giProbes[GI_PLAN + int(gl_GlobalInvocationID.x)] = uvec4(0u);
            }
            break;
        case GI_PHASE_PLAN:
            planCaptures();
            break;
        case GI_PHASE_CAPTURE:
            captureProbe();
            break;
        case GI_PHASE_CLEAR_SHADOWS:
        {
            // The sun map, then only the cubes this step redraws
            const int index = int(gl_GlobalInvocationID.x);
            giLamps = giProbes[GI_LAMP_CACHE];
            if (index < GI_SUN_ELEMENTS ? giLamps.w != 0u : (giLamps.y & (1u << ((index - GI_SUN_ELEMENTS) / GI_LAMP_ELEMENTS))) != 0u)
            {
                giProbes[GI_SHADOW + index] = uvec4(GI_SHADOW_EMPTY);
            }
            break;
        }
        case GI_PHASE_SHADOWS:
            giLamps = giProbes[GI_LAMP_CACHE];
            drawShadows();
            break;
        case GI_PHASE_RELIGHT:
            giLamps = giProbes[GI_LAMP_CACHE];
            relightProbe();
            break;
    }
}
