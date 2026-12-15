--Compute
// Copyright (c) 2026 DIVIDE-Studio
// Throwaway, perspective, single-player smoke path. All rays are in view space.
#include "lightInput.cmn"
DESCRIPTOR_SET_RESOURCE(PER_DRAW, 0) uniform sampler2D screenDepth;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, 1) uniform sampler2D screenNormals;
#ifdef SCREEN_INDIRECT
DESCRIPTOR_SET_RESOURCE(PER_DRAW, 2) uniform sampler2D historyColour;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, 3) uniform sampler2D historyDepth;
#endif
#define LENS PushData1[0]
#define SETTINGS PushData1[1]

vec3 readNormal(ivec2 pixel)
{
    vec2 f = texelFetch(screenNormals,pixel,0).rg * 2. - 1.;
    vec3 n = vec3(f,1.-abs(f.x)-abs(f.y));
    n.xy -= sign(n.xy)*max(0.,-n.z);
    return normalize(n);
}

float viewDistance(float d)
{
    return LENS.w / (d + LENS.z);
}

bool outside(vec2 uv)
{
    return any(lessThan(uv,vec2(0))) || any(greaterThanEqual(uv,vec2(1)));
}

// Thin depth slab. Reject exits, silhouettes with a large depth jump and the receiver itself.
bool traceSurface(vec3 p, vec3 ray, out ivec2 hit, out vec3 surface)
{
    vec2 size = vec2(textureSize(screenDepth,0));
    for (int i = 1; i <= 8; ++i)
    {
        float t = float(i*i)/64.;
        vec3 q = p + ray*t;
        if (q.z >= -.01) return false;
        vec2 uv = q.xy*LENS.xy/(-q.z)*.5+.5;
        if (outside(uv)) return false;
        hit = ivec2(uv*size);
        float z = viewDistance(texelFetch(screenDepth,hit,0).r);
        float delta = -q.z-z;
        if (delta > .008 && delta < .12)
        {
            surface = vec3(((vec2(hit)+.5)/size*2.-1.)*z/LENS.xy,-z);
            return true;
        }
    }
    return false;
}

#ifdef SCREEN_INDIRECT
vec4 indirect(vec3 origin, vec3 normal)
{
    if (SETTINGS.z == 0.) return vec4(0);
    vec3 tangent = normalize(cross(abs(normal.y) < .95 ? vec3(0,1,0) : vec3(1,0,0),normal));
    vec3 bitangent = cross(normal,tangent);
    vec4 total = vec4(0);
    for (int i = 0; i < 6; ++i)
    {
        float a = float(i)*2.399963;
        float r2 = (float(i)+.5)/6.;
        vec3 dir = (tangent*cos(a)+bitangent*sin(a))*sqrt(r2) + normal*sqrt(1.-r2);
        ivec2 hit;
        vec3 surface;
        if (!traceSurface(origin,dir*1.2,hit,surface)) continue;
        if (dot(readNormal(hit),dir) >= -.05) continue;
        vec4 clip = PushData0*vec4(surface,1.);
        if (clip.w <= .01) continue;
        vec2 uv = clip.xy/clip.w*.5+.5;
        if (outside(uv)) continue;
        ivec2 previous = ivec2(uv*vec2(textureSize(historyDepth,0)));
        float storedZ = viewDistance(texelFetch(historyDepth,previous,0).r);
        if (abs(storedZ-clip.w) > max(.04,clip.w*.005)) continue;
        vec2 border = min(uv,1.-uv);
        float weight = smoothstep(0.,.04,min(border.x,border.y)) * (1.-smoothstep(.65,1.2,length(surface-origin)));
        vec3 colour = clamp(texelFetch(historyColour,previous,0).rgb,0.,8.);
        total += weight*vec4(colour,1.);
    }
    // Premultiplied replacement of just the covered part of the hemisphere.
    return total/6.;
}
#endif

#ifdef SCREEN_CONTACT
bool eligible(uint id)
{
    Light l = dvd_LightSource[id];
    return l._options.w != 0 && any(greaterThan(l._colour.rgb,vec3(.0))) &&
           (SETTINGS.w == 0. || uint(SETTINGS.w) == id+1u);
}

