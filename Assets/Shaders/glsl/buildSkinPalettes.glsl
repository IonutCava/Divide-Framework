--Compute

// Copyright (c) 2026 DIVIDE-Studio

// Builds the skin palettes of a frame from clips, times and weights (SkinPalettePass.h). One workgroup builds one palette.
// PoseEvaluator (PoseEvaluation.h) is the reference and has to give the same result.

#define FIRST_JOB            uint(PushData0[0].x + 0.5f)
#define JOINT_COUNT          uint(PushData0[0].y + 0.5f)
#define PALETTE_SIZE         uint(PushData0[0].z + 0.5f)
#define USE_DUAL_QUATERNIONS (PushData0[0].w > 0.5f)

// These match SkinPalettePass.cpp
#define NO_WORD           0xFFFFFFFFu
#define WORDS_PER_JOB     4u
#define WORDS_PER_SOURCE  5u
#define WORDS_PER_JOINT   10u
#define WORDS_PER_INVERSE 12u

// Same as EPSILON_F32
#define EPSILON 1.1920929e-7f

// Offsets count vec4 values, as in boneTransforms.vert
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_BATCH, SKIN_PALETTES, std430) COMP_ONLY_W buffer dvd_SkinPaletteBlock
{
    vec4 dvd_SkinPalettes[];
};

// The parent of each joint, the joint of each palette entry, the inverse bind matrices, the bind pose and then every sample
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_BATCH, SKIN_SOURCE_DATA, std430) COMP_ONLY_R buffer dvd_PoseDataBlock
{
    uint dvd_PoseData[];
};

// One header per job: first palette value, first word of its data, number of sources and number of palette values.
// The data is either the sources, two for each layer, or the finished palette if there are no sources.
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_DRAW, SSBO_0, std430) COMP_ONLY_R buffer dvd_PaletteJobBlock
{
    uint dvd_PaletteJobs[];
};

struct Joint
{
    vec4 _rotation;
    vec3 _translation;
    vec3 _scale;
};

// The first three rows of a matrix that transforms column vectors
struct Affine
{
    vec4 _rows[3];
};

// Parent-relative transforms of the whole pose, three rows for each joint
shared vec4 g_localRows[MAX_JOINTS * 3u];

float jobFloat(in uint word)
{
    return uintBitsToFloat(dvd_PaletteJobs[word]);
}

float poseFloat(in uint word)
{
    return uintBitsToFloat(dvd_PoseData[word]);
}

vec4 poseVec4(in uint word)
{
    return uintBitsToFloat(uvec4(dvd_PoseData[word], dvd_PoseData[word + 1u], dvd_PoseData[word + 2u], dvd_PoseData[word + 3u]));
}

// Sample 0 is the bind pose
Joint fetchJoint(in uint sampleIndex, in uint joint)
{
    const uint firstSample = JOINT_COUNT + PALETTE_SIZE * (1u + WORDS_PER_INVERSE);
    const uint word = firstSample + (sampleIndex * JOINT_COUNT + joint) * WORDS_PER_JOINT;
    return Joint(poseVec4(word),
                 vec3(poseFloat(word + 4u), poseFloat(word + 5u), poseFloat(word + 6u)),
                 vec3(poseFloat(word + 7u), poseFloat(word + 8u), poseFloat(word + 9u)));
}

Joint interpolate(in Joint a, in Joint b, in float weight)
{
    const float shorterArc = dot(a._rotation, b._rotation) < 0.f ? -1.f : 1.f;
    const vec4 rotation = a._rotation * (1.f - weight) + b._rotation * (weight * shorterArc);
    const float rotationLength = length(rotation);
    return Joint(rotationLength > EPSILON ? rotation / rotationLength : vec4(0.f, 0.f, 0.f, 1.f),
                 mix(a._translation, b._translation, weight),
                 mix(a._scale, b._scale, weight));
}

Joint sampleSource(in uint sourceWord, in uint joint)
{
    const uint from = dvd_PaletteJobs[sourceWord];
    const uint to = dvd_PaletteJobs[sourceWord + 1u];
    const Joint first = fetchJoint(from, joint);
    if (from == to)
    {
        return first;
    }
    return interpolate(first, fetchJoint(to, joint), jobFloat(sourceWord + 2u));
}

