--Compute.ResetCounter

#include "lightInput.cmn"

layout( local_size_x = 1, local_size_y = 1, local_size_z = 1 ) in;
void main()
{
    if ( gl_GlobalInvocationID.x == 0 )
    {
        // reset the atomic counter for the light grid generation
        // writable compute buffers can't be updated by CPU so do it here
        globalIndexCount[0] = 0;
    }
}

--Compute

//Most of the stuff is from here:https://github.com/Angelo1211/HybridRenderingEngine/blob/master/assets/shaders/ComputeShaders/clusterCullLightShader.comp
//With a lot of : https://github.com/pezcode/Cluster :

// compute shader to cull lights against cluster bounds
// builds a light grid that holds indices of lights for each cluster
// largely inspired by http://www.aortiz.me/2018/12/21/CG.html

#include "lightInput.cmn"

#define GROUP_SIZE (CLUSTERS_X_THREADS * CLUSTERS_Y_THREADS * CLUSTERS_Z_THREADS)

struct SharedEntry
{
    vec3 positionWV;
    float radius;
    uint shape;
};

const uint SHAPE_POINT = 0u;
const uint SHAPE_SPOT = 1u;
const uint SHAPE_RECTANGLE = 2u;

shared SharedEntry sharedLights[GROUP_SIZE];

bool SphereIntersectsAABB( in vec3 center, in float radius, in VolumeTileAABB cell )
{
    // Squared distance from the sphere centre to the closest point of the box
    const vec3 delta = center - clamp( center, cell.minPoint.xyz, cell.maxPoint.xyz );
    return dot( delta, delta ) <= radius * radius;
}

// each thread handles one cluster
layout( local_size_x = CLUSTERS_X_THREADS, local_size_y = CLUSTERS_Y_THREADS, local_size_z = CLUSTERS_Z_THREADS ) in;
void main()
{
    // Uniform across the dispatch, so the barriers inside the batch loop are in uniform control flow
    const uint lightCount = POINT_LIGHT_COUNT + SPOT_LIGHT_COUNT;
    const uint numBatches = (lightCount + GROUP_SIZE - 1u) / GROUP_SIZE;
    const uint tileIndex = gl_GlobalInvocationID.x +
                           gl_GlobalInvocationID.y * CLUSTERS_X +
                           gl_GlobalInvocationID.z * (CLUSTERS_X * CLUSTERS_Y);

    const VolumeTileAABB cell = lightClusterAABBs[tileIndex];

    // One budget shared by both light types (the global index buffer holds MAX_LIGHTS_PER_CLUSTER entries per cluster).
    // Point lights fill from the front, spot lights from the back. Lights past the budget are dropped in buffer order.
    uint visibleLightIndices[MAX_LIGHTS_PER_CLUSTER];
    uint pointCount = 0u;
    uint spotCount = 0u;

    for ( uint batch = 0u; batch < numBatches; ++batch )
    {
        const uint batchStart = batch * GROUP_SIZE;
        const uint lightIndex = batchStart + gl_LocalInvocationIndex;

        if ( lightIndex < lightCount )
        {
            const Light source = dvd_LightSource[DIRECTIONAL_LIGHT_COUNT + lightIndex];
            // Light position is already in view space and thus it matches our cluster format
            const vec4 bounds = getPositionAndRangeForLight( source );

            SharedEntry light;
            light.positionWV = bounds.xyz;
            light.radius = bounds.w;
            light.shape = source._TYPE == LIGHT_SPOT ? SHAPE_SPOT : (source._colour.w > 0.f ? SHAPE_RECTANGLE : SHAPE_POINT);
            sharedLights[gl_LocalInvocationIndex] = light;
        }

        // wait for the whole batch to be copied
        barrier();

        // only the entries written for this batch are valid
        const uint batchSize = min( GROUP_SIZE, lightCount - batchStart );
        for ( uint i = 0u; i < batchSize; ++i )
        {
            const SharedEntry light = sharedLights[i];
            if ( pointCount + spotCount < MAX_LIGHTS_PER_CLUSTER && SphereIntersectsAABB( light.positionWV, light.radius, cell ) )
            {
                if ( light.shape == SHAPE_SPOT )
                {
                    visibleLightIndices[MAX_LIGHTS_PER_CLUSTER - 1u - spotCount] = batchStart + i;
                    ++spotCount;
                }
                else
                {
                    if ( light.shape == SHAPE_RECTANGLE )
                    {
                        // Fetch the plane only for panels, keeping the shared batch size unchanged.
                        const vec3 normal = dvd_LightSource[DIRECTIONAL_LIGHT_COUNT + batchStart + i]._directionWV.xyz;
                        const vec3 furthest = mix(cell.minPoint.xyz, cell.maxPoint.xyz, greaterThan(normal, vec3(0.f)));
                        if ( dot(normal, furthest - light.positionWV) <= 0.f )
                        {
                            continue;
                        }
                    }
                    visibleLightIndices[pointCount] = batchStart + i;
                    ++pointCount;
                }
            }
        }

        // wait for every thread to finish reading before the next batch overwrites the shared entries
        barrier();
    }

    // get a unique index into the light index list where we can write this cluster's lights
    const uint offset = atomicAdd( globalIndexCount[0], pointCount + spotCount );

    // point lights first, then spot lights (in discovery order)
    for ( uint i = 0u; i < pointCount; ++i )
    {
        globalLightIndexList[offset + i] = visibleLightIndices[i];
    }
    for ( uint i = 0u; i < spotCount; ++i )
    {
        globalLightIndexList[offset + pointCount + i] = visibleLightIndices[MAX_LIGHTS_PER_CLUSTER - 1u - i];
    }

    // write light grid for this cluster
    LightGrid cluster;
    cluster._offset = offset;
    cluster._countPoint = pointCount;
    cluster._countSpot = spotCount;
    cluster._decals = 0u;
    lightGrid[tileIndex] = cluster;
}