uint blocked(uint id, vec3 origin, vec3 dir, float distanceToLight)
{
    ivec2 hit;
    vec3 surface;
    return traceSurface(origin,dir*min(.45,distanceToLight),hit,surface) ? id+1u : 0u;
}

uvec2 contacts(vec3 origin, vec3 n)
{
    // Two directional slots (engine CSM limit) and two closest eligible locals.
    uvec4 ids = uvec4(0);
    uint count = 0u;
    uint dirs = uint(DIRECTIONAL_LIGHT_COUNT);
    for (uint i = 0u; i < dirs && count < 2u; ++i)
    {
        if (!eligible(i)) continue;
        vec3 dir = normalize(-dvd_LightSource[i]._directionWV.xyz);
        if (dot(n,dir) > .01) ids[count++] = blocked(i,origin,dir,.45);
    }
    vec2 best = vec2(1e8);
    uvec2 nearest = uvec2(0);
    uint end = dirs + min(32u,uint(POINT_LIGHT_COUNT+SPOT_LIGHT_COUNT));
    for (uint i = dirs; i < end; ++i)
    {
        if (!eligible(i)) continue;
        Light l = dvd_LightSource[i];
        vec3 delta = l._positionWV.xyz-origin;
        float d = length(delta);
        if (d <= .02 || d >= best.y || dot(n,delta) <= .0) continue;
        if (l._TYPE == LIGHT_SPOT)
        {
            if (spotAttenuation(l,d,dot(delta/d,normalize(-l._directionWV.xyz))) <= .0) continue;
        }
        else if (d >= l._positionWV.w) continue;
        if (d < best.x)
        {
            best.y = best.x;
            nearest.y = nearest.x;
            best.x = d;
            nearest.x = i;
        }
        else
        {
            best.y = d;
            nearest.y = i;
        }
    }
    for (int k = 0; k < 2; ++k)
    {
        if (best[k] < 1e8)
        {
            vec3 dir = (dvd_LightSource[nearest[k]]._positionWV.xyz-origin)/best[k];
            ids[k+2] = blocked(nearest[k],origin,dir,best[k]);
        }
    }
    return ids.xz | (ids.yw << 16u);
}
#endif

layout(local_size_x=8,local_size_y=8) in;
void main()
{
    ivec2 fullSize = textureSize(screenDepth,0);
    ivec2 size = (fullSize+1)/2;
    ivec2 tile = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(tile,size))) return;
    uint base = uint(SETTINGS.x);
    if (all(equal(tile,ivec2(0))))
    {
        giProbes[0].w = (giProbes[0].w & 3u) | ((uint(SETTINGS.y)&3u)<<2u) | ((uint(PushData1[2].x)&15u)<<4u) | (base<<8u);
        giProbes[base] = uvec4(size,0,0);
    }
    uint index = base+1u+uint(tile.y*size.x+tile.x);
    ivec2 pixel = min(tile*2+1,fullSize-1);
    float depth = texelFetch(screenDepth,pixel,0).r;
    float z = viewDistance(depth);
    uvec4 result = uvec4(0,0,0,floatBitsToUint(z));
    if (depth < INV_Z_TEST_SIGMA && z > .01 && z < 80.)
    {
        vec2 uv = (vec2(pixel)+.5)/vec2(fullSize);
        vec3 n = readNormal(pixel);
        vec3 origin = vec3((uv*2.-1.)*z/LENS.xy,-z) + n*max(.014,.001*z);
#ifdef SCREEN_INDIRECT
        vec4 light = indirect(origin,n);
        result.x = packUnorm4x8(vec4(log2(1.+light.rgb)*.25,light.a));
#elif defined(SCREEN_CONTACT)
        if (SETTINGS.y == 7.) result.x = giProbes[index].x;
#endif
#ifdef SCREEN_CONTACT
        result.yz = contacts(origin,n);
#endif
    }
    giProbes[index] = result;
}