float sourceWeight(in uint sourceWord, in uint joint)
{
    const uint maskWord = dvd_PaletteJobs[sourceWord + 4u];
    const float weight = jobFloat(sourceWord + 3u);
    return maskWord == NO_WORD ? weight : weight * jobFloat(maskWord + joint);
}

// EvaluateLayers in PoseEvaluation.cpp
Joint evaluateLayers(in uint firstSource, in uint sourceCount, in uint joint)
{
    Joint pose = fetchJoint(0u, joint);
    for (uint i = 0u; i < sourceCount; i += 2u)
    {
        const uint current = firstSource + i * WORDS_PER_SOURCE;
        const uint previous = current + WORDS_PER_SOURCE;
        const float currentWeight = sourceWeight(current, joint);
        const float previousWeight = sourceWeight(previous, joint);
        const float weight = currentWeight + previousWeight;
        if (weight <= 0.f)
        {
            continue;
        }

        Joint layer;
        if (previousWeight <= 0.f)
        {
            layer = sampleSource(current, joint);
        }
        else
        {
            layer = sampleSource(previous, joint);
            if (currentWeight > 0.f)
            {
                layer = interpolate(layer, sampleSource(current, joint), currentWeight / weight);
            }
        }

        if (weight >= 1.f - EPSILON)
        {
            pose = layer;
        }
        else
        {
            pose = interpolate(pose, layer, weight);
        }
    }
    return pose;
}

Affine toAffine(in Joint joint)
{
    const vec4 q = joint._rotation;
    const vec3 s = joint._scale;
    const vec3 t = joint._translation;
    return Affine(vec4[3](
        vec4((1.f - 2.f * (q.y * q.y + q.z * q.z)) * s.x, 2.f * (q.x * q.y - q.w * q.z) * s.y, 2.f * (q.x * q.z + q.w * q.y) * s.z, t.x),
        vec4(2.f * (q.x * q.y + q.w * q.z) * s.x, (1.f - 2.f * (q.x * q.x + q.z * q.z)) * s.y, 2.f * (q.y * q.z - q.w * q.x) * s.z, t.y),
        vec4(2.f * (q.x * q.z - q.w * q.y) * s.x, 2.f * (q.y * q.z + q.w * q.x) * s.y, (1.f - 2.f * (q.x * q.x + q.y * q.y)) * s.z, t.z)));
}

// Applies b first
Affine combine(in Affine a, in Affine b)
{
    Affine ret;
    for (uint i = 0u; i < 3u; ++i)
    {
        const vec4 row = a._rows[i];
        ret._rows[i] = row.x * b._rows[0] + row.y * b._rows[1] + row.z * b._rows[2] + vec4(0.f, 0.f, 0.f, row.w);
    }
    return ret;
}

Affine localTransform(in uint joint)
{
    return Affine(vec4[3](g_localRows[joint * 3u], g_localRows[joint * 3u + 1u], g_localRows[joint * 3u + 2u]));
}

Affine skinTransform(in uint entry)
{
    uint joint = dvd_PoseData[JOINT_COUNT + entry];
    if (joint == NO_WORD)
    {
        return Affine(vec4[3](vec4(1.f, 0.f, 0.f, 0.f), vec4(0.f, 1.f, 0.f, 0.f), vec4(0.f, 0.f, 1.f, 0.f)));
    }

    const uint word = JOINT_COUNT + PALETTE_SIZE + entry * WORDS_PER_INVERSE;
    Affine ret = Affine(vec4[3](poseVec4(word), poseVec4(word + 4u), poseVec4(word + 8u)));
    // Parents have a lower index than their children, so this ends
    while (joint != NO_WORD)
    {
        ret = combine(localTransform(joint), ret);
        joint = dvd_PoseData[joint];
    }
    return ret;
}

