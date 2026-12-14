--Compute
// Copyright (c) 2026 DIVIDE-Studio
#include "lightInput.cmn"
#include "giProbes.cmn"
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_DRAW, 13, std430) COMP_ONLY_R buffer PrototypeField
{
    uint field[];
};

#define GI_SIZE int(PushData1[1].x)
#define GI_CELL PushData1[1].y
#define GI_STYLE int(PushData1[1].z)
#define GI_GRID int(PushData1[1].w)

// Distance in metres, albedo and fractional canopy transmission.
float worldField(vec3 p, out vec3 colour, out bool leaf)
{
    int n = GI_SIZE;
    vec3 local = p;
    if (GI_STYLE == 1)
    {
        local -= vec3(749,6.4,48);
        local.xz = mat2(.610684,-.791874,.791874,.610684) * local.xz;
    }
    vec3 q = local / GI_CELL + vec3(.5,.05,.5)*n;
    ivec3 size = ivec3(n,n/2,n);
    ivec3 v = clamp(ivec3(floor(q)),ivec3(0),size-1);
    uint value = field[v.x+n*(v.y+n/2*v.z)];
    colour = unpackUnorm4x8(value).yzw;
    leaf = GI_STYLE == 2 && colour.g > colour.r*2.0 && p.x > 4. && p.y > 3.;
    float d = float(value&127u) * ((value&128u)!=0u ? .57735 : -.57735);
    float outside = length(q-clamp(q,vec3(0),vec3(size)));
    d = (outside > 0. ? max(outside,d) : d)*GI_CELL;
    if (GI_STYLE == 1)
    {
        ivec2 t = ivec2(floor(p.xz-vec2(621,-80)));
        if (all(greaterThanEqual(t,ivec2(0))) && all(lessThan(t,ivec2(256))))
        {
            uint column = field[n*(n/2)*n+t.x+256*t.y];
            float above = p.y-uintBitsToFloat(column&~1u);
            if (above < d)
            {
                d = above;
                colour = vec3(.22,.26,.12);
            }
            if ((column&1u)!=0u && above>0. && above<9.)
            {
                leaf = above>4.;
                colour = leaf ? vec3(.07,.24,.04) : vec3(.19,.08,.03);
                d = 0.;
            }
            // Do not step over a crown when descending from clear sky.
            d = min(d,max(.8,above-9.));
        }
    }
    return d;
}

bool march(vec3 origin, vec3 ray, float limit, out vec3 hit, out vec3 albedo, out float throughput)
{
    throughput = 1.;
    float t = GI_CELL*.35;
    for (int i=0; i<128 && t<limit; ++i)
    {
        hit = origin+ray*t;
        bool leaf;
        float d = worldField(hit,albedo,leaf);
        if (d < GI_CELL*.15)
        {
            if (!leaf || PushData1[3].x > 0.) return true;
            throughput *= .48;
            t += 2.;
        }
        else t += max(GI_CELL*.42,d-GI_CELL*.35);
    }
    if (t < limit) throughput = 0.;
    return false;
}

float sdf(vec3 p)
{
    vec3 c;
    bool leaf;
    return worldField(p,c,leaf);
}

#include "giUpdate.cmn"
