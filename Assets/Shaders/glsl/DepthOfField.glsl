/*
DoF with bokeh GLSL shader v2.4
by Martins Upitis (martinsh) (devlog-martinsh.blogspot.com)

----------------------
The shader is Blender Game Engine ready, but it should be quite simple to adapt for your engine.

This work is licensed under a Creative Commons Attribution 3.0 Unported License.
So you are free to share, modify and adapt it for your needs, and even use it for commercial use.
I would also love to hear about a project you are using it.

Have fun,
Martins
----------------------

*/

-- Fragment

#include "utility.frag"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texLinearDepth;

layout(location = 0) out vec4 _colourOut;

//------------------------------------------
//user variables

int samples = FIRST_RING_SAMPLES; //samples on the first ring
int rings = RING_COUNT;

float CoC = 0.03f;//circle of confusion size in mm (35mm film = 0.03mm)

float vignfade = 22.0f; //f-stops till vignete fades

float maxblur = 1.0f; //clamp value of max blur (0.0 = no blur,1.0 default)

float threshold = 0.5f; //highlight threshold;
float gain = 2.0f; //highlight gain;

float bias = 0.5f; //bokeh edge bias
float fringe = 0.7f; //bokeh chromatic aberration/fringing

float namount = 0.0001f; //dither amount

#if defined(USE_DEPTH_BLUR)
float dbsize = 1.25f; //depthblursize
#endif

/*
next part is experimental
not looking good with small sample and ring count
looks okay starting from samples = 4, rings = 4
*/
#if defined(USE_PENTAGON)
float feather = 0.4; //pentagon shape feather
#endif

//------------------------------------------
float width = size.x;
float height = size.y;
vec2 texel = vec2(1.0f / width, 1.0f / height);

float znear = _zPlanes.x;
float zfar = _zPlanes.y;

#if defined(USE_PENTAGON)
float penta(in vec2 coords) //pentagonal shape
{
    float scale = float(rings) - 1.3;
    vec4  HS0 = vec4( 1.0,         0.0,         0.0,  1.0);
    vec4  HS1 = vec4( 0.309016994, 0.951056516, 0.0,  1.0);
    vec4  HS2 = vec4(-0.809016994, 0.587785252, 0.0,  1.0);
    vec4  HS3 = vec4(-0.809016994,-0.587785252, 0.0,  1.0);
    vec4  HS4 = vec4( 0.309016994,-0.951056516, 0.0,  1.0);
    vec4  HS5 = vec4( 0.0        ,0.0         , 1.0,  1.0);
    
    vec4  one = vec4( 1.0 );
    
    vec4 P = vec4((coords),vec2(scale, scale)); 
    
    vec4 dist = vec4(0.0);
    float inorout = -4.0;
    
    dist.x = dot( P, HS0 );
    dist.y = dot( P, HS1 );
    dist.z = dot( P, HS2 );
    dist.w = dot( P, HS3 );
    
    dist = smoothstep( -feather, feather, dist );
    
    inorout += dot( dist, one );
    
    dist.x = dot( P, HS4 );
    dist.y = HS5.w - abs( P.z );
    
    dist = smoothstep( -feather, feather, dist );
    inorout += dist.x;
    
    return clamp( inorout, 0.0, 1.0 );
}
#endif