// Rotation of a transform without its scale. Util::ToDualQuaternion finds the same one by way of Euler angles, which is slightly
// less exact near 90 degrees.
vec4 extractRotation(in Affine transform)
{
    vec3 x = vec3(transform._rows[0].x, transform._rows[1].x, transform._rows[2].x);
    vec3 y = vec3(transform._rows[0].y, transform._rows[1].y, transform._rows[2].y);
    vec3 z = vec3(transform._rows[0].z, transform._rows[1].z, transform._rows[2].z);
    x = normalize(x);
    y = normalize(y - x * dot(x, y));
    z = z - x * dot(x, z);
    z = normalize(z - y * dot(y, z));
    if (dot(x, cross(y, z)) < 0.f)
    {
        x = -x;
        y = -y;
        z = -z;
    }

    const float trace = x.x + y.y + z.z;
    if (trace > 0.f)
    {
        const float root = sqrt(trace + 1.f);
        return vec4(vec3(y.z - z.y, z.x - x.z, x.y - y.x) * (0.5f / root), 0.5f * root);
    }
    if (x.x >= y.y && x.x >= z.z)
    {
        const float root = sqrt(1.f + x.x - y.y - z.z);
        return vec4(0.5f * root, vec3(x.y + y.x, x.z + z.x, y.z - z.y) * (0.5f / root));
    }
    if (y.y >= z.z)
    {
        const float root = sqrt(1.f + y.y - x.x - z.z);
        const vec3 others = vec3(x.y + y.x, y.z + z.y, z.x - x.z) * (0.5f / root);
        return vec4(others.x, 0.5f * root, others.yz);
    }
    const float root = sqrt(1.f + z.z - x.x - y.y);
    const vec3 others = vec3(x.z + z.x, y.z + z.y, x.y - y.x) * (0.5f / root);
    return vec4(others.xy, 0.5f * root, others.z);
}

void writeEntry(in uint firstValue, in uint entry, in Affine transform)
{
    const vec3 t = vec3(transform._rows[0].w, transform._rows[1].w, transform._rows[2].w);
    if (USE_DUAL_QUATERNIONS)
    {
        const vec4 q = extractRotation(transform);
        const uint value = firstValue + entry * 2u;
        dvd_SkinPalettes[value]      = q;
        dvd_SkinPalettes[value + 1u] = 0.5f * vec4(t * q.w + cross(t, q.xyz), -dot(t, q.xyz));
        return;
    }

    const uint value = firstValue + entry * 4u;
    dvd_SkinPalettes[value]      = vec4(transform._rows[0].x, transform._rows[1].x, transform._rows[2].x, 0.f);
    dvd_SkinPalettes[value + 1u] = vec4(transform._rows[0].y, transform._rows[1].y, transform._rows[2].y, 0.f);
    dvd_SkinPalettes[value + 2u] = vec4(transform._rows[0].z, transform._rows[1].z, transform._rows[2].z, 0.f);
    dvd_SkinPalettes[value + 3u] = vec4(t, 1.f);
}

layout(local_size_x = WORK_GROUP_SIZE) in;
void main()
{
    const uint header = (FIRST_JOB + gl_WorkGroupID.x) * WORDS_PER_JOB;
    const uint firstValue = dvd_PaletteJobs[header];
    const uint firstWord = dvd_PaletteJobs[header + 1u];
    const uint sourceCount = dvd_PaletteJobs[header + 2u];
    const uint valueCount = dvd_PaletteJobs[header + 3u];

    // The joint and palette counts are zero for finished palettes, so this is all that happens to them
    if (sourceCount == 0u)
    {
        for (uint i = gl_LocalInvocationID.x; i < valueCount; i += WORK_GROUP_SIZE)
        {
            const uint word = firstWord + i * 4u;
            dvd_SkinPalettes[firstValue + i] = vec4(jobFloat(word), jobFloat(word + 1u), jobFloat(word + 2u), jobFloat(word + 3u));
        }
    }

    for (uint joint = gl_LocalInvocationID.x; joint < JOINT_COUNT; joint += WORK_GROUP_SIZE)
    {
        const Affine local = toAffine(evaluateLayers(firstWord, sourceCount, joint));
        g_localRows[joint * 3u]      = local._rows[0];
        g_localRows[joint * 3u + 1u] = local._rows[1];
        g_localRows[joint * 3u + 2u] = local._rows[2];
    }

    memoryBarrierShared();
    barrier();

    for (uint entry = gl_LocalInvocationID.x; entry < PALETTE_SIZE; entry += WORK_GROUP_SIZE)
    {
        writeEntry(firstValue, entry, skinTransform(entry));
    }
}
