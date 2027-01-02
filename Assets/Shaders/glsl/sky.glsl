--Vertex

// Copyright (c) 2026 DIVIDE-Studio

#include "vbInputData.vert"
#include "lightingDefaults.vert"

void main() 
{
    const NodeTransformData data = fetchInputData();
    VAR._vertexW = Transform(dvd_Vertex, data._transform);
    VAR._vertexW.xyz += dvd_CameraPosition;

    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;
    computeLightVectors(data);
    // The sky is an infinite background, not geometry intersecting the clip planes.
    for (int i = 0; i < MAX_CLIP_PLANES; ++i)
    {
        gl_ClipDistance[i] = 1.f;
    }

    gl_Position = dvd_ProjectionMatrix * VAR._vertexWV;
    gl_Position.z = SKY_CLIP_Z( gl_Position.w );
}

--Fragment

//ref: https://github.com/clayjohn/realtime_clouds
//ref: https://github.com/clayjohn/godot-volumetric-cloud-demo/tree/main

#if !defined(PRE_PASS)
layout(early_fragment_tests) in;
#endif //!PRE_PASS

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform samplerCubeArray texSky;

#define NO_POST_FX

#include "sceneData.cmn"
#include "skyGround.cmn"
#include "skyHorizon.cmn"
#include "skyTwilight.cmn"
#include "utility.frag"
#include "output.frag"

#define SKY_LEAST_NIGHT_STRENGTH 0.01f // At 0 the sky light would read as a scene without a sky

#if !defined(NO_ATMOSPHERE)
#define CLOUD_TEXTURE( SAMPLER, UV ) texture( SAMPLER, UV )
#include "clouds.cmn"
#endif //NO_ATMOSPHERE

#define UP_DIR WORLD_Y_AXIS

vec3 sunDirection;

// optical length at zenith for molecules
#define rayleigh_zenith_size 8.4e3
#define mie_zenith_size 1.25e3

float SimplexPolkaDot3D(in vec3 P, in float density)
{
    // simplex math constants
    const vec3 SKEWFACTOR = vec3(1.f / 3.f);
    const vec3 UNSKEWFACTOR = vec3(1.f / 6.f);

    const vec3 SIMPLEX_CORNER_POS = vec3(0.5f);
    const float SIMPLEX_PYRAMID_HEIGHT = 0.70710678118654752440084436210485;	// sqrt( 0.5 )	height of simplex pyramid.

    const vec3 Pn = P * SIMPLEX_PYRAMID_HEIGHT; // scale space so we can have an approx feature size of 1.0  ( optional )

    // Find the vectors to the corners of our simplex pyramid
    const vec3 Pi = floor(Pn + vec3(dot(Pn, SKEWFACTOR)));
    const vec3 x0 = Pn - Pi + vec3(dot(Pi, UNSKEWFACTOR));
    const vec3 g = step(x0.yzx, x0.xyz);
    const vec3 l = vec3(1.f) - g;
    const vec3 Pi_1 = min(g.xyz, l.zxy);
    const vec3 Pi_2 = max(g.xyz, l.zxy);
    const vec3 x1 = x0 - Pi_1 + UNSKEWFACTOR;
    const vec3 x2 = x0 - Pi_2 + SKEWFACTOR;
    const vec3 x3 = x0 - SIMPLEX_CORNER_POS;

    // pack them into a parallel-friendly arrangement
    vec4 v1234_x = vec4(x0.x, x1.x, x2.x, x3.x);
    vec4 v1234_y = vec4(x0.y, x1.y, x2.y, x3.y);
    vec4 v1234_z = vec4(x0.z, x1.z, x2.z, x3.z);

    const vec3 v1_mask = Pi_1;
    const vec3 v2_mask = Pi_2;

    const vec2 OFFSET = vec2(50.f, 161.f);
    const float DOMAIN = 69.f;
    const float SOMELARGEFLOAT = 6351.29681f;
    const float ZINC = 487.500388f;

    // truncate the domain
    const vec3 gridcell = Pi - floor(Pi * (1.f / DOMAIN)) * DOMAIN;
    const vec3 gridcell_inc1 = step(gridcell, vec3(DOMAIN - 1.5)) * (gridcell + vec3(1.f));

    // compute x*x*y*y for the 4 corners
    vec4 Pp = vec4(gridcell.xy, gridcell_inc1.xy) + vec4(OFFSET, OFFSET);
    Pp *= Pp;

    const vec4 V1xy_V2xy = mix(vec4(Pp.xy, Pp.xy), vec4(Pp.zw, Pp.zw), vec4(v1_mask.xy, v2_mask.xy)); // apply mask for v1 and v2
    Pp = vec4(Pp.x, V1xy_V2xy.x, V1xy_V2xy.z, Pp.z) * vec4(Pp.y, V1xy_V2xy.y, V1xy_V2xy.w, Pp.w);

    vec2 V1z_V2z = vec2(gridcell_inc1.z);
    if (v1_mask.z < 0.5f) {
        V1z_V2z.x = gridcell.z;
    }
    if (v2_mask.z < 0.5f) {
        V1z_V2z.y = gridcell.z;
    }

    const vec4 temp = vec4(SOMELARGEFLOAT) + vec4(gridcell.z, V1z_V2z.x, V1z_V2z.y, gridcell_inc1.z) * ZINC;
    const vec4 mod_vals = vec4(1.f) / (temp);
    // compute the final hash
    const vec4 hash = fract(Pp * mod_vals);

    // apply user controls

    // scale to a 0.0->1.0 range.  2.0 / sqrt( 0.75 )
#   define INV_SIMPLEX_TRI_HALF_EDGELEN 2.3094010767585030580365951220078f
    const float radius = INV_SIMPLEX_TRI_HALF_EDGELEN;

    v1234_x *= radius;
    v1234_y *= radius;
    v1234_z *= radius;
    // return a smooth falloff from the closest point.  ( we use a f(x)=(1.0-x*x)^3 falloff )
    const vec4 point_distance = max(vec4(0.f), vec4(1.f) - (v1234_x * v1234_x + v1234_y * v1234_y + v1234_z * v1234_z));

    const vec4 b = pow(min(vec4(1.f), max(vec4(0.f), (vec4(density) - hash) * (1.f / density))), vec4(1.f / density));
    return dot(b, point_distance * point_distance * point_distance);
}

