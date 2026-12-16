// Copyright (c) 2026 DIVIDE-Studio

#ifndef _PARALLAX_FRAG_
#define _PARALLAX_FRAG_

// The standard parallax march: ParallaxMarch and ParallaxShadow over one layer of a sampler2DArray. The including
// shader declares the sampler first and names it:
//
//   layout(binding = N) uniform sampler2DArray heightTextures;
//   #define PARALLAX_HEIGHT_ARRAY heightTextures
//   #include "parallax.frag"
//
// It then sets parallaxLayer and parallaxChannel before calling. parallaxChannel picks the texel component that holds
// the height: vec4(1, 0, 0, 0) for mesh height and vec4(0, 0, 0, 1) for decals, which keep it in the normal's alpha.
// Surfaces that blend several height sources instantiate parallaxMarch.cmn with their own hook instead.

#ifndef PARALLAX_HEIGHT_ARRAY
#error "Define PARALLAX_HEIGHT_ARRAY as the sampler2DArray that holds the height before including parallax.frag"
#endif

float parallaxLayer = 0.f;
vec4 parallaxChannel = vec4(1.f, 0.f, 0.f, 0.f);

#define PARALLAX_MARCH_NAME ParallaxMarch
#define PARALLAX_SHADOW_NAME ParallaxShadow
#define PARALLAX_SAMPLE_HEIGHT(UV, DX, DY) dot(textureGrad(PARALLAX_HEIGHT_ARRAY, vec3(UV, parallaxLayer), DX, DY), parallaxChannel)
#include "parallaxMarch.cmn"

#endif //_PARALLAX_FRAG_
