--Compute
// Copyright (c) 2026 DIVIDE-Studio
// Throwaway compute rasteriser. No camera colour or depth inputs.
#include "lightInput.cmn"
#include "giProbes.cmn"
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_DRAW, 13, std430) COMP_ONLY_R buffer PrototypeField
{
    uint field[];
};
#define GI_STYLE int(PushData1[1].z)
#define GI_GRID int(PushData1[1].w)
#define GI_TOTAL (5*GI_GRID*GI_GRID*GI_GRID)
#define GI_TRIANGLES int(PushData1[1].x)
#define GI_NEAR_COUNT (2*GI_GRID*GI_GRID*GI_GRID)
#define GI_SHADOW (4+34*GI_TOTAL+120*GI_NEAR_COUNT)
#define GI_LANE int(gl_LocalInvocationID.x)

int materialTable() { return 0; }
#include "giSurface.cmn"

vec3 vertexAt(int base)
{
    return uintBitsToFloat(uvec3(field[base],field[base+1],field[base+2]));
}

void triangleAt(int index, vec3 centre, out vec3 a, out vec3 b, out vec3 c)
{
    int base = int(field[0])+10*index;
    a = vertexAt(base)-centre;
    b = vertexAt(base+3)-centre;
    c = vertexAt(base+6)-centre;
}

// Cyclic coordinates on each face. Use the same orientation for local shadow maps.
vec3 facePosition(vec3 p, int face)
{
    vec3 q = face<2 ? p.yzx : face<4 ? p.zxy : p;
    q.z *= (face&1)==0 ? 1. : -1.;
    return q;
}

vec3 faceVector(int face, vec2 uv)
{
    vec3 v = vec3(uv,(face&1)==0 ? 1. : -1.);
    return face<2 ? v.zxy : face<4 ? v.yzx : v;
}

// Each near probe has 120 more pairs than a far probe. Slots are
// contiguous by cascade even as the grid scrolls.
int captureBase(int slot)
{
    int probe = slot / 3;
    return 4 + 6*GI_TOTAL + 28*probe + 120*min(probe,GI_NEAR_COUNT);
}

uvec2 captured(int base, int pixel)
{
    uvec4 pair = giProbes[base+1+pixel/2];
    return (pixel&1)==0 ? pair.xy : pair.zw;
}

vec2 faceUV(int t, int width)
{
    return (vec2(t%width,t/width)+.5)*(2./float(width))-1.;
}

// Homogeneous edge equations avoid dividing vertices behind the near plane.
// Each covered sample interpolates reciprocal face depth.
bool coverage(vec3 edges, float determinant)
{
    return determinant>0. ? all(greaterThanEqual(edges,vec3(0))) :
                            all(lessThanEqual(edges,vec3(0)));
}

bool outside(vec3 a, vec3 b, vec3 c)
{
    vec4 qa = vec4(a.xy,-a.xy)-a.z;
    vec4 qb = vec4(b.xy,-b.xy)-b.z;
    vec4 qc = vec4(c.xy,-c.xy)-c.z;
    return any(greaterThan(min(qa,min(qb,qc)),vec4(0)));
}

uint giHeading()
{
#ifdef GI_FIXED_GRID
    return 0u;
#else
    return packSnorm4x8(vec4(-PushData0[2].xyz,0));
#endif
}

shared uint zBuffer[294];

// Spend the extra work near receivers and only while the grid is moving slowly.
bool refineProbe(int base, int probe, float spacing, int frame, vec3 forward)
{
    if (probe>=GI_NEAR_COUNT || giProbes[base].x!=3u) return false;
    uvec4 last = giProbes[1];
    vec3 prior = giCentre(uintBitsToFloat(last.xyz),unpackSnorm4x8(last.w).xyz,GI_GRID,spacing);
    vec3 centre = giCentre(PushData1[0].xyz,forward,GI_GRID,spacing);
    float motion = distance(centre,prior);
    // Visit one batch every third frame in motion. Phase advances on the
    // same clock so all batches get a turn, including on smaller grids.
    int cadence = motion>.01 ? 3 : 1;
    if (motion>.5 || frame%cadence!=0) return false;
    // Scale the number of batches with the proxy's triangle count. A small
    // proxy can retire coarse lighting sooner without a full-grid spike.
    int batches = clamp((GI_TRIANGLES*GI_GRID+4095)/4096,4,GI_GRID);
    // Neighbouring slots relight together. Stagger the rows across slices.
    int row = probe/GI_GRID;
    if ((row + row/GI_GRID + frame/cadence)%batches!=0) return false;
    // Off-axis hits matter at openings and along thin silhouettes.
    uint limit = uint(8.*spacing*1023.);
    for (int i=0; i<27; ++i)
    {
        uvec2 depth = giProbes[base+1+i].xz>>16u;
        if ((depth.x>0u && depth.x<limit) || (depth.y>0u && depth.y<limit)) return true;
    }
    return false;
}