// From: https://www.shadertoy.com/view/4sfGzS credit to iq
float hash( in vec3 val )
{
    vec3 p = fract( val * 0.3183099 + 0.1 );
    p *= 17.0;
    return fract( p.x * p.y * p.z * (p.x + p.y + p.z) );
}

// Phase function
float henyey_greenstein( in float cos_theta, in float g )
{
    const float k = 0.0795774715459;
    const float g2 = Squared(g);
    return k * (1.f - g2) / (pow( 1.f + g2 - 2.f * g * cos_theta, 1.5f ));
}

// Simple Analytic sky. In a real project you should use a texture
// clearSky is the same light without the sun's disk
vec3 atmosphere( in vec3 eye_dir, in vec3 sunDir, out vec3 clearSky )
{
    // The sky light shades its own ground and keeps the sky above it untinted
    const vec3 ground_color = dvd_IsSkyLightCapture ? vec3( 1.f ) : dvd_GroundColour;

    float zenith_angle = clamp( SKY_LIT_SUN_HEIGHT( sunDirection.y ), -1.f, 1.f );

    float sun_energy = (1.f - exp( -((M_PI * 0.5f) - acos( zenith_angle )) )) * SUN_ENERGY;
    sun_energy *= SKY_AFTERGLOW( sunDirection.y );
    float sun_fade = SKY_SUN_FADE( sunDirection.y );

    // Rayleigh coefficients.
    // A sky with few Rayleigh scatterers would run out of them after sunset
    float rayleigh_coefficient = max( 0.0001f, dvd_Rayleigh - (1.f * (1.f - sun_fade)) );
    vec3 rayleigh_beta = rayleigh_coefficient * dvd_RayleighColour * 0.0001f;
    // mie coefficients from Preetham
    vec3 mie_beta = dvd_Turbidity * dvd_Mie * dvd_MieColour * 0.000434f;

    // optical length
    float zenith = acos( max( 0.0, dot( UP_DIR, eye_dir ) ) );
    float optical_mass = 1.0 / (cos( zenith ) + 0.15 * pow( 93.885 - degrees( zenith ), -1.253 ));
    float rayleigh_scatter = rayleigh_zenith_size * optical_mass;
    float mie_scatter = mie_zenith_size * optical_mass;

    // light extinction based on thickness of atmosphere
    vec3 extinction = exp( -(rayleigh_beta * rayleigh_scatter + mie_beta * mie_scatter) );

    // in scattering
    float cos_theta = dot( eye_dir, sunDir );

    float rayleigh_phase = (3.0 / (16.0 * M_PI)) * (1.0 + pow( cos_theta * 0.5 + 0.5, 2.0 ));
    vec3 betaRTheta = rayleigh_beta * rayleigh_phase;

    float mie_phase = henyey_greenstein( cos_theta, dvd_MieEccentricity );
    vec3 betaMTheta = mie_beta * mie_phase;

    vec3 Lin = pow( sun_energy * ((betaRTheta + betaMTheta) / (rayleigh_beta + mie_beta)) * (1.0 - extinction), vec3( 1.5 ) );
    
    // Hack from https://github.com/mrdoob/three.js/blob/master/examples/jsm/objects/Sky.js
    Lin *= mix( vec3( 1.0 ), pow( sun_energy * ((betaRTheta + betaMTheta) / (rayleigh_beta + mie_beta)) * extinction, vec3( 0.5 ) ), clamp( pow( 1.0 - zenith_angle, 5.0 ), 0.0, 1.0 ) );

    // Hack in the ground color
    Lin *= mix( ground_color.rgb, vec3( 1.0 ), smoothstep( -0.1, 0.1, dot( UP_DIR, eye_dir ) ) );

    // Solar disk and out-scattering
    float sunAngularDiameterCos = cos( SUN_SIZE * dvd_SunDiskSize );
    float sunAngularDiameterCos2 = cos( SUN_SIZE * dvd_SunDiskSize * 0.5 );
    float sundisk = smoothstep( sunAngularDiameterCos, sunAngularDiameterCos2, cos_theta );
    // The disk sets behind the horizon
    sundisk *= mix( 1.f, smoothstep( -0.001f, 0.001f, eye_dir.y ), SKY_SUNSET_WEIGHT( sunDirection.y ) );
    // The scene's light has the moon's colour once the sun has set. SKY_CLOUD_AFTERGLOW_TINT reddens the last sunlight
    // already, so that light stays white.
    const vec3 diskColour = mix( dvd_sunColour.rgb, vec3( 1.f ), SKY_SUNSET_WEIGHT( sunDirection.y ) );
    vec3 L0 = (sun_energy * 1900.f * extinction) * sundisk * diskColour;

    const vec3 curve    = vec3( SKY_LIGHT_POWER( sunDirection.y ) );
    const float glow    = SKY_GLOW_WEIGHT( sunDirection.y, eye_dir.y, cos_theta );
    const vec3 exposure = dvd_Exposure * mix( vec3( 1.f ), SKY_GLOW_TINT, glow );
    clearSky = pow( Lin * 0.04f, curve ) * exposure;
    return sundisk > 0.f ? pow( (Lin + L0) * 0.04f, curve ) * exposure : clearSky;
}