--Compute.Decals

// Writes each cluster's decal slice and count after the light cull. The visible list is sorted lowest priority and
// oldest first, so walking it backwards keeps the newest and highest-priority decals when a slice fills up.

#include "lightInput.cmn"
#include "decalInput.cmn"
#include "decalMath.cmn"

#define GROUP_SIZE (CLUSTERS_X_THREADS * CLUSTERS_Y_THREADS * CLUSTERS_Z_THREADS)
#define dvd_ViewToWorld PushData0
#define dvd_DecalVisibleCount uint(PushData1[0].x)

DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, SSBO_0, std430 ) COMP_ONLY_R buffer decalVisibleSSBO
{
    uint dvd_VisibleDecals[];
};

// 80 bytes per entry: the view-to-decal rows, then the view-space bounds with the record slot in the max bound's w
shared vec4 sharedDecalRows[DECAL_CULL_BATCH_SIZE * 3];
shared vec4 sharedDecalMin[DECAL_CULL_BATCH_SIZE];
shared vec4 sharedDecalMax[DECAL_CULL_BATCH_SIZE];

layout( local_size_x = CLUSTERS_X_THREADS, local_size_y = CLUSTERS_Y_THREADS, local_size_z = CLUSTERS_Z_THREADS ) in;
void main()
{
    // Uniform across the dispatch, so the barriers inside the batch loop are in uniform control flow
    const uint visibleCount = dvd_DecalVisibleCount;
    const uint numBatches = (visibleCount + DECAL_CULL_BATCH_SIZE - 1u) / DECAL_CULL_BATCH_SIZE;
    const uint tileIndex = gl_GlobalInvocationID.x +
                           gl_GlobalInvocationID.y * CLUSTERS_X +
                           gl_GlobalInvocationID.z * (CLUSTERS_X * CLUSTERS_Y);

    const VolumeTileAABB cell = lightClusterAABBs[tileIndex];
    const uint sliceStart = DecalSliceStart( tileIndex );

    uint count = 0u;
    bool overflow = false;
    for ( uint batch = numBatches; batch > 0u; --batch )
    {
        const uint batchStart = (batch - 1u) * DECAL_CULL_BATCH_SIZE;
        const uint batchSize = min( uint( DECAL_CULL_BATCH_SIZE ), visibleCount - batchStart );

        for ( uint i = gl_LocalInvocationIndex; i < batchSize; i += GROUP_SIZE )
        {
            const uint slot = dvd_VisibleDecals[batchStart + i];
            const DecalRecord record = dvd_Decals[slot];
            // A row applied to a world-space point equals the row times the view-to-world matrix applied to the view-space point
            const vec4 row0 = record._worldToDecal[0] * dvd_ViewToWorld;
            const vec4 row1 = record._worldToDecal[1] * dvd_ViewToWorld;
            const vec4 row2 = record._worldToDecal[2] * dvd_ViewToWorld;
            const DecalBounds bounds = DecalBoxBounds( row0, row1, row2 );

            sharedDecalRows[i * 3u + 0u] = row0;
            sharedDecalRows[i * 3u + 1u] = row1;
            sharedDecalRows[i * 3u + 2u] = row2;
            sharedDecalMin[i] = vec4( bounds._min, 0.f );
            sharedDecalMax[i] = vec4( bounds._max, float( slot ) );
        }

        barrier();

        for ( uint i = batchSize; i > 0u; --i )
        {
            const uint entry = i - 1u;
            DecalBounds bounds;
            bounds._min = sharedDecalMin[entry].xyz;
            bounds._max = sharedDecalMax[entry].xyz;
            if ( DecalOverlapsAABB( cell.minPoint.xyz, cell.maxPoint.xyz, bounds,
                                    sharedDecalRows[entry * 3u + 0u],
                                    sharedDecalRows[entry * 3u + 1u],
                                    sharedDecalRows[entry * 3u + 2u] ) )
            {
                if ( count < MAX_DECALS_PER_CLUSTER )
                {
                    globalLightIndexList[sliceStart + count] = uint( sharedDecalMax[entry].w );
                    ++count;
                }
                else
                {
                    overflow = true;
                }
            }
        }

        // Every thread must finish reading before the next batch overwrites the shared entries
        barrier();
    }

    lightGrid[tileIndex]._decals = count | (overflow ? DECAL_OVERFLOW_BIT : 0u);
}