void rasterFace(int face, mat3 edges, float det, int i, int width)
{
    int area = width*width;
    for (int t=0; t<area; ++t)
    {
        vec3 w = vec3(faceUV(t,width),1.)*edges;
        if (!coverage(w,det)) continue;
        float d = det/(w.x+w.y+w.z);
        if (d>.005 && d<64.)
            atomicMin(zBuffer[area*face+t],(uint(d*1023.)<<16u)|uint(i));
    }
}

void captureProbe()
{
    int n = GI_GRID;
    int id = int(gl_WorkGroupID.x);
    int level = id/(n*n*n);
    float spacing = giSpacing(level);
    vec3 forward = unpackSnorm4x8(giHeading()).xyz;
    ivec3 cell = ivec3(floor(giCentre(PushData1[0].xyz,forward,n,spacing)+.5))-n/2+ivec3(id%n,id/n%n,id/n/n%n);
    int slot = giSlot(cell,level,n);
    int base = captureBase(slot);
    uint key = giKey(cell);
    int frame = int(PushData1[0].w);
    bool cached = frame>0 && giProbes[base].w==key;
    if (cached && !refineProbe(base,slot/3,spacing,frame,forward)) return;
    vec3 p = (vec3(cell)+.5)*spacing;
    // The smallest grids need fine near samples immediately. Coarse
    // histories can brighten screened receivers beyond their short reach.
    bool fine = cached || (n<12 && level<2);
    int width = fine ? 7 : 3;
    int area = width*width;
    for (int k=GI_LANE; k<6*area; k+=64) zBuffer[k] = 0xffffffffu;
    barrier();
    for (int i=GI_LANE; i<GI_TRIANGLES; i+=64)
    {
        vec3 a,b,c;
        triangleAt(i,p,a,b,c);
        vec3 e0 = cross(b,c), e1 = cross(c,a), e2 = cross(a,b);
        float det = dot(a,e0);
        if (abs(det)<1e-9) continue;
        for (int f=0; f<6; ++f)
        {
            if (outside(facePosition(a,f),facePosition(b,f),facePosition(c,f))) continue;
            mat3 edges = mat3(facePosition(e0,f),facePosition(e1,f),facePosition(e2,f));
            // Preserve the fixed-grid coverage loop on small grids.
            if (n<12) rasterFace(f,edges,det,i,width);
            else if (fine) rasterFace(f,edges,det,i,7);
            else rasterFace(f,edges,det,i,3);
        }
    }
    barrier();
    if (GI_LANE==0) giProbes[base] = uvec4(width,frame,uint(cached),key);
    for (int k=GI_LANE; k<3*area; k+=64)
    {
        uvec4 pair = uvec4(0);
        for (int t=0; t<2; ++t)
        {
            uint winner = zBuffer[k*2+t];
            if (winner==0xffffffffu) continue;
            int i = int(winner&65535u);
            vec3 a,b,c;
            triangleAt(i,p,a,b,c);
            vec3 normal = normalize(cross(b-a,c-a));
            if (dot(a,normal)>0.) normal = -normal;
            // Material index resolves captured colour and HDR emission in the immutable palette.
            uint surface = field[int(field[0])+10*i+9]&65535u;
            pair[t*2] = (winner&0xffff0000u)|surface;
            pair[t*2+1] = packSnorm4x8(vec4(normal,0.));
        }
        giProbes[base+1+k] = pair;
    }
}

mat3 sunBasis(vec3 axis)
{
    vec3 x = normalize(cross(abs(axis.y)<.95 ? vec3(0,1,0) : vec3(1,0,0),axis));
    return mat3(x,cross(axis,x),axis);
}

float sunRadius() { return GI_STYLE==2 ? 18. : 66.; }
vec3 sunCentre() { return GI_STYLE==2 ? vec3(0) : floor(PushData1[0].xyz); }