vec3 atmosphere( in vec3 eye_dir, in vec3 sunDir )
{
    vec3 clearSky;
    return atmosphere( eye_dir, sunDir, clearSky );
}

#if !defined(NO_ATMOSPHERE)
const vec3 RANDOM_VECTORS[6] = 
{
    vec3( 0.38051305f,  0.92453449f, -0.02111345f ),
    vec3( -0.50625799f, -0.03590792f, -0.86163418f ),
    vec3( -0.32509218f, -0.94557439f,  0.01428793f ),
    vec3( 0.09026238f, -0.27376545f,  0.95755165f ),
    vec3( 0.28128598f,  0.42443639f, -0.86065785f ),
    vec3( -0.16852403f,  0.14748697f,  0.97460106f )
};

// Brightness of clouds under a moon as strong as the sun, on the scale of the analytic sky
#define MOONLIT_CLOUDS 3.f
// The moon lights the clouds in full once the sun is 8 degrees below the horizon
#define FULL_MOONLIGHT_HEIGHT -0.139f

vec4 march(vec3 pos, vec3 end, vec3 dir, int depth )
{
    float T = 1.0;
    float alpha = 0.0;
    float ss = length( dir );
    dir = normalize( dir );
    vec3 p = pos + hash( pos * 10.0 ) * ss;
    const float t_dist = sky_t_radius - sky_b_radius;
    float lss = (t_dist / 36.0);
    // The moon stands opposite the sun and lights the clouds after the sun has left them
    const bool isNight = sunDirection.y <= SKY_CLOUD_DUSK_HEIGHT;
    vec3 ldir = isNight ? -sunDirection : sunDirection;
    vec3 L = vec3( 0.0 );
    int count = 0;
    float t = 1.0;
    float costheta = dot( ldir, dir );
    // Stack multiple phase functions to emulate some backscattering
    float phase = max( max( henyey_greenstein( costheta, 0.6 ), henyey_greenstein( costheta, (0.4 - 1.4 * ldir.y) ) ), henyey_greenstein( costheta, -0.2 ) );

    // Precalculate sun and ambient colors
    // This should really come from a uniform or texture for performance reasons
    const vec3 litSun = normalize( vec3( sunDirection.x, SKY_LIT_SUN_HEIGHT( sunDirection.y ), sunDirection.z ) );
    const vec3 sunsetTint = vec3( 1.f, vec2( SKY_CLOUD_AFTERGLOW_TINT( sunDirection.y ) ) );
    vec3 atmosphere_ground = atmosphere( normalize( vec3( 1.f, -1.f, 0.f ) ), sunDirection );
    // The moon's light grows from nothing once the sun has left the clouds
    const float moonShare = 1.f - smoothstep( FULL_MOONLIGHT_HEIGHT, SKY_CLOUD_DUSK_HEIGHT, sunDirection.y );
    vec3 atmosphere_sun = isNight ? dvd_sunColour.rgb * (dvd_sunIntensity * MOONLIT_CLOUDS * moonShare)
                                  : atmosphere( litSun, litSun ) * SKY_CLOUD_AFTERGLOW( sunDirection.y ) * sunsetTint;
    atmosphere_sun *= ss * 0.1f;
    vec3 atmosphere_ambient = atmosphere( normalize( vec3( 1.f, 1.f, 0.f ) ), sunDirection );
    const vec3 sky_ambient = sunDirection.y <= 0.f ? dvd_NightSkyColour * -sunDirection.y
                                                   : mix( atmosphere_ambient, vec3( 1.f ), 0.4f ) * sunDirection.y;

    for ( int i = 0; i < depth; i++ )
    {
        p += dir * ss;
        vec3 weather_sample = cloudWeather( p );
        float height_fraction = GetHeightFractionForPoint( length( p ) );

        t = density( p, weather_sample, 0.0, false );

        if ( t > 0.0 )
        { //calculate lighting, but only when we are in the cloud
            float dt = exp( -dvd_CloudDensity * t * ss );
            T *= dt;
            vec3 lp = p;
            float lt = 1.0;
            float cd = 0.0;

            float lheight_fraction = 0.0;
            for ( int j = 0; j < 6; j++ )
            {
                lp += (ldir + RANDOM_VECTORS[j] * float( j )) * lss;
                lheight_fraction = GetHeightFractionForPoint( length( lp ) );
                vec3 lweather = cloudWeather( lp );
                lt = density( lp, lweather, float( j ), true );
                cd += lt;
            }

            // Take a single distant sample
            lp = p + ldir * 18.0 * lss;
            lheight_fraction = GetHeightFractionForPoint( length( lp ) );
            vec3 lweather = cloudWeather( lp );
            lt = pow( density( lp, lweather, 5.0, true ), (1.0 - lheight_fraction) * 0.8 + 0.5 );
            cd += lt;

            // captures the direct lighting from the sun
            float beers = exp( -dvd_CloudDensity * cd * lss );
            float beers2 = exp( -dvd_CloudDensity * cd * lss * 0.25 ) * 0.7;
            float beers_total = max( beers, beers2 );

            vec3 ambient = mix( atmosphere_ground, vec3( 1.f ), smoothstep( 0.f, 1.f, height_fraction ) ) * dvd_CloudDensity * sky_ambient;
            alpha += (1.0 - dt) * (1.0 - alpha);
            L += (ambient + beers_total * atmosphere_sun * phase * alpha) * T * t;
        }
        if ( alpha >= 1.f )
        {
            break;
        }
    }
    return clamp( vec4( L, alpha ), 0.0, 1.0 );
}
#endif //!NO_ATMOSPHERE

