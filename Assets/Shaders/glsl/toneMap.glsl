-- Fragment

#include "utility.frag"

//ref: https://github.com/BruOp/bae

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texExposure;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texBloom;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_3) uniform sampler2D texGodRays;

layout(location = 0) out vec4 _colourOut;

// The weights the saturation matrix is built with on the CPU (linear sRGB to CIE Y). Keep in step with
// LUMINANCE_WEIGHTS in ToneMapSettings.cpp.
#define GRADE_LUMINANCE_WEIGHTS vec3(0.2126729f, 0.7151522f, 0.0721750f)

// The curves square their input, which would overflow to NaN. Beyond this bound a larger input no longer changes the image.
#define TONEMAP_MAX_INPUT 1000000.f

float Reinhard(float x) {
    return x / (1.0f + x);
}

float Reinhard2(float x) {
    const float L_white = 4.0f;
    return (x * (1.0f + x / (L_white * L_white))) / (1.0 + x);
}

float Tonemap_ACES(float x) {
    // Narkowicz 2015, "ACES Filmic Tone Mapping Curve"
    const float a = 2.51f;
    const float b = 0.03f;
    const float c = 2.43f;
    const float d = 0.59f;
    const float e = 0.14f;
    return (x * (a * x + b)) / (x * (c * x + d) + e);
}

float Tonemap_Unreal(float x) {
    // Unreal 3, Documentation: "Color Grading"
    // Adapted to be close to Tonemap_ACES, with similar range
    // Gamma 2.2 correction is baked in, don't use with sRGB conversion!
    return x / (x + 0.155) * 1.019;
}

float Tonemap_Uchimura(float x, float P, float a, float m, float l, float c, float b) {
    // Uchimura 2017, "HDR theory and practice"
    // Math: https://www.desmos.com/calculator/gslcdxvipg
    // Source: https://www.slideshare.net/nikuque/hdr-theory-and-practicce-jp
    float l0 = ((P - m) * l) / a;
    float L0 = m - m / a;
    float L1 = m + (1.0 - m) / a;
    float S0 = m + l0;
    float S1 = m + a * l0;
    float C2 = (a * P) / (P - S1);
    float CP = -C2 / P;
    float w0 = 1.0 - smoothstep(0.0, m, x);
    float w2 = step(m + l0, x);
    float w1 = 1.0 - w0 - w2;
    float T = m * pow(x / m, c) + b;
    float S = P - (P - S1) * exp(CP * (x - S0));
    float L = m + a * (x - m);
    return T * w0 + L * w1 + S * w2;
}

float Tonemap_Uchimura(float x) {
    const float P = 1.0f;  // max display brightness
    const float a = 1.0f;  // contrast
    const float m = 0.22f; // linear section start
    const float l = 0.4f;  // linear section length
    const float c = 1.33f; // black
    const float b = 0.0f;  // pedestal

    return Tonemap_Uchimura(x, P, a, m, l, c, b);
}

float Tonemap_Lottes(float x) {
    // Lottes 2016, "Advanced Techniques and Optimization of HDR Color Pipelines"
    const float a = 1.6f;
    const float d = 0.977f;
    const float hdrMax = 8.0f;
    const float midIn = 0.18f;
    const float midOut = 0.267f;
    // Can be precomputed
    const float b =
        (-pow(midIn, a) + pow(hdrMax, a) * midOut) /
        ((pow(hdrMax, a * d) - pow(midIn, a * d)) * midOut);
    const float c =
        (pow(hdrMax, a * d) * pow(midIn, a) - pow(hdrMax, a) * pow(midIn, a * d) * midOut) /
        ((pow(hdrMax, a * d) - pow(midIn, a * d)) * midOut);
    return pow(x, a) / (pow(x, a * d) * b + c);
}

float Uncharted2(float x)
{
    const float A = 0.15f;
    const float B = 0.50f;
    const float C = 0.10f;
    const float D = 0.20f;
    const float E = 0.02;
    const float F = 0.30f;
    const float W = 11.2f;

    x =  ((x*(A*x + C*B) + D*E) / (x*(A*x + B) + D*F)) - E / F;
    float white = ((W * (A * W + C * B) + D * E) / (W * (A * W + B) + D * F)) - E / F;
    
    return x / white;
}

vec3 convertRGB2Yxy(vec3 _rgb) {
    // Reference:
    // RGB/XYZ Matrices
    // http://www.brucelindbloom.com/index.html?Eqn_RGB_XYZ_Matrix.html
    vec3 xyz;
    xyz.x = dot(vec3(0.4124564f, 0.3575761f, 0.1804375f), _rgb);
    xyz.y = dot(vec3(0.2126729f, 0.7151522f, 0.0721750f), _rgb);
    xyz.z = dot(vec3(0.0193339f, 0.1191920f, 0.9503041f), _rgb);

    // Reference:
    // http://www.brucelindbloom.com/index.html?Eqn_XYZ_to_xyY.html
    const float sum = dot(xyz, vec3(1.0f));
    if (sum <= 0.f || xyz.y <= 0.f) {
        return vec3(0.f);
    }
    return vec3(xyz.y, xyz.x / sum, xyz.y / sum);
}

