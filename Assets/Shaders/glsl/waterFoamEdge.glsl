-- Compute

// Copyright (c) 2026 DIVIDE-Studio

#include "utility.cmn"
#include "waterComposite.cmn"

// Rewrites the refraction target's alpha with WATER_FOAM_EDGE, measured from the refracted scene up to the water surface.
DESCRIPTOR_SET_RESOURCE_LAYOUT( PER_DRAW, IMAGE_0, rgba16f ) uniform ACCESS_RW image2D refractionImage;
DESCRIPTOR_SET_RESOURCE( PER_DRAW, TEX_1 ) uniform sampler2D refractionDepth;

layout(local_size_x = LOCAL_SIZE, local_size_y = LOCAL_SIZE, local_size_z = 1) in;
void main()
{
    const ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    const ivec2 size = imageSize(refractionImage);
    if (any(greaterThanEqual(texel, size)))
    {
        return;
    }

    const vec2 uv = (vec2(texel) + 0.5f) / vec2(size);
    const vec3 positionV = ViewSpacePos(uv, texelFetch(refractionDepth, texel, 0).r, invProjectionMatrix);
    // The view-space surface plane faces out of the water, so points under the surface have a negative distance.
    const float depthBelow = -(dot(surfacePlaneV.xyz, positionV) + surfacePlaneV.w);

    const vec4 colour = imageLoad(refractionImage, texel);
    imageStore(refractionImage, texel, vec4(colour.rgb, WATER_FOAM_EDGE(depthBelow, foamWidth)));
}