#if defined(USE_DEPTH_BLUR)
float bdepth(in vec2 coords) //blurring depth
{
    float d = 0.0f;
    float kernel[9];
    vec2 offset[9];
    
    const vec2 wh = texel * dbsize;
    
    offset[0] = vec2(-wh.x,-wh.y);
    offset[1] = vec2( 0.0, -wh.y);
    offset[2] = vec2( wh.x, -wh.y);
    
    offset[3] = vec2(-wh.x,  0.0);
    offset[4] = vec2( 0.0,   0.0);
    offset[5] = vec2( wh.x,  0.0);
    
    offset[6] = vec2(-wh.x, wh.y);
    offset[7] = vec2( 0.0,  wh.y);
    offset[8] = vec2( wh.x, wh.y);
    
    kernel[0] = 1.0/16.0;   kernel[1] = 2.0/16.0;   kernel[2] = 1.0/16.0;
    kernel[3] = 2.0/16.0;   kernel[4] = 4.0/16.0;   kernel[5] = 2.0/16.0;
    kernel[6] = 1.0/16.0;   kernel[7] = 2.0/16.0;   kernel[8] = 1.0/16.0;
    
    
    for( int i=0; i<9; i++ )
    {
        const float tmp = texture(texLinearDepth, coords + offset[i]).r;
        d += tmp * kernel[i];
    }
    
    return d;
}
#endif

//filtering can hide the mark of a debug pixel, so any alpha below 1 needs a look at the four texels
bool readsDebugPixel(in vec2 uv, in float alpha)
{
    if (alpha > 0.999f)
    {
        return false;
    }
    const vec4 alphas = textureGather(texScreen, uv, 3);
    return IsDebugPixel(min(min(alphas.x, alphas.y), min(alphas.z, alphas.w)));
}

//a - 0 if one of the reads touches a debug pixel, otherwise 1
vec4 colourProc(in vec2 coords, in float blur)
{
    const vec2 uvRed   = coords + vec2( 0.0f,   1.0f)*texel*fringe*blur;
    const vec2 uvGreen = coords + vec2(-0.866f,-0.5f)*texel*fringe*blur;
    const vec2 uvBlue  = coords + vec2( 0.866f,-0.5f)*texel*fringe*blur;

    const vec4 red   = texture(texScreen, uvRed);
    const vec4 green = texture(texScreen, uvGreen);
    const vec4 blue  = texture(texScreen, uvBlue);

    if (readsDebugPixel(uvRed, red.a) || readsDebugPixel(uvGreen, green.a) || readsDebugPixel(uvBlue, blue.a))
    {
        return vec4(0.0f);
    }

    const vec3 col = vec3(red.r, green.g, blue.b);

    const vec3 lumcoeff = vec3(0.299f,0.587f,0.114f);
    const float lum = dot(col.rgb, lumcoeff);
    const float thresh = max((lum - threshold) * gain, 0.0f);

    return vec4(col + mix(vec3(0.0f), col, thresh * blur), 1.0f);
}

vec2 rand(in vec2 coord) //generating noise/pattern texture for dithering
{
    float noiseX = ((fract(1.0f - coord.s * (width * 0.5f)) * 0.25f) + (fract(coord.t * (height * 0.5f)) * 0.75f)) * 2.0f - 1.0f;
    float noiseY = ((fract(1.0f - coord.s * (width * 0.5f)) * 0.75f) + (fract(coord.t * (height * 0.5f)) * 0.25f)) * 2.0f - 1.0f;

#if defined(USE_NOISE)
        noiseX = Saturate(fract(sin(dot(coord ,vec2(12.9898f,78.233f)))        * 43758.5453f)) * 2.0f - 1.0f;
        noiseY = Saturate(fract(sin(dot(coord ,vec2(12.9898f,78.233f) * 2.0f)) * 43758.5453f)) * 2.0f - 1.0f;
#endif

    return vec2(noiseX,noiseY);
}

vec3 debugFocus(in vec3 col, in float blur, in float depth) {
    const float edge = 0.002f * depth; //distance based edge smoothing
    const float m = Saturate(smoothstep(0.0f,        edge, blur));
    const float e = Saturate(smoothstep(1.0f - edge, 1.0f, blur));

    col = mix(col, vec3(1.0f, 0.5f, 0.0f) , (1.0f - m) * 0.6f);
    col = mix(col, vec3(0.0f, 0.5f, 1.0f), ((1.0f - e) - (1.0f - m)) * 0.2f);

    return col;
}

