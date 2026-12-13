-- Fragment

#include "utility.frag"

layout(location = 0) out vec4 _colourOut;

uniform float animationSeconds;
uniform float flameStrength;
uniform uint skipLinearisation;

DESCRIPTOR_SET_RESOURCE(PER_DRAW, 0) uniform sampler2D texDiffuse0;

#define MAX_WARP 0.012f
#define BURN_AMOUNT 0.6f

float splashHash( in vec2 p )
{
    p = fract( p * vec2( 123.34f, 456.21f ) );
    p += dot( p, p + 45.32f );
    return fract( p.x * p.y );
}

float splashNoise( in vec2 p )
{
    const vec2 i = floor( p );
    const vec2 f = fract( p );
    const vec2 u = f * f * (3.f - 2.f * f);
    return mix( mix( splashHash( i ),                   splashHash( i + vec2( 1.f, 0.f ) ), u.x ),
                mix( splashHash( i + vec2( 0.f, 1.f ) ), splashHash( i + vec2( 1.f, 1.f ) ), u.x ), u.y );
}

// Two octaves, in [0, 1]
float splashTurbulence( in vec2 p )
{
    return 0.65f * splashNoise( p ) + 0.35f * splashNoise( p * 2.3f + 17.f );
}

float wingMask( in vec3 srgb )
{
    const float saturation = max( srgb.r, max( srgb.g, srgb.b ) ) - min( srgb.r, min( srgb.g, srgb.b ) );
    return smoothstep( 0.12f, 0.45f, saturation );
}

void main()
{
    const vec2 uv = VAR._texCoord;
    const float t = animationSeconds;
    vec3 colour = textureLod( texDiffuse0, uv, 0.f ).rgb;

    const float strength = clamp( flameStrength, 0.f, 1.f );
    const float mask = wingMask( colour ) * strength;
    if ( mask > 0.f )
    {
        // Noise scrolls toward +v, so features rise in the image. The flame tips (upper image, +v is up) move up to
        // three times as much as the base and sway faster, so the tops lick while the roots stay anchored.
        const float tips = smoothstep( 0.4f, 0.95f, uv.y );
        const vec2 rising = vec2( uv.x * 5.f, uv.y * 3.f - t * (0.9f + 0.6f * tips) );
        const vec2 warp = vec2( splashTurbulence( rising + vec2( 0.f, 31.f ) ) - 0.5f + (0.3f + 0.4f * tips) * sin( t * (0.7f + 1.1f * tips) + uv.y * 6.f ),
                                splashTurbulence( rising ) - 0.5f + 0.25f * tips * sin( t * 1.9f + uv.x * 9.f ) );
        const vec3 warped = textureLod( texDiffuse0, uv + warp * (2.f * MAX_WARP) * (1.f + 2.f * tips) * mask, 0.f ).rgb;
        colour = mix( colour, warped, wingMask( warped ) * mask );

        // Burning pulse: each wing throbs between embers and hot flame in its own hue (orange left, blue right)
        // Warmth fades smoothly where the artwork blends orange into blue, so neighbouring pixels never flip palettes
        const float warmth = smoothstep( -0.25f, 0.25f, colour.r - colour.b );
        const vec3 ember = mix( vec3( 0.04f, 0.22f, 0.85f ), vec3( 0.85f, 0.28f, 0.04f ), warmth );
        const vec3 hot = mix( vec3( 0.55f, 0.92f, 1.f ), vec3( 1.f, 0.86f, 0.42f ), warmth );
        const float heat = clamp( 0.55f * splashTurbulence( vec2( uv.x * 9.f, uv.y * 7.f - t * 2.1f ) ) +
                                  0.45f * (0.5f + 0.5f * sin( t * 2.4f - uv.y * 5.f )), 0.f, 1.f );
        const float value = max( colour.r, max( colour.g, colour.b ) );
        const vec3 burning = mix( ember, hot, heat ) * value * (0.8f + 0.4f * heat);
        colour = mix( colour, clamp( burning, 0.f, 1.f ), BURN_AMOUNT * mask );
    }

    _colourOut = vec4( skipLinearisation == 0u ? ToLinear( colour ) : colour, 1.f );
}