vec3 U2Tone( const vec3 x )
{
    const float A = 0.15f;
    const float B = 0.50f;
    const float C = 0.10f;
    const float D = 0.20f;
    const float E = 0.02f;
    const float F = 0.30f;

    return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - E / F;
}

float lunarCrater( in vec2 offset, in float radius, in float pixel )
{
    const float d = length( offset ) - radius;
    const float width = max( pixel, 0.35f * radius );
    const float rim = 1.f - smoothstep( 0.f, width, abs( d ) );
    const float bowl = 1.f - smoothstep( -width, 0.f, d );
    return (0.55f * rim - 0.35f * bowl) * Saturate( radius / pixel );
}

float lunarSurface( in vec2 uv, in float pixel )
{
    const float z = sqrt( max( 0.f, 1.f - dot( uv, uv ) ) );
    const vec3 normal = vec3( uv, z );
    // Sample the existing volume on a hemisphere. Explicit LOD keeps the limb and reflections filtered.
#if !defined(NO_ATMOSPHERE)
    const float lod = log2( float( textureSize( perlworlnoise, 0 ).x ) * pixel / max( z, 0.25f ) );
    const vec3 rock = textureLod( perlworlnoise, normal * 0.5f, lod - 1.f ).gba - 0.65f;
    const float grain = textureLod( perlworlnoise, normal * 2.f, lod + 1.f ).g - 0.65f;
#else
    const vec3 rock = vec3( 0.f );
    const float grain = 0.f;
#endif

    // Broad, connected western plains and smaller eastern basins, with broken shorelines.
    const vec2 p = uv + 0.32f * rock.xy + 0.15f * grain;
    float basin = length( (p - vec2( -0.55f,  0.16f )) * vec2( 1.f, 0.66f ) ) - 0.26f;
    basin = min( basin, length( p - vec2( -0.26f,  0.48f ) ) - 0.31f );
    basin = min( basin, length( p - vec2( -0.35f, -0.25f ) ) - 0.16f );
    basin = min( basin, length( p - vec2(  0.23f,  0.39f ) ) - 0.20f );
    basin = min( basin, length( p - vec2(  0.39f,  0.13f ) ) - 0.21f );
    basin = min( basin, length( p - vec2(  0.62f, -0.10f ) ) - 0.14f );
    basin = min( basin, length( p - vec2(  0.76f,  0.30f ) ) - 0.10f );
    const float highlands = smoothstep( -0.04f - pixel, 0.04f + pixel, basin );
    float albedo = mix( 0.38f, 1.f, highlands ) + dot( rock, vec3( 0.3f, 0.4f, 0.5f ) ) + grain;
    albedo += lunarCrater( uv - vec2( -0.14f, -0.68f ), 0.046f, pixel );
    albedo += lunarCrater( uv - vec2( -0.34f,  0.16f ), 0.055f, pixel );
    albedo += lunarCrater( uv - vec2( -0.61f,  0.14f ), 0.027f, pixel );
    return max( 0.15f, albedo ) * (0.54f + 0.46f * z + 0.12f * uv.y);
}