vec3 convertYxy2RGB(vec3 _Yxy) {
    // Reference:
    // http://www.brucelindbloom.com/index.html?Eqn_xyY_to_XYZ.html
    if (_Yxy.x <= 0.f || _Yxy.z <= 0.f) {
        return vec3(0.f);
    }

    vec3 xyz;
    xyz.x = _Yxy.x * _Yxy.y / _Yxy.z;
    xyz.y = _Yxy.x;
    xyz.z = _Yxy.x * (1.0f - _Yxy.y - _Yxy.z) / _Yxy.z;

    vec3 rgb;
    rgb.r = dot(vec3( 3.2404542f, -1.5371385f, -0.4985314f), xyz);
    rgb.g = dot(vec3(-0.9692660f,  1.8760108f,  0.0415560f), xyz);
    rgb.b = dot(vec3( 0.0556434f, -0.2040259f,  1.0572252f), xyz);
    return rgb;
}

// Only luminance is tone mapped, so a saturated colour can come back with a channel above the display range.
// Clipping that channel flattens the shading and shifts the hue. Blending towards grey of the same luminance
// keeps both: the strongest channel is rolled off from the knee to the top of the range.
vec3 FitDisplayRange(in vec3 colour, in float luminance)
{
    const float knee = 0.8f;
    const float peak = max(colour.r, max(colour.g, colour.b));
    if (peak <= knee)
    {
        return colour;
    }

    const float grey = min(luminance, 1.f);
    const float fittedPeak = knee + (1.f - knee) * (1.f - exp(-(peak - knee) / (1.f - knee)));
    return mix(vec3(grey), colour, Saturate((fittedPeak - grey) / max(peak - grey, 0.0001f)));
}

// A filmic curve applied to each channel instead of to luminance alone, so bright saturated colours lose saturation
// on their way to white, as they do on film. The input matrix takes linear sRGB to the ACES working primaries and
// blends the channels slightly, which keeps the hue of a saturated colour steady while one channel after another
// reaches the shoulder. The output matrix undoes it.
//
// ---- Begin code adapted from BakingLab (https://github.com/TheRealMJP/BakingLab, BakingLab/ACES.hlsl) ----
// The fit and both matrices are Stephen Hill's approximation of the ACES reference rendering and sRGB output
// transforms. Adapted from HLSL: the matrices are written as row dot products. BakingLab's licence follows.
//
// MIT License
//
// Copyright (c) 2016 MJP
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
vec3 tonemapACESPerChannel(in vec3 colour)
{
    vec3 working;
    working.r = dot(vec3(0.59719f, 0.35458f, 0.04823f), colour);
    working.g = dot(vec3(0.07600f, 0.90834f, 0.01566f), colour);
    working.b = dot(vec3(0.02840f, 0.13383f, 0.83777f), colour);

    // Not part of BakingLab
    working = min(working, vec3(TONEMAP_MAX_INPUT));

    const vec3 numerator = working * (working + 0.0245786f) - 0.000090537f;
    const vec3 denominator = working * (0.983729f * working + 0.4329510f) + 0.238081f;
    working = numerator / denominator;

    vec3 display;
    display.r = dot(vec3( 1.60475f, -0.53108f, -0.07367f), working);
    display.g = dot(vec3(-0.10208f,  1.10813f, -0.00605f), working);
    display.b = dot(vec3(-0.00327f, -0.07276f,  1.07602f), working);
    return Saturate(display);
}
// ---- End code adapted from BakingLab ----

float tonemapLuminance(in float luminance)
{
    luminance = min(luminance, TONEMAP_MAX_INPUT);

    if (mappingFunction == REINHARD)
    {
        return Reinhard(luminance);
    }
    else if (mappingFunction == REINHARD_MODIFIED)
    {
        return Reinhard2(luminance);
    }
    else if (mappingFunction == GT)
    {
        return Tonemap_Uchimura(luminance);
    }
    else if (mappingFunction == ACES)
    {
        return Tonemap_ACES(luminance);
    }
    else if (mappingFunction == UNREAL_ACES)
    {
        return Tonemap_Unreal(luminance);
    }
    else if (mappingFunction == AMD_ACES)
    {
        return Tonemap_Lottes(luminance);
    }
    else if (mappingFunction == GT_DIFF_PARAMETERS)
    {
        return Tonemap_Uchimura(luminance, 1.0f, 1.7f, 0.1f, 0.0f, 1.33f, 0.0f);
    }
    else if (mappingFunction == UNCHARTED_2)
    {
        return Uncharted2(luminance);
    }

    return luminance;
}

