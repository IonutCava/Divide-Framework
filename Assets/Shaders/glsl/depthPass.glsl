-- Fragment.PrePass

// Copyright (c) 2026 DIVIDE-Studio

#if defined(ALPHA_TEST_DEPTH_PASS)

#include "alphaTestDepth.frag"

void main() {
#if defined( MESH_POM )
    prepareMeshParallax();
#endif
    const NodeMaterialData data = dvd_Materials[MATERIAL_IDX];
    writeAlphaTestedDepth(alphaTestCoverage(getAlpha(data, vec3(VAR._texCoord, 0)), dvd_AlphaCutoff(data)));
}

#else //ALPHA_TEST_DEPTH_PASS

#define DECAL_RECEIVER
#include "prePass.frag"
#if defined(USE_ALPHA_DISCARD)
#include "materialData.frag"
#endif //USE_ALPHA_DISCARD

void main() {
#if defined( RELIEF_FORWARD_ONLY )
    // Reflections and ambient occlusion are off, so only the colour pass marches and derives the relief normal and
    // roughness. Contact traces for local shadows still read this normal and accept the smooth surface.
    const float facing = dvd_IsDoubleSided( dvd_Materials[MATERIAL_IDX] ) ? 2.f * float( gl_FrontFacing ) - 1.f : 1.f;
    writeGBuffer( normalize( VAR._normalWV ) * facing, 1.f );
#else //RELIEF_FORWARD_ONLY
#if defined( MESH_POM )
    prepareMeshParallax();
#endif
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    const NodeMaterialData data = dvd_Materials[MATERIAL_IDX];
    // Resolve material and decal gradients before alpha discard removes neighbouring lanes.
    writeGBuffer( data, normalDerivativesSq );
#if defined(USE_ALPHA_DISCARD)
    if (getAlpha(data, vec3(VAR._texCoord, 0)) < dvd_AlphaCutoff(data)) {
        discard;
    }
#endif //USE_ALPHA_DISCARD
#endif //RELIEF_FORWARD_ONLY
}

#endif //ALPHA_TEST_DEPTH_PASS

-- Fragment.Shadow

#if defined(USE_ALPHA_DISCARD)
#include "materialData.frag"
#include "alphaTest.frag"
#endif //USE_ALPHA_DISCARD

#if defined(ALPHA_TO_COVERAGE)
// Alpha-to-coverage needs an alpha output at location 0, even without a colour target
layout(location = 0) out vec4 _coverageOut;
#endif //ALPHA_TO_COVERAGE

void main() {
#if defined(USE_ALPHA_DISCARD)
    const NodeMaterialData data = dvd_Materials[MATERIAL_IDX];
    const float coverage = alphaTestCoverage(getAlpha(data, vec3(VAR._texCoord, 0)), dvd_AlphaCutoff(data));
    if (coverage <= 0.f) {
        discard;
    }
#else //USE_ALPHA_DISCARD
    const float coverage = 1.f;
#endif //USE_ALPHA_DISCARD

#if defined(ALPHA_TO_COVERAGE)
    _coverageOut = vec4(0.f, 0.f, 0.f, coverage);
#endif //ALPHA_TO_COVERAGE
}

--Fragment.Shadow.VSM

#if defined(USE_ALPHA_DISCARD)
#include "materialData.frag"
#include "alphaTest.frag"
#endif //USE_ALPHA_DISCARD
#include "vsm.frag"

#if defined(ALPHA_TO_COVERAGE)
// Alpha-to-coverage reads the alpha of output 0. The two-channel moments target ignores it.
layout(location = 0) out vec4 _colourOut;
#else //ALPHA_TO_COVERAGE
layout(location = 0) out vec2 _colourOut;
#endif //ALPHA_TO_COVERAGE

void main() {
    const vec2 moments = computeMoments();
#if defined(USE_ALPHA_DISCARD)
    const NodeMaterialData data = dvd_Materials[MATERIAL_IDX];
    const float coverage = alphaTestCoverage(getAlpha(data, vec3(VAR._texCoord, 0)), dvd_AlphaCutoff(data));
    if (coverage <= 0.f) {
        discard;
    }
#else //USE_ALPHA_DISCARD
    const float coverage = 1.f;
#endif //USE_ALPHA_DISCARD

#if defined(ALPHA_TO_COVERAGE)
    _colourOut = vec4(moments, 0.f, coverage);
#else //ALPHA_TO_COVERAGE
    _colourOut = moments;
#endif //ALPHA_TO_COVERAGE
}

--Fragment.LineariseDepthBuffer

#include "utility.frag"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texDepth;

//linear depth
layout(location = 0) out float _output;

#define MAX_HALF_FLOAT 65504.f

void main() {
    const float depth = texture(texDepth, VAR._texCoord).r;
    _output = min(ToLinearDepth(depth, _zPlanes), MAX_HALF_FLOAT);
}
