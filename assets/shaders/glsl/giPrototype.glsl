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

// Storage order matches ImportField. Every non-leaf word describes eight children.
int voxelIndex(ivec3 v, int width)
{
    return v.x + width*(v.y+(width/2)*v.z);
}

int baseCount()
{
    int n = GI_SIZE;
    return n*(n/2)*n;
}

int materialTable()
{
    int count = baseCount();
    return count + (count>>3) + (count>>6) + (count>>9);
}

#include "giSurface.cmn"

vec3 gridDirection(vec3 d)
{
    if (GI_STYLE == 1) d.xz = mat2(.610684,-.791874,.791874,.610684)*d.xz;
    return d;
}

vec3 gridPoint(vec3 p)
{
    if (GI_STYLE == 1) p -= vec3(749,6.4,48);
    return gridDirection(p)/GI_CELL + vec3(.5,.05,.5)*GI_SIZE;
}

bool inGrid(ivec3 v)
{
    return all(greaterThanEqual(v,ivec3(0))) && all(lessThan(v,ivec3(GI_SIZE,GI_SIZE/2,GI_SIZE)));
}

uint childBit(ivec3 v)
{
    return 1u << uint((v.x & 1) | ((v.y & 1) << 1) | ((v.z & 1) << 2));
}

// Descend only occupied children. Return the largest empty cell containing v.
int emptyWidth(ivec3 v)
{
    int n = GI_SIZE;
    int count = baseCount();
    int level2 = count + (count >> 3);
    int level3 = level2 + (count >> 6);
    uint mask = field[level3 + voxelIndex(v >> 3,n >> 3)];
    if (mask == 0u) return 8;
    if ((mask & childBit(v >> 2)) == 0u) return 4;
    mask = field[level2 + voxelIndex(v >> 2,n >> 2)];
    if ((mask & childBit(v >> 1)) == 0u) return 2;
    mask = field[count + voxelIndex(v >> 1,n >> 1)];
    return (mask & childBit(v)) == 0u ? 1 : 0;
}

float terrainDistance(vec3 p, out int surface)
{
    surface = GI_GROUND;
    ivec2 c = ivec2(floor(p.xz-vec2(621,-80)));
    if (any(lessThan(c,ivec2(0))) || any(greaterThanEqual(c,ivec2(256)))) return 1e6;
    uint column = field[int(field[materialTable()])+c.x+256*c.y];
    float above = p.y-uintBitsToFloat(column&~1u);
    if ((column&1u)!=0u && above>0. && above<9.)
    {
        surface = above>4. ? GI_LEAVES : GI_TRUNK;
        return 0.;
    }
    return min(above,max(.8,above-9.));
}

// Binary samples preserve the integrator's occupancy and finite-difference interface.
float sdf(vec3 p)
{
    ivec3 v = ivec3(floor(gridPoint(p)));
    if (inGrid(v) && field[voxelIndex(v,GI_SIZE)] != 0u) return 0.;
    if (GI_STYLE == 1)
    {
        int surface;
        return min(GI_CELL,terrainDistance(p,surface));
    }
    return GI_CELL;
}

// A grazing ray can round back to an integer plane even after crossing it.
ivec3 enteredVoxel(vec3 q, vec3 dir)
{
    vec3 cell = floor(q);
    cell -= mix(vec3(0.),step(q,cell),lessThan(dir,vec3(0.)));
    return clamp(ivec3(cell),ivec3(0),ivec3(GI_SIZE,GI_SIZE/2,GI_SIZE)-1);
}

// An isolated shell can have empty neighbours on both sides. Reconstruct the
// entry face for this case so a grazing ray's shading point leaves the shell.
vec3 entryNormal(vec3 hit, vec3 incoming)
{
    vec3 q = gridPoint(hit);
    vec3 d = gridDirection(incoming);
    ivec3 v = enteredVoxel(q,d);
    if (field[voxelIndex(v,GI_SIZE)] == 0u) return -incoming;
    vec3 offset = mix(vec3(v)+1.-q,q-vec3(v),greaterThan(d,vec3(0.)));
    vec3 dt = mix(offset/max(abs(d),vec3(1e-7)),vec3(1e6),lessThan(abs(d),vec3(1e-7)));
    int axis = dt.x <= dt.y && dt.x <= dt.z ? 0 : dt.y <= dt.z ? 1 : 2;
    vec3 normal = vec3(0.);
    normal[axis] = -sign(d[axis]);
    if (GI_STYLE == 1) normal.xz = mat2(.610684,.791874,-.791874,.610684)*normal.xz;
    return normal;
}

bool march(vec3 origin, vec3 ray, float limit, out vec3 hit, out int surface, out float throughput)
{
    throughput = 1.;
    vec3 start = gridPoint(origin);
    vec3 dir = gridDirection(ray);
    bvec3 parallelAxis = lessThan(abs(dir),vec3(1e-7));
    vec3 inv = GI_CELL/mix(dir,vec3(1.),parallelAxis);
    vec3 bounds = vec3(GI_SIZE,GI_SIZE/2,GI_SIZE);
    bool outside = any(bvec3(parallelAxis.x && (start.x<0. || start.x>=bounds.x),
                             parallelAxis.y && (start.y<0. || start.y>=bounds.y),
                             parallelAxis.z && (start.z<0. || start.z>=bounds.z)));
    vec3 a = -start*inv;
    vec3 b = (bounds-start)*inv;
    vec3 nearPlane = mix(min(a,b),vec3(-1e6),parallelAxis);
    vec3 farPlane = mix(max(a,b),vec3(1e6),parallelAxis);
    float enter = max(nearPlane.x,max(nearPlane.y,nearPlane.z));
    float leave = outside ? -1. : min(farPlane.x,min(farPlane.y,farPlane.z));
    float epsilon = .0002*GI_CELL;
    float t = GI_CELL*.35;
    if (GI_STYLE != 1)
    {
        t = max(t,enter+epsilon);
        limit = min(limit,leave);
    }
    for (int i=0; i<384 && t<limit; ++i)
    {
        hit = origin+ray*t;
        vec3 q = start+dir*(t/GI_CELL);
        float nextT = t<enter ? enter+epsilon : limit;
        bool occupied = false;
        if (t >= enter && t < leave)
        {
            ivec3 v = enteredVoxel(q,dir);
            int width = emptyWidth(v);
            if (width == 0)
            {
                occupied = true;
                surface = int(field[voxelIndex(v,GI_SIZE)] >> 8u);
            }
            else
            {
                vec3 edge = vec3((v / width)*width) + step(vec3(0.),dir)*float(width);
                vec3 crossing = mix((edge-start)*inv,vec3(1e6),parallelAxis);
                nextT = min(crossing.x,min(crossing.y,crossing.z))+epsilon;
            }
        }
        if (GI_STYLE == 1)
        {
            int ground;
            float d = terrainDistance(hit,ground);
            if (d < GI_CELL*.15 && (!occupied || d < 0.))
            {
                occupied = true;
                surface = ground;
            }
            nextT = min(nextT,t+max(GI_CELL*.42,d-GI_CELL*.35));
        }
        if (occupied)
        {
            if (!giFoliage(surface,hit) || PushData1[3].x>0.) return true;
            throughput *= .48;
            t += 2.;
        }
        else t = max(t+epsilon,nextT);
    }
    if (t < limit) throughput = 0.;
    return false;
}

#include "giUpdate.cmn"