// Brings a colour with a negative channel back into the gamut without changing its luminance: it is blended towards
// its own grey just far enough for the lowest channel to reach zero. Clamping the channel instead would add light.
vec3 fitGamut(in vec3 colour)
{
    const float trough = min(colour.r, min(colour.g, colour.b));
    if (trough >= 0.f)
    {
        return colour;
    }

    const float grey = dot(colour, GRADE_LUMINANCE_WEIGHTS);
    if (grey <= 0.f)
    {
        return vec3(0.f);
    }

    // The max only absorbs rounding: the blend puts the lowest channel at zero.
    return max(mix(vec3(grey), colour, grey / (grey - trough)), vec3(0.f));
}

// Scene-referred grading of an exposed, scene-linear colour, before the tone curve: white balance, exposure offset and
// saturation (one matrix), then vibrance, then contrast around mid-grey. Working here leaves the highlight roll-off to
// the curve, so no control can push a colour out of the display range.
vec3 gradeScene(in vec3 colour)
{
    const float MID_GREY = 0.18f;

    // White balance and saturation above one can both leave the gamut.
    colour = fitGamut(vec3(dot(gradeSceneRow0, colour), dot(gradeSceneRow1, colour), dot(gradeSceneRow2, colour)));

    // Vibrance changes saturation less the more saturated a colour already is. Raising it can leave the gamut too.
    const float peak = max(colour.r, max(colour.g, colour.b));
    const float trough = min(colour.r, min(colour.g, colour.b));
    const float saturation = (peak - trough) / max(peak, 0.0001f);
    const float grey = dot(colour, GRADE_LUMINANCE_WEIGHTS);
    colour = fitGamut(mix(vec3(grey), colour, 1.f + gradeVibrance * (1.f - saturation)));

    return MID_GREY * pow(colour / MID_GREY, vec3(gradeContrast));
}

// Display-referred grading after the tone curve: lift, gamma and gain shape the shadows, midtones and highlights of the
// image the viewer sees. They work on the sRGB-encoded signal the display receives, and return linear values.
vec3 gradeDisplay(in vec3 colour)
{
    vec3 encoded = ToSRGBAccurate(Saturate(colour));
    encoded = encoded * gradeGain + gradeLift * (1.f - encoded);
    encoded = pow(Saturate(encoded), gradeInverseGamma);
    return ToLinearAccurate(encoded);
}

void main()
{
    const vec4 inputColour = texture(texScreen, VAR._texCoord);
    if (IsDebugPixel(inputColour.a))
    {
        _colourOut = vec4(inputColour.rgb, Luminance(inputColour.rgb));
        return;
    }

    vec3 bloomColour = texture(texBloom, VAR._texCoord).rgb;
    vec3 screenColour = mix(inputColour.rgb, bloomColour, vec3(bloomStrength));
    screenColour += texture(texGodRays, VAR._texCoord).rgb * godRaysStrength;

    if (skipToneMapping == 0u && mappingFunction != NONE)
    {
        const bool isPerChannel = mappingFunction == ACES_PER_CHANNEL;

        vec3 Yxy = vec3(0.f);
        if (hasSceneGrade != 0u || isPerChannel)
        {
            float exposure = manualExposureFactor;
            if (useAdaptiveExposure != 0u)
            {
                exposure /= 9.6f * texture(texExposure, VAR._texCoord).r + 0.0001f;
            }

            screenColour *= exposure;
            if (hasSceneGrade != 0u)
            {
                screenColour = gradeScene(screenColour);
            }
            if (!isPerChannel)
            {
                Yxy = convertRGB2Yxy(screenColour);
            }
        }
        else if (useAdaptiveExposure != 0u)
        {
            // The ungraded luminance path keeps its original operation order, so it stays bit-identical.
            Yxy = convertRGB2Yxy(screenColour);
            const float avgLuminance = texture(texExposure, VAR._texCoord).r;
            Yxy.x = (Yxy.x / (9.6f * avgLuminance + 0.0001f)) * manualExposureFactor;
        }
        else
        {
            Yxy = convertRGB2Yxy(screenColour * manualExposureFactor);
        }

        if (isPerChannel)
        {
            screenColour = tonemapACESPerChannel(screenColour);
        }
        else
        {
            Yxy.x = tonemapLuminance(Yxy.x);
            screenColour = FitDisplayRange(convertYxy2RGB(Yxy), Yxy.x);
        }

        if (hasDisplayGrade != 0u)
        {
            screenColour = gradeDisplay(screenColour);
        }
    }

    //Do not apply gamma correction here as edge-detection in subsequent passes work best in linear space
    _colourOut.rgb = screenColour;
    _colourOut.a = Luminance(_colourOut.rgb);
}