float vignette(in vec2 coord) {
    const float dist = distance(coord, vec2(0.5f, 0.5f));
    const float offset = fstop / vignfade;
    const float inner = min(vignin, vignout) + offset;
    const float outer = max(vignin, vignout) + offset;
    return outer > inner ? 1.f - smoothstep(inner, outer, dist) : 1.f - step(inner, dist);
}

#define OWN_FOCUS_GATHER 1u
#define OWN_FOCUS_SMOOTH 2u
#define OWN_FOCUS_SAMPLES 24

//blur radii of four texels, in texels
vec4 ownFocusRadii(in vec4 depths, in float viewHeight)
{
    const vec4 offset = depths - focalDepth;
    const vec4 far = clamp((offset - fdofstart) / fdofdist, 0.f, 1.f) * farRadius;
    const vec4 near = clamp((-offset - ndofstart) / ndofdist, 0.f, 1.f) * nearRadius;
    return mix(near, far, greaterThan(offset, vec4(0.f))) * strength * viewHeight;
}

//a texel spreads no farther than its own blur, so sharp texels stay out of their blurred neighbours
float ownFocusWeight(in float radius, in float dist)
{
    return Saturate(radius - dist + 0.5f);
}

//rgb - blurred colour, a - blur radius in texels, or the mark of a debug pixel
vec4 ownFocusGather()
{
    const ivec2 texels = textureSize(texLinearDepth, 0);
    const ivec2 centre = clamp(ivec2(VAR._texCoord * texels), ivec2(0), texels - 1);
    const vec4 own = texelFetch(texScreen, centre, 0);
    if (IsDebugPixel(own.a))
    {
        return own;
    }
    vec3 col = own.rgb;

    const float radius = ownFocusRadii(texelFetch(texLinearDepth, centre, 0).rrrr, texels.y).x;
    if (radius < 0.5f)
    {
        return vec4(col, radius);
    }

    //every pixel turns the pattern differently (interleaved gradient noise, Jimenez 2014), which the smoothing pass averages out
    const float turn = 2.f * M_PI * fract(52.9829189f * fract(dot(vec2(centre), vec2(0.06711056f, 0.00583715f))));
    const mat2 goldenAngle = mat2(-0.73736888f, 0.67549029f, -0.67549029f, -0.73736888f);
    vec2 direction = vec2(cos(turn), sin(turn));

    float weights = 1.f;
    for (int i = 0; i < OWN_FOCUS_SAMPLES; ++i)
    {
        const float dist = sqrt((float(i) + 0.5f) / OWN_FOCUS_SAMPLES) * radius;
        const vec2 position = vec2(centre) + direction * dist;
        const ivec2 block = clamp(ivec2(floor(position)), ivec2(0), texels - 2);
        const vec2 nearest = step(0.5f, position - vec2(block));
        const vec4 radii = ownFocusRadii(textureGather(texLinearDepth, vec2(block + 1) / texels), texels.y);

        //The average of 2x2 texels catches small highlights that single texels miss. If one of the four is too sharp to spread
        //this far, only the nearest counts. Otherwise fine sharp objects would keep every sample out of the background between them.
        const float smallest = min(min(radii.x, radii.y), min(radii.z, radii.w));
        const bool useAverage = smallest >= dist;
        const float spread = useAverage ? smallest : mix(mix(radii.w, radii.z, nearest.x), mix(radii.x, radii.y, nearest.x), nearest.y);
        const vec2 uv = (vec2(block) + (useAverage ? vec2(1.f) : nearest + 0.5f)) / texels;
        const vec4 blurred = textureLod(texScreen, uv, 0.f);
        const float weight = readsDebugPixel(uv, blurred.a) ? 0.f : ownFocusWeight(spread, dist);
        col += blurred.rgb * weight;
        weights += weight;
        direction = goldenAngle * direction;
    }
    return vec4(col / weights, radius);
}

