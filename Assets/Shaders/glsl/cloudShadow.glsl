--Compute

// Copyright (c) 2026 DIVIDE-Studio

// Fills rows of the cloud shadow map: how much light gets through the procedural clouds. A texel stands for the ray towards the
// light that crosses the reference height in the cloud layer at the texel's place in the cloud pattern.

#define dvd_DirectionToLight PushData0[0].xyz
#define dvd_CloudCoverage PushData0[0].w
#define dvd_CloudLayerMinMaxHeight PushData0[1].xy
#define dvd_PlanetRadius PushData0[1].z
#define dvd_CloudDensity PushData0[1].w
#define dvd_FirstRow int(PushData0[2].x)
#define dvd_CloudShapeOffset PushData0[2].y

#define CLOUD_TEXTURE( SAMPLER, UV ) textureLod( SAMPLER, UV, 0.f )
#include "clouds.cmn"

DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, IMAGE_0, r8 ) uniform ACCESS_W image2D shadowImage;

layout( local_size_x = CLOUD_SHADOW_GROUP_SIZE, local_size_y = CLOUD_SHADOW_GROUP_SIZE, local_size_z = 1 ) in;
void main()
{
    const ivec2 texel = ivec2( gl_GlobalInvocationID.xy ) + ivec2( 0, dvd_FirstRow );

    sky_b_radius = dvd_PlanetRadius + dvd_CloudLayerMinMaxHeight.x;
    sky_t_radius = dvd_PlanetRadius + dvd_CloudLayerMinMaxHeight.y;
    const vec2 crossing = (vec2( texel ) + 0.5f) * (CLOUD_PATTERN_PERIOD / float( CLOUD_SHADOW_RESOLUTION ));
    // Where that ray enters the underside of the layer
    const vec2 entry = crossing - dvd_DirectionToLight.xz * (CLOUD_SHADOW_REFERENCE_METRES / dvd_DirectionToLight.y);
    cloudPatternOrigin = vec3( entry.x, -dvd_CloudShapeOffset, entry.y );

    const vec3 start = vec3( 0.f, sky_b_radius, 0.f );
    const float stepLength = intersectSphere( start, dvd_DirectionToLight, sky_t_radius ) / float( CLOUD_SHADOW_STEPS );

    float thickness = 0.f;
    for ( int i = 0; i < CLOUD_SHADOW_STEPS; ++i )
    {
        const vec3 p = start + dvd_DirectionToLight * ((float( i ) + 0.5f) * stepLength);
        thickness += density( p, cloudWeather( p ), 0.f, false );
    }

    imageStore( shadowImage, texel, vec4( exp( -dvd_CloudDensity * thickness * stepLength ) ) );
}