vec3 drawMoon( in vec3 sky, in vec3 rayDirection )
{
    // Mean angular diameter from Earth, 2 asin(1737.4 / 384400). Reserve 0.15 for true scale.
    const float angularRadius = radians( 0.518f ) * 0.5f * (dvd_MoonScale / 0.15f);
    // distanceToMoon measures a chord between two unit directions.
    const float radius = 2.f * sin( 0.5f * angularRadius );
    const vec3 centre = -sunDirection;
    const float distanceToMoon = length( rayDirection - centre );
    const float pixel = max( 0.00001f, max( length( dFdx( rayDirection ) ), length( dFdy( rayDirection ) ) ) );
    // A moon smaller than a pixel is drawn one pixel wide and dimmed by its true area,
    // so it keeps its filtered brightness instead of depending on sub-pixel alignment.
    const float drawnRadius = max( radius, pixel );
    const float drawnFraction = radius / drawnRadius;
    const float areaWeight = Squared( drawnFraction );
    const float horizon = smoothstep( 0.f, 0.04f, rayDirection.y );
    const float haze = 1.f - smoothstep( 0.f, 0.18f, rayDirection.y );
    const vec3 tint = dvd_MoonColour * mix( vec3( 1.f ), vec3( 0.78f, 0.52f, 0.32f ), haze );
    const float gap = max( 0.f, distanceToMoon / drawnRadius - 1.f );
    const vec3 halo = tint * (0.18f * exp( -4.f * gap ) + 0.08f * exp( -0.9f * gap )) * areaWeight;
    const float coverage = horizon * areaWeight * (1.f - smoothstep( drawnRadius - 0.6f * pixel, drawnRadius + 0.6f * pixel, distanceToMoon ));
    if ( coverage > 0.f )
    {
        // Rotate the world XZ plane from zenith to the moon without a pole singularity overhead.
        const float projection = (rayDirection.y + dot( rayDirection, centre )) / (1.f + centre.y);
        const float projectedRadius = drawnRadius * sqrt( 1.f - 0.25f * drawnRadius * drawnRadius );
        const vec2 uv = (rayDirection.xz - centre.xz * projection) / projectedRadius;
        const float albedo = lunarSurface( uv, pixel / projectedRadius );
        const vec3 disc = tint * 5.f * max( 0.1f, 1.25f * albedo - 0.2f );
        sky = mix( sky, disc, coverage );
    }
    return sky + halo * horizon;
}

