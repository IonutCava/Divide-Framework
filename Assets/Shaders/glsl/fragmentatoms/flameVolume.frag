// Copyright (c) 2026 DIVIDE-Studio
#ifndef FLAME_VOLUME_FRAG_
#define FLAME_VOLUME_FRAG_

// A small open fire, ray-marched through rising noise. It stands upright in the world, whatever the emitter's rotation.

#include "flameBounds.cmn"

#define FLAME_STEPS 32

float flameHash(in ivec3 cell)
{
    const uvec3 v = uvec3(cell) * uvec3(1597334673u, 3812015801u, 2798796415u);
    uint n = v.x ^ v.y ^ v.z;
    n = (n ^ (n >> 15u)) * 1597334673u;
    n ^= n >> 13u;
    return float(n & 0xffffffu) * (1.f / 16777216.f);
}

float flameNoise(in vec3 p)
{
    const ivec3 c = ivec3(floor(p));
    const vec3 f = fract(p);
    const vec3 u = f * f * (3.f - 2.f * f);
    const vec4 x0 = vec4(flameHash(c), flameHash(c + ivec3(0, 1, 0)), flameHash(c + ivec3(0, 0, 1)), flameHash(c + ivec3(0, 1, 1)));
    const vec4 x1 = vec4(flameHash(c + ivec3(1, 0, 0)), flameHash(c + ivec3(1, 1, 0)), flameHash(c + ivec3(1, 0, 1)), flameHash(c + ivec3(1, 1, 1)));
    const vec4 x = mix(x0, x1, u.x);
    const vec2 y = mix(x.xz, x.yw, u.y);
    return mix(y.x, y.y, u.z);
}

// p is relative to the base of the fire, in metres. Positive inside the flame. The noise stays put in the world, so flames in
// different places differ and a moving flame does not jump.
float flameField(in vec3 p, in vec2 baseXZ, in float radius, in float height, in float time)
{
    const float h = p.y / height;
    if (p.y <= 0.f || p.y >= FLAME_BOUND_HEIGHT(height))
    {
        return -1.f;
    }

    // Sway that grows with height
    const vec2 air = p.xz + baseXZ;
    const vec3 slow = vec3(air.x, p.y - time, air.y) * 3.1f;
    const vec3 quick = vec3(air.x, p.y - time * 0.93f, air.y) * vec3(8.f, 6.f, 8.f);
    const vec2 swayed = vec2(flameNoise(slow), flameNoise(slow + vec3(17.f, 0.f, 9.f))) * 0.22f
                      + vec2(flameNoise(quick), flameNoise(quick + vec3(5.f, 31.f, 11.f))) * 0.07f - 0.145f;
    const vec2 q = p.xz + swayed * (0.1f + 0.62f * h) + vec2(0.05f * h * h, 0.f);

    const float body = 1.f - dot(q, q) / Squared(radius) * (0.8f + 0.9f * h) - h * 1.05f;
    const float tear = 1.05f + 0.95f * h;
    const float roots = 0.95f * (1.f - smoothstep(0.f, 0.55f, h));
    // Most of the box is empty: skip the detail where no noise value could reach it
    if (body + 0.34f * tear + 0.38f * roots <= 0.f)
    {
        return -1.f;
    }

    const vec2 airQ = q + baseXZ;
    const float erosion = flameNoise(vec3(airQ.x, p.y - time * 1.43f, airQ.y) * vec3(11.f, 4.6f, 11.f)) * 0.58f
                        + flameNoise(vec3(airQ.x, p.y - time * 1.05f, airQ.y) * vec3(27.f, 11.f, 27.f) + vec3(5.f, 0.f, 0.f)) * 0.42f;
    // Separate roots between the logs
    const float gaps = flameNoise(vec3(airQ.x, p.y - time * 1.4f, airQ.y) * vec3(13.f, 2.2f, 13.f) + vec3(7.f, 0.f, 0.f));
    return (body - (erosion - 0.34f) * tear - (gaps - 0.38f) * roots) * smoothstep(0.f, 0.1f, h);
}

// eye and direction are in world space and sceneReach is the distance along the ray to the nearest opaque surface.
// Returns the light the flame adds and the coverage it is blended with. base.w is the radius of the fire.
vec4 marchFlame(in vec3 eye, in vec3 direction, in float sceneReach, in vec4 base, in float height, in float seed)
{
    // Slab and cylinder around the flame
    const float bound = FLAME_BOUND_RADIUS(base);
    const vec3 origin = eye - base.xyz;
    const float a = max(dot(direction.xz, direction.xz), 1e-12f); // Small enough for a ray straight down the flame
    const float b = dot(origin.xz, direction.xz);
    const float discriminant = b * b - a * (dot(origin.xz, origin.xz) - bound * bound);
    if (discriminant <= 0.f)
    {
        return vec4(0.f);
    }
    const float root = sqrt(discriminant);
    const float slope = abs(direction.y) > 1e-5f ? direction.y : 1e-5f;
    const vec2 slab = vec2(-origin.y, FLAME_BOUND_HEIGHT(height) - origin.y) / slope;
    const float near = max(max((-b - root) / a, min(slab.x, slab.y)), 0.f);
    const float far = min(min((-b + root) / a, max(slab.x, slab.y)), sceneReach);
    if (far <= near)
    {
        return vec4(0.f);
    }

    // Emitters with their own seed, and particles with their own size, flicker on their own
    const float phase = flameHash(ivec3(int(seed), int(floatBitsToUint(base.w) >> 8u), 0)) * 97.f;
    const float time = float(dvd_GameTimeMS) * 0.00068f + phase;
    const float stepLength = (far - near) / float(FLAME_STEPS);
    // Offset the samples per pixel so that thin tongues do not band
    const float jitter = fract(52.9829189f * fract(dot(gl_FragCoord.xy, vec2(0.06711056f, 0.00583715f))));
    vec3 light = vec3(0.f);
    float depth = 0.f;
    for (int i = 0; i < FLAME_STEPS; ++i)
    {
        const vec3 p = origin + direction * (near + (float(i) + jitter) * stepLength);
        const float f = flameField(p, base.xz, base.w, height, time);
        if (f > 0.f)
        {
            const float h = p.y / height;
            const float density = smoothstep(0.f, 0.2f, f);
            // Hottest low in the middle, cooling through orange to red towards the edges and tips
            const float heat = Saturate(f * 1.15f - h * 0.22f + 0.1f - 0.22f * (1.f - smoothstep(0.f, 0.22f, h)));
            const vec3 tint = vec3(1.f, 0.028f + 0.23f * pow(heat, 1.5f), 0.001f + 0.022f * pow(heat, 3.f));
            light += exp(-depth) * tint * density * (1.2f + 7.f * pow(heat, 1.7f)) * stepLength;
            depth += density * stepLength * 3.2f;
        }
    }
    if (depth <= 0.f)
    {
        return vec4(0.f);
    }
    // The blend multiplies by the coverage, so divide it back out: thin fringes still add their full light
    const float coverage = max(1.f - exp(-depth), 0.02f);
    return vec4(light / coverage, coverage);
}

#endif //FLAME_VOLUME_FRAG_
