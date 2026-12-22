-- Vertex

#include "nodeDataInput.cmn"

layout(location = ATTRIB_TEXCOORD) in vec2 inTexCoordData;
layout(location = ATTRIB_GENERIC)  in vec2 inGenericData;

layout(location = ATTRIB_FREE_START + 0) out vec2 Frag_UV;
#if !defined(IMGUI_OPAQUE_PREVIEW)
layout(location = ATTRIB_COLOR) in vec4 inColourData;
layout(location = ATTRIB_FREE_START + 1) out vec4 Frag_Color;
#endif

void main()
{
    Frag_UV = inTexCoordData;
#if !defined(IMGUI_OPAQUE_PREVIEW)
    Frag_Color = inColourData;
#endif
    gl_Position = dvd_ViewProjectionMatrix * vec4(inGenericData,0,1);
}

-- Fragment

#include "utility.frag"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D Texture;
layout(location = ATTRIB_FREE_START + 0) in vec2 Frag_UV;
#if !defined(IMGUI_OPAQUE_PREVIEW)
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2DArray Texture2;
layout(location = ATTRIB_FREE_START + 1) in vec4 Frag_Color;
#endif

layout(location = 0) out vec4 Out_Color;

vec3 DecodeTexture(vec3 rgb)
{
    // White atlas texels stay white in linear space. Alpha carries glyph coverage.
    if (lineariseTexture && rgb != vec3(1.f))
    {
        return ToLinearAccurate(rgb);
    }
    return rgb;
}

void main()
{
#if defined(IMGUI_OPAQUE_PREVIEW)
    // NodePreviewWindow submits an untinted 2D image with the final UV orientation.
    Out_Color = vec4(DecodeTexture(textureLod(Texture, Frag_UV, 0.f).rgb), 1.f);
#else
    // ImGui colours are sRGB authored. Do all maths in linear space.
    Out_Color = vec4(ToLinearAccurate(Frag_Color.rgb), Frag_Color.a);
    vec2 uv = Frag_UV.st;
    if (flip != 0u) {
        uv.t = 1.f - uv.t;
    }

    const vec2 zPlanes = dvd_ZPlanes * depthRange;
    
    vec4 texColor = vec4(0.f, 0.f, 0.f, 1.f);
    if (textureType == 0u) {
        texColor = textureLod(Texture, uv, mip * 1.f);
    } else {
        texColor = textureLod(Texture2, vec3(uv, float(layer)), mip * 1.f);
    }

    if (depthTexture != 0u) {
        texColor.rgb = vec3((ToLinearDepth(texColor.r, zPlanes) / zPlanes.y) * toggleChannel[0]);
    } else {
        if (rebuildNormalZ) {
            texColor.b = 0.5f * decodeNormalMap(texColor.rg).z + 0.5f;
        }
        texColor.rgb = DecodeTexture(texColor.rgb);
        Out_Color.rgb *= toggleChannel.rgb;
        if (toggleChannel.w == 0)
        {
            Out_Color.a = 1.f;
            texColor.a = 1.f;
        }
    }

    Out_Color *= texColor;
#endif
    // Screen doesn't encode on write: do it here
    if ( convertToSRGB )
    {
        Out_Color.rgb = ToSRGBAccurate( Out_Color.rgb );
    }
}