vec4 ownFocusSmooth()
{
    const ivec2 texels = textureSize(texScreen, 0);
    const ivec2 centre = clamp(ivec2(VAR._texCoord * texels), ivec2(0), texels - 1);
    const vec4 own = texelFetch(texScreen, centre, 0);
    if (own.a < 0.5f)
    {
        return vec4(own.rgb, IsDebugPixel(own.a) ? own.a : 1.f);
    }

    vec3 col = vec3(0.f);
    float weights = 0.f;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const vec4 blurred = texelFetch(texScreen, clamp(centre + ivec2(x, y), ivec2(0), texels - 1), 0);
            const float weight = ownFocusWeight(blurred.a, length(vec2(x, y)));
            col += blurred.rgb * weight;
            weights += weight;
        }
    }
    return vec4(col / weights, 1.f);
}

void main() 
{
    if (ownFocus == OWN_FOCUS_GATHER)
    {
        _colourOut = ownFocusGather();
        return;
    }
    if (ownFocus == OWN_FOCUS_SMOOTH)
    {
        _colourOut = ownFocusSmooth();
        return;
    }

    const vec4 screenColour = texture(texScreen, VAR._texCoord);
    if (IsDebugPixel(screenColour.a))
    {
        _colourOut = screenColour;
        return;
    }

    //scene depth calculation
#if defined(USE_DEPTH_BLUR)
    const float depth = bdepth(VAR._texCoord);
#else
    const float depth = texture(texLinearDepth, VAR._texCoord).r;
#endif

    //focal plane calculation
    const float fDepth = autofocus != 0u ? texture(texLinearDepth, focus).r : focalDepth;

    //dof blur factor calculation
    float blur = 0.0;

    if (manualdof != 0u) {
        float a = depth - fDepth; //focal plane
        float b = (a - fdofstart) / fdofdist; //far DoF
        float c = (-a - ndofstart) / ndofdist; //near Dof
        blur = (a > 0.0f) ? b : c;
    } else {
        float f = focalLength; //focal length in mm
        float d = fDepth * 1000.0f; //focal plane in mm
        float o = depth * 1000.0f; //depth in mm

        float a = (o * f) / (o - f);
        float b = (d * f) / (d - f);
        float c = (d - f) / (d * fstop * CoC);

        blur = abs(a - b) * c;
    }
    blur = Saturate(blur) * strength;

    // calculation of pattern for dithering
    const vec2 noise = rand(VAR._texCoord) * namount * blur;

    // getting blur x and y step factor
    const float w = texel.x * blur * maxblur + noise.x;
    const float h = texel.y * blur * maxblur + noise.y;

    // calculation of final color

    vec3 col = screenColour.rgb;

    if (blur >= 0.05f)  {
        float s = 1.0f;
        for (int i = 1; i <= rings; ++i)
        {
            int ringsamples = i * samples;

            for (int j = 0 ; j < ringsamples; ++j)
            {
                const float step = M_PI * 2.0f / float(ringsamples);
                const float pw = (cos(float(j) * step) * float(i));
                const float ph = (sin(float(j) * step) * float(i));
    #           if defined(USE_PENTAGON)
                const float p = penta(vec2(pw,ph));
    #           else
                const float p = 1.0f;
    #           endif

                const vec4 blurred = colourProc(VAR._texCoord + vec2(pw*w, ph*h), blur);
                const float weight = blurred.a * mix(1.0f, (float(i)) / (float(rings)), bias) * p;
                col += blurred.rgb * weight;
                s += weight;
            }
        }
    
        col /= s;  //divide by sample count
    }

    if (showFocus != 0u) {
        col = debugFocus(col, blur, depth);
    }

    if (vignetting != 0u) {
        col *= mix(1.f, vignette(VAR._texCoord), strength);
    }

    _colourOut = vec4(col, 1.0);
}
