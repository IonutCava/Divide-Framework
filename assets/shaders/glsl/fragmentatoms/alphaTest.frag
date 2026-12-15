// Copyright (c) 2026 DIVIDE-Studio

#ifndef _ALPHA_TEST_FRAG_
#define _ALPHA_TEST_FRAG_

// Coverage in [0, 1] for an alpha-tested fragment. Zero means the fragment is cut out: alpha below the cutoff.
// With alpha-to-coverage, alpha is rescaled around the cutoff so the edge spans about one pixel and the hardware turns the
// remaining fraction into a sample mask. Without it, this is a plain alpha test. Call it before any discard: it uses derivatives.
float alphaTestCoverage(in float alpha, in float cutoff)
{
#if defined(ALPHA_TO_COVERAGE)
    // Flat alpha has no edge to smooth: a plain test keeps alpha == cutoff (an opaque texel at cutoff 1) fully covered
    const float alphaWidth = fwidth(alpha);
    if (alphaWidth < 1e-4f)
    {
        return alpha < cutoff ? 0.f : 1.f;
    }
    return Saturate((alpha - cutoff) / alphaWidth + 0.5f);
#else //ALPHA_TO_COVERAGE
    return alpha < cutoff ? 0.f : 1.f;
#endif //ALPHA_TO_COVERAGE
}

// Content without a material cutoff (grass, impostors) uses the engine's
float alphaTestCoverage(in float alpha)
{
    return alphaTestCoverage(alpha, ALPHA_DISCARD_THRESHOLD);
}

// Fades alpha-tested coverage without moving the cutoff edge.
// Alpha-to-coverage turns the fraction into partial sample masks; otherwise a screen-space dither decides.
float alphaTestFade(in float coverage, in float fade)
{
#if defined(ALPHA_TO_COVERAGE)
    return coverage * fade;
#else //ALPHA_TO_COVERAGE
    // Interleaved gradient noise (Jimenez 2014)
    const float dither = fract(52.9829189f * fract(dot(gl_FragCoord.xy, vec2(0.06711056f, 0.00583715f))));
    return fade > dither ? coverage : 0.f;
#endif //ALPHA_TO_COVERAGE
}

#endif //_ALPHA_TEST_FRAG_