// The night sky is up to twice as bright near the horizon
float nightHorizon( in vec3 rayDirection )
{
    return 2.f - smoothstep( -0.1f, 0.45f, rayDirection.y );
}

// The night sky's light without moon and stars
vec3 clearNightColour( in vec3 rayDirection )
{
    const float nightLight = dvd_UseNightSkybox ? SKY_CLOUD_NIGHT_LIGHT( sunDirection.y ) : 1.f;
    return U2Tone( dvd_NightSkyColour * nightLight * nightHorizon( rayDirection ) );
}

vec3 nightColour(in vec3 rayDirection, in float lerpValue)
{
    vec3 skyColour = dvd_NightSkyColour;
    const float starWeight = SKY_STAR_WEIGHT( sunDirection.y );
    if ( dvd_UseNightSkybox && starWeight > 0.f )
    {
        const vec3 sky = texture( texSky, vec4( rayDirection, 1.f ) ).rgb * starWeight;
        skyColour = (skyColour + sky) - (skyColour * sky);
    }

    vec3 ret = skyColour * nightHorizon( rayDirection );
    if ( starWeight > 0.f )
    {
        const float star = SimplexPolkaDot3D( rayDirection * 100.f, 0.15f ) +
                           SimplexPolkaDot3D( rayDirection * 150.f, 0.25f ) * 0.7f;
        ret += max( 0.f, star - smoothstep( 0.2f, 0.95f, 0.5f - 0.5f * rayDirection.y ) ) * starWeight;
    }

    return U2Tone( lerpValue > 0.f && dvd_MoonScale > 0.f ? drawMoon( ret, rayDirection ) : ret );
}

vec3 addDayPicture( in vec3 colour, in vec3 rayDirection, in float lerpValue )
{
    const float pictureWeight = SKY_DAY_PICTURE_WEIGHT( lerpValue );
    if ( dvd_UseDaySkybox && pictureWeight > 0.f )
    {
        const vec3 sky = texture(texSky, vec4(rayDirection, 0.f)).rgb * pictureWeight;

        return mix((colour + sky) - (colour * sky),
                   colour,
                   Luminance(colour.rgb));
    }

    return colour;
}

vec3 dayColour( in vec3 rayDirection, in float lerpValue, out vec3 clearSky )
{
    return addDayPicture( atmosphere( rayDirection, sunDirection, clearSky ), rayDirection, lerpValue );
}

// clearDay is the day sky's light without the sun's disk and the day picture
vec3 getSkyColour( in vec3 rayDirection, in float lerpValue, out vec3 clearDay )
{
    return mix( dayColour( rayDirection, lerpValue, clearDay ), nightColour( rayDirection, lerpValue ), lerpValue );
}

vec3 getSkyColour( in vec3 rayDirection, in float lerpValue )
{
    vec3 clearDay;
    return getSkyColour( rayDirection, lerpValue, clearDay );
}

