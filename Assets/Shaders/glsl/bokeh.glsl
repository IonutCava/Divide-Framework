-- Fragment.Shrink

//rgb: the blurred part of a texel, a: its blur radius in texels of this image, 0 if nothing in it blurs

#include "utility.cmn"
#include "bokeh.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texLinearDepth;

layout(location = 0) out vec4 _colourOut;

void main()
{
    const ivec2 last = textureSize(texScreen, 0) - 1;
    const int side = int(texelSize);
    const ivec2 first = ivec2(VAR._texCoord * smallSize) * side;
    const float focusDepth = BokehFocusDepth(texLinearDepth);

    vec3 blurred = vec3(0.f);
    float radii = 0.f;
    float weights = 0.f;
    for (int y = 0; y < side; ++y)
    {
        for (int x = 0; x < side; ++x)
        {
            const ivec2 pixel = min(first + ivec2(x, y), last);
            const vec4 colour = texelFetch(texScreen, pixel, 0);
            if (IsDebugPixel(colour.a))
            {
                continue;
            }
            const float radius = BokehRadius(texelFetch(texLinearDepth, pixel, 0).r, focusDepth);
            const float weight = Saturate(radius - BOKEH_SHARP_PIXELS);
            blurred += colour.rgb * weight;
            radii += radius * weight;
            weights += weight;
        }
    }

    _colourOut = weights > 0.f ? vec4(blurred / weights, radii / (weights * texelSize)) : vec4(0.f);
}

-- Fragment.Gather

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texSmall;

layout(location = 0) out vec4 _colourOut;

//How much more light than it has a highlight may add to a blurred area
#define MAX_GAIN 6.f

//Distance from the centre of a disc, stretched so that it reaches the radius at the edge of the aperture
float ApertureDistance(in vec2 offset, in float radius, in vec2 squeeze)
{
    float dist = length(offset);
    if (blades > 0.f && dist > 0.f)
    {
        const float sector = 2.f * M_PI / blades;
        const float angle = mod(atan(offset.x, offset.y), sector) - 0.5f * sector;
        dist *= cos(angle) / cos(0.5f * sector);
    }
    //The front and back rims of a lens cut its light from both sides away from the centre of the view
    const vec2 shift = squeeze * radius;
    return max(dist, max(length(offset - shift), length(offset + shift)));
}

void main()
{
    const ivec2 size = ivec2(smallSize);
    const ivec2 centre = min(ivec2(VAR._texCoord * smallSize), size - 1);
    const vec4 own = texelFetch(texSmall, centre, 0);
    _colourOut = own;
    if (own.a <= 0.f)
    {
        return;
    }

    const vec2 fromCentre = (VAR._texCoord * 2.f - 1.f) * vec2(smallSize.x / smallSize.y, 1.f);
    const vec2 squeeze = fromCentre * catEye * min(0.3f, 0.6f / max(length(fromCentre), M_EPSILON));

    //Averages whose weights ignore brightness, follow it and follow its square. The last two let small bright points win
    //over darker surroundings, but change nothing where everything is equally bright, at any exposure.
    vec4 plain = vec4(0.f);
    vec4 bright = vec4(0.f);
    float darkness = 0.f;
    const int reach = int(own.a + 0.75f);
    for (int y = -reach; y <= reach; ++y)
    {
        for (int x = -reach; x <= reach; ++x)
        {
            const ivec2 texel = centre + ivec2(x, y);
            if (any(lessThan(texel, ivec2(0))) || any(greaterThanEqual(texel, size)))
            {
                continue;
            }
            const vec4 colour = texelFetch(texSmall, texel, 0);
            const float dist = ApertureDistance(vec2(-x, -y), colour.a, squeeze);
            //A texel lights only its own disc, so sharp texels stay out of blurred ones
            float weight = Saturate((min(colour.a, own.a) - dist) / 1.5f + 0.5f);
            if (x == 0 && y == 0)
            {
                weight = 1.f;
            }
            weight *= 1.f + 3.f * rim * smoothstep(0.5f, 1.f, dist / max(colour.a, 1.f));

            const float luma = GET_LUMA_VEC3(colour.rgb);
            plain += vec4(colour.rgb, 1.f) * weight;
            bright += vec4(colour.rgb, 1.f) * weight * luma * luma;
            darkness += weight / max(luma, M_EPSILON);
        }
    }

    vec3 result = plain.rgb / plain.a;
    if (bright.a > 0.f)
    {
        const vec3 highlight = bright.rgb / bright.a;
        const float surroundings = plain.a / darkness;
        const float limit = mix(surroundings, GET_LUMA_VEC3(result), MAX_GAIN);
        result = mix(result, highlight * min(limit / max(GET_LUMA_VEC3(highlight), M_EPSILON), 1.f), highlights);
    }
    _colourOut = vec4(result, own.a);
}

-- Fragment.Combine

#include "utility.cmn"
#include "bokeh.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texLinearDepth;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texGathered;

layout(location = 0) out vec4 _colourOut;

void main()
{
    const ivec2 screen = textureSize(texScreen, 0);
    const ivec2 pixel = min(ivec2(VAR._texCoord * screen), screen - 1);
    const vec4 own = texelFetch(texScreen, pixel, 0);
    if (IsDebugPixel(own.a))
    {
        _colourOut = own;
        return;
    }
    vec3 colour = own.rgb;
    const float radius = BokehRadius(texelFetch(texLinearDepth, pixel, 0).r, BokehFocusDepth(texLinearDepth));

    if (radius > BOKEH_SHARP_PIXELS)
    {
        //A smooth curve through 3x3 texels. Bright texels count less, or the steps between them and dark ones would show.
        const vec2 position = (vec2(pixel) + 0.5f) / texelSize;
        const ivec2 centre = ivec2(position);
        const vec2 offset = position - vec2(centre) - 0.5f;
        const vec2 shares[3] = { 0.5f * (0.5f - offset) * (0.5f - offset), 0.75f - offset * offset, 0.5f * (0.5f + offset) * (0.5f + offset) };
        vec4 sum = vec4(0.f);
        for (int i = 0; i < 9; ++i)
        {
            const ivec2 cell = ivec2(i % 3, i / 3);
            const vec4 gathered = texelFetch(texGathered, clamp(centre + cell - 1, ivec2(0), ivec2(smallSize) - 1), 0);
            if (gathered.a > 0.f)
            {
                const float share = (shares[cell.x].x * shares[cell.y].y + M_EPSILON) / (1.f + GET_LUMA_VEC3(gathered.rgb));
                sum += vec4(gathered.rgb, 1.f) * share;
            }
        }
        if (sum.a > 0.f)
        {
            colour = mix(colour, sum.rgb / sum.a, smoothstep(BOKEH_SHARP_PIXELS, max(texelSize, 1.5f), radius));
        }
    }

    if (showFocus)
    {
        const float blurred = Saturate(radius / max(max(nearRadius, farRadius), M_EPSILON));
        colour = mix(mix(colour, vec3(0.f, 0.5f, 1.f), 0.2f), mix(colour, vec3(1.f, 0.5f, 0.f), 0.6f), radius <= BOKEH_SHARP_PIXELS ? 1.f : 0.f);
        colour *= 1.f - 0.5f * blurred;
    }
    _colourOut = vec4(colour, 1.f);
}