int localBase(int j,int face)
{
    return 512*512 + (6*(j-int(DIRECTIONAL_LIGHT_COUNT))+face)*128*128;
}

void writeZ(int pixel, float depth)
{
    atomicMin(giProbes[GI_SHADOW+pixel/4][pixel%4],floatBitsToUint(depth));
}

float readZ(int pixel)
{
    return uintBitsToFloat(giProbes[GI_SHADOW+pixel/4][pixel%4]);
}

int lightCount()
{
    return int(min(12u,DIRECTIONAL_LIGHT_COUNT+min(8u,POINT_LIGHT_COUNT+SPOT_LIGHT_COUNT)));
}

// All shadow casters come from the same mesh as the probe captures. Avoid
// camera frustum culling even for surfaces behind the player.
void shadows()
{
    int i = int(gl_WorkGroupID.x);
    if (i>=GI_TRIANGLES) return;
    for (int j=0; j<lightCount(); ++j)
    {
        Light l = dvd_LightSource[j];
        bool sun = l._TYPE == LIGHT_DIRECTIONAL;
        if (sun ? j!=0 : l._options.w==0) continue;
        vec3 centre = sun ? sunCentre() : (PushData0*vec4(l._positionWV.xyz,1.)).xyz;
        vec3 a,b,c;
        triangleAt(i,centre,a,b,c);
        if (sun)
        {
            mat3 basis = sunBasis(normalize(mat3(PushData0)*l._directionWV.xyz));
            a = a*basis;
            b = b*basis;
            c = c*basis;
        }
        for (int f=0; f<(sun?1:6); ++f)
        {
            vec3 A = sun ? vec3(a.xy/sunRadius(),1.) : facePosition(a,f);
            vec3 B = sun ? vec3(b.xy/sunRadius(),1.) : facePosition(b,f);
            vec3 C = sun ? vec3(c.xy/sunRadius(),1.) : facePosition(c,f);
            if (outside(A,B,C)) continue;
            mat3 edges = mat3(cross(B,C),cross(C,A),cross(A,B));
            float det = dot(A,edges[0]);
            if (abs(det)<1e-10) continue;
            int size = sun ? 512 : 128;
            ivec2 lo = ivec2(0), hi = ivec2(size-1);
            if (min(A.z,min(B.z,C.z))>.001)
            {
                vec2 u=A.xy/A.z,v=B.xy/B.z,w=C.xy/C.z;
                lo = ivec2(clamp((min(u,min(v,w))*.5+.5)*size,0.,float(size-1)));
                hi = ivec2(clamp((max(u,max(v,w))*.5+.5)*size,0.,float(size-1)));
            }
            ivec2 extent = hi-lo+1;
            for (int k=GI_LANE; k<extent.x*extent.y; k+=64)
            {
                ivec2 pixel = lo+ivec2(k%extent.x,k/extent.x);
                vec3 w = vec3((vec2(pixel)+.5)*(2./float(size))-1.,1.)*edges;
                if (!coverage(w,det)) continue;
                float d = sun ? 512.+dot(w,vec3(a.z,b.z,c.z))/det : det/(w.x+w.y+w.z);
                if (d>.002) writeZ((sun ? 0 : localBase(j,f))+pixel.x+size*pixel.y,d);
            }
        }
    }
}

float visibility(vec3 p,vec3 dir,float limit,int j)
{
    float bias = GI_STYLE==2 ? .05 : .20;
    if (j<int(DIRECTIONAL_LIGHT_COUNT))
    {
        if (j!=0) return 0.;
        vec3 q = (p-sunCentre())*sunBasis(-dir);
        vec2 uv = q.xy/sunRadius();
        if (any(greaterThanEqual(abs(uv),vec2(1.)))) return 0.;
        ivec2 pix = ivec2((uv*.5+.5)*512.);
        return step(q.z+512.-bias,readZ(pix.x+512*pix.y));
    }
    vec3 d = -dir*limit, ad = abs(d);
    int axis = ad.x>=max(ad.y,ad.z) ? 0 : ad.y>=ad.z ? 1 : 2;
    int face = 2*axis+int(d[axis]<0.);
    vec3 q = facePosition(d,face);
    ivec2 pix = clamp(ivec2((q.xy/max(.0001,q.z)*.5+.5)*128.),ivec2(0),ivec2(127));
    return step(q.z-bias,readZ(localBase(j,face)+pix.x+128*pix.y));
}

#include "giUpdate.cmn"
