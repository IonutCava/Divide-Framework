// Copyright (c) 2026 DIVIDE-Studio

#ifndef _ALPHA_TEST_DEPTH_FRAG_
#define _ALPHA_TEST_DEPTH_FRAG_

#define NO_OCCLUSION_TEX
#define NO_METALNESS_TEX
#include "materialData.frag"
#include "alphaTest.frag"

#if defined(ALPHA_TO_COVERAGE)
// Alpha-to-coverage needs an alpha output at location 0, even without a colour target
layout(location = 0) out vec4 _coverageOut;
#endif //ALPHA_TO_COVERAGE

// The colour pass tests for equal depth, so the coverage written here is the coverage it shades
void writeAlphaTestedDepth(in float coverage)
{
    if (coverage <= 0.f)
    {
        discard;
    }
#if defined(ALPHA_TO_COVERAGE)
    _coverageOut = vec4(0.f, 0.f, 0.f, coverage);
#endif //ALPHA_TO_COVERAGE
}

#endif //_ALPHA_TEST_DEPTH_FRAG_