vec3 computeClouds(in vec3 rayDirection, in float lerpValue)
{
    vec3 clearDay;
    vec3 background = getSkyColour( rayDirection, lerpValue, clearDay );
#if !defined(NO_ATMOSPHERE)
    if (rayDirection.y > 0.f)
    {
        // The clouds stand still in the world. From inside or above the layer they are drawn as seen from just below it.
        const float height = min( dvd_CameraPosition.y, dvd_CloudLayerMinMaxHeight.x - 1.f );
        const vec3 camPos = vec3(0.f, dvd_PlanetRadius + height, 0.f);
        const vec3 start = camPos + rayDirection * intersectSphere(camPos, rayDirection, sky_b_radius);
        const vec3 end = camPos + rayDirection * intersectSphere(camPos, rayDirection, sky_t_radius);

#if 0
        const float steps = mix( dvd_RaySteps, dvd_RaySteps * 0.4f, 1.f - Saturate( dot( rayDirection, UP_DIR ) + 0.35f) );
#else
        const float steps = dvd_RaySteps * 0.75f;
#endif
        const float shelldist = (length( end - start ));
        vec3 raystep = rayDirection * shelldist / steps;

        vec4 volume = march(start, end, raystep, int(steps));

        // Draw cloud shape
        // The light added to a cloud is the clear sky's. It holds no sun, moon or stars, which show only through the
        // cloud's thin parts.
        const vec3  nightSky   = lerpValue > 0.f ? clearNightColour( rayDirection ) : vec3( 0.f );
        const vec3  clearSky   = mix( clearDay, nightSky, lerpValue );
        const float clearLight = Luminance( clearSky );
        const float cloudLight = Luminance( volume.rgb );
        const float skyFill    = SKY_CLOUD_FILL( cloudLight, clearLight, volume.a * SKY_CLOUD_SHARE( sunDirection.y ) );
        // It takes the colour of the sunlight in the cloud, as long as there is some
        const vec3  sunlit     = volume.rgb * (clearLight / max( cloudLight, 0.00001f ));
        const vec3  fillColour = mix( clearSky, sunlit, SKY_CLOUD_WARMTH( cloudLight, clearLight, sunDirection.y ) );
        vec4 col = vec4( background * (1.f - volume.a) + volume.rgb + fillColour * skyFill, 1.f );

        // Blend distant clouds into the sky
        return mix( col.rgb, clamp( background, vec3( 0.0 ), vec3( 1.0 ) ), smoothstep( 1.f - CLOUD_HORIZON_FADE_HEIGHT, 1.f, 1.f - rayDirection.y ) );
    }

#endif //NO_ATMOSPHERE

    return background;
}

vec3 atmosphereColour(in vec3 rayDirection, in float lerpValue)
{
    if ( dvd_EnableClouds )
    {
        return computeClouds( rayDirection, lerpValue );
    }
    
    return getSkyColour( rayDirection, lerpValue );
}

// Ground lit by the sun or the moon and by the clear sky above it. Constant over the capture.
vec3 groundColour( in float lerpValue, in float skyStrength )
{
    const int SKY_SAMPLES = 16;

    vec3 sky = vec3( 0.f );
    for ( int i = 0; i < SKY_SAMPLES; ++i )
    {
        // Cosine-weighted directions on a spiral, so the plain mean is what flat ground receives
        const float radiusSq  = (float( i ) + 0.5f) / float( SKY_SAMPLES );
        const float radius    = sqrt( radiusSq );
        const float angle     = float( i ) * 2.39996323f;
        const vec3  direction = vec3( radius * cos( angle ), sqrt( 1.f - radiusSq ), radius * sin( angle ) );
        // Without the sun's disk, which is the directional light's share. Moon and stars are too small to sample.
        vec3 clearDay;
        atmosphere( direction, sunDirection, clearDay );
        const vec3 night = lerpValue > 0.f ? clearNightColour( direction ) : vec3( 0.f );
        sky += mix( addDayPicture( clearDay, direction, lerpValue ), night, lerpValue );
    }

    // The moon stands opposite the sun and takes over its light, colour and intensity at night
    const vec3 sun = dvd_sunColour.rgb * dvd_sunIntensity;
    return SKY_GROUND_RADIANCE( dvd_GroundAlbedo, sun, abs( sunDirection.y ), sky * (skyStrength / float( SKY_SAMPLES )) );
}

