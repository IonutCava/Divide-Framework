-- Fragment

#include "utility.frag"

layout(location = 0) out vec4 _colourOut;

uniform float animationSeconds;
uniform float flameStrength;
uniform uint skipLinearisation;
// Part of the image that never changes (the title): centre in xy, half size in zw. Image UVs, +v is up.
uniform vec4 stillRect;

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texDiffuse0;

// Largest up or down sway of a wing tip, in image heights
#define TIP_SWAY 0.0168f
// Where along a wing the sway starts and where it is complete: radians around the still region, 0 below it, PI above it
#define TIP_SWAY_FROM 1.73f
#define TIP_SWAY_TO 2.83f
// The outer ends of the lower feathers sway this much of what the upper tips do, and their licks grow with it
#define LOWER_TIPS 0.8f
// Distance from the centre line between the wings over which the sway fades in, in image heights
#define CENTRE_FADE 0.06f
// Longest flame lick, in image heights
#define LICK_LENGTH 0.015f
#define LICK_TAPS 6
// How much a lick thins out from its root to its end
#define LICK_THINNING 0.7f
// Distance from the still region over which the sway and the licks fade in, in image heights
#define STILL_FADE 0.05f
#define BURN_AMOUNT 0.6f
// Keeps the minified image crisp: below 1 the mip selection leans toward the sharper level
#define MIP_FOOTPRINT 0.7f

float splashHash( in vec2 p )
{
    p = fract( p * vec2( 123.34f, 456.21f ) );
    p += dot( p, p + 45.32f );
    return fract( p.x * p.y );
}

// Value noise in [0, 1]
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
    const float strength = clamp( flameStrength, 0.f, 1.f );

    const vec2 footprintX = dFdx( uv ) * MIP_FOOTPRINT;
    const vec2 footprintY = dFdy( uv ) * MIP_FOOTPRINT;

    const vec2 imageSize = vec2( textureSize( texDiffuse0, 0 ) );
    const float aspect = imageSize.x / imageSize.y;

    const vec2 outside = (abs( uv - stillRect.xy ) - stillRect.zw) * vec2( aspect, 1.f );
    const float stillDistance = length( max( outside, 0.f ) ) + min( max( outside.x, outside.y ), 0.f );
    const float stillFade = smoothstep( 0.f, STILL_FADE, stillDistance );

    // Tip sway: the wings wrap around the still region, from their root below it to their tips above it, so the
    // angle around its centre (mirrored left to right) says how far along a wing a pixel is. The last stretch of
    // each wing drifts up and down, more the closer to the tip, as if hinged where it leaves the wing.
    // The lower feathers fan out sideways below the still region instead, so theirs grows with the distance from
    // the centre line.
    // The sway value changes over time but hardly over space: a tongue moves as one piece and nothing travels
    // along it. Background pixels move with it, so the outlines move too.
    const vec2 q = (uv - stillRect.xy) * vec2( aspect, 1.f );
    const float side = q.x < 0.f ? -1.f : 1.f;
    const float across = abs( q.x );
    const float angle = atan( across + 1e-6f, -q.y );
    const float upperTips = smoothstep( TIP_SWAY_FROM, TIP_SWAY_TO, angle );
    const float lowerTips = LOWER_TIPS * smoothstep( 0.2f, 0.6f, across ) * (1.f - smoothstep( 0.3f, 0.42f, uv.y ));
    const float swayAmount = TIP_SWAY * strength * stillFade *
                             max( upperTips, lowerTips ) *
                             smoothstep( 0.f, CENTRE_FADE, across );
    const float tongue = angle * 1.2f + length( q ) * 2.f + side * 5.f;
    // Two noise layers of weight 1 and 0.4, each in [-0.5, 0.5]: dividing by 0.7 brings the sum to [-1, 1]
    const float sway = (splashNoise( vec2( t * 1.1f, tongue ) ) - 0.5f +
                        0.4f * (splashNoise( vec2( t * 2.3f + 7.f, tongue * 1.7f + 3.f ) ) - 0.5f)) / 0.7f;
    const vec2 source = uv + vec2( 0.f, swayAmount * sway );

    vec3 colour = textureGrad( texDiffuse0, source, footprintX, footprintY ).rgb;

    // Flame licks: flame grows upward out of every edge of the wings and falls back again, so the tongues' tips
    // and outlines flicker like fire while their painted shape stays.
    // The flicker pattern is made of narrow, tall cells in two layers that rise at different speeds: where they
    // overlap changes all the time, so licks flare up and die in place rather than slide along an edge.
    const float tips = max( smoothstep( 0.35f, 0.9f, uv.y ), lowerTips );
    const float x = uv.x * aspect;
    const float flicker = 0.6f * splashNoise( vec2( x * 21.f, uv.y * 5.f - t * 2.6f ) ) +
                          0.4f * splashNoise( vec2( x * 37.f + 9.f, uv.y * 8.f - t * 4.3f + 4.f ) );
    const float lickLength = LICK_LENGTH * strength * (0.35f + 0.65f * tips) * stillFade *
                             smoothstep( 0.35f, 0.85f, flicker );
    if ( lickLength > 0.f )
    {
        // Look straight down, as far as the lick is long. The pixel below that is most clearly more flame than
        // this one reaches up to here, and nearer pixels count for more. A lick only ever adds flame.
        const float base = wingMask( colour );
        float weight = 0.f;
        vec3 lick = colour;
        for ( int i = 1; i <= LICK_TAPS; ++i )
        {
            const float along = float( i ) / float( LICK_TAPS );
            const vec3 tap = textureGrad( texDiffuse0, source - vec2( 0.f, along * lickLength ), footprintX, footprintY ).rgb;
            const float tapWeight = smoothstep( 0.f, 0.4f, wingMask( tap ) - base ) * (1.f - LICK_THINNING * along);
            if ( tapWeight > weight )
            {
                weight = tapWeight;
                lick = tap;
            }
        }
        colour = mix( colour, lick, weight );
    }

    const float mask = wingMask( colour ) * strength;
    if ( mask > 0.f )
    {
        // Burning pulse: each wing throbs between embers and hot flame in its own hue (orange left, blue right)
        // Warmth fades smoothly where the artwork blends orange into blue, so neighbouring pixels never flip palettes
        const float warmth = smoothstep( -0.25f, 0.25f, colour.r - colour.b );
        const vec3 ember = mix( vec3( 0.04f, 0.22f, 0.85f ), vec3( 0.85f, 0.28f, 0.04f ), warmth );
        const vec3 hot = mix( vec3( 0.55f, 0.92f, 1.f ), vec3( 1.f, 0.86f, 0.42f ), warmth );
        const float heat = clamp( 0.4f * splashTurbulence( vec2( uv.x * 9.f, uv.y * 7.f - t * 2.1f ) ) +
                                  0.2f * splashNoise( vec2( uv.x * 3.f + 5.f, uv.y * 2.5f - t * 0.6f ) ) +
                                  0.4f * (0.5f + 0.5f * sin( t * 2.4f - uv.y * 5.f )), 0.f, 1.f );
        const float value = max( colour.r, max( colour.g, colour.b ) );
        const vec3 burning = mix( ember, hot, heat ) * value * (0.8f + 0.4f * heat);
        colour = mix( colour, clamp( burning, 0.f, 1.f ), BURN_AMOUNT * mask );
    }

    _colourOut = vec4( skipLinearisation == 0u ? ToLinear( colour ) : colour, 1.f );
}