#if defined(MAIN_DISPLAY_PASS)
vec3 getRawAlbedo(in vec3 rayDirection, in float lerpValue)
{
    return lerpValue <= 0.5f ? (dvd_UseDaySkybox ? texture(texSky, vec4(rayDirection, 0.f)).rgb : vec3(0.4f))
                             : (dvd_UseNightSkybox ? texture(texSky, vec4(rayDirection, 1.f)).rgb : vec3(0.2f));
}
#endif //MAIN_DISPLAY_PASS

void main()
{
#if !defined(NO_ATMOSPHERE)
    sky_b_radius = dvd_PlanetRadius + dvd_CloudLayerMinMaxHeight.x;
    sky_t_radius = dvd_PlanetRadius + dvd_CloudLayerMinMaxHeight.y;
    // The pattern stands still in the world and the wind carries it along. The noise rises through it, which changes the clouds' shape.
    cloudPatternOrigin = vec3( dvd_CameraPosition.x - dvd_CloudOffset.x, -dvd_CloudShapeOffset, dvd_CameraPosition.z - dvd_CloudOffset.y );
#endif //!NO_ATMOSPHERE
    sunDirection = -GetSunFWDDirection();

    // Guess work based on what "looks right"
    const float lerpValue = SKY_NIGHT_WEIGHT( sunDirection.y );
    const vec3 rayDirection = normalize(VAR._vertexW.xyz - dvd_CameraPosition);
    float horizonLight = 1.f; // In the sky light: how bright its horizon is, for getHorizonSky

#if defined(MAIN_DISPLAY_PASS)
    vec3 ret = vec3(0.f);
    switch (dvd_MaterialDebugFlag) {
        case DEBUG_ALBEDO:        ret = getRawAlbedo(rayDirection, lerpValue); break;
        case DEBUG_LIGHTING:      ret = getSkyColour(rayDirection, lerpValue); break;
        case DEBUG_SPECULAR:      
        case DEBUG_VELOCITY:
        case DEBUG_SSAO:
        case DEBUG_IBL:
        case DEBUG_KS:            ret = vec3(0.f); break;
        case DEBUG_UV:            ret = vec3(fract(rayDirection)); break;
        case DEBUG_EMISSIVE:      ret = getSkyColour(rayDirection, lerpValue); break;
        case DEBUG_ROUGHNESS:     ret = vec3(1.f); break;
        case DEBUG_METALNESS:     ret = vec3(0.f); break;
        case DEBUG_NORMALS:       ret = normalize(mat3(dvd_InverseViewMatrix) * VAR._normalWV); break;
        case DEBUG_TANGENTS:
        case DEBUG_BITANGENTS:    ret = vec3(0.0f); break;
        case DEBUG_SHADOW_MAPS:
        case DEBUG_WORLD_AO:
        case DEBUG_SHADOW_PENUMBRA:
        case DEBUG_CSM_SPLITS:    ret = vec3(1.0f); break;
        case DEBUG_LIGHT_HEATMAP:
        case DEBUG_DEPTH_CLUSTERS:
        case DEBUG_DEPTH_CLUSTER_AABBS:
        case DEBUG_REFRACTIONS:
        case DEBUG_REFLECTIONS:
        case DEBUG_MATERIAL_IDS:
        case DEBUG_LOD_LEVELS:
        case DEBUG_SHADING_MODE:  ret = vec3(0.0f); break;
        default:                  ret = atmosphereColour(rayDirection, lerpValue); break;
    }

#else //MAIN_DISPLAY_PASS
    vec3 ret = atmosphereColour(rayDirection, lerpValue);
    if (dvd_IsSkyLightCapture)
    {
        const float nightStrength = max( mix( 1.f, dvd_NightSkyLight, lerpValue ), SKY_LEAST_NIGHT_STRENGTH );
        horizonLight = skyHorizonLight( sunDirection.y ) * nightStrength;
        ret *= nightStrength;
        if (rayDirection.y < 0.f)
        {
            ret = mix(ret, groundColour(lerpValue, nightStrength), SKY_GROUND_WEIGHT(rayDirection.y));
        }
    }
#endif //MAIN_DISPLAY_PASS

    writeScreenColour(vec4(ret, horizonLight), vec3( 0.f ), VAR._normalWV);
}

-- Fragment.PrePass

#include "prePass.frag"

void main() {

    writeGBuffer(VAR._normalWV, 1.f);
}
