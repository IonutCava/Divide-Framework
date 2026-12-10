

#include "Headers/SamplerDescriptor.h"
#include "Utility/Headers/XMLNode.h"
#include "Platform/Video/Headers/RenderStateBlock.h"

namespace Divide
{
    namespace TypeUtil
    {
        static const char* TextureBorderColourToString(const TextureBorderColour colour) noexcept
        {
            return Names::textureBorderColour[to_base(colour)];
        }

        static TextureBorderColour StringToTextureBorderColour(const string& colour)
        {
            for (U8 i = 0; i < to_U8(TextureBorderColour::COUNT); ++i)
            {
                if (strcmp(colour.c_str(), Names::textureBorderColour[i]) == 0)
                {
                    return static_cast<TextureBorderColour>(i);
                }
            }

            return TextureBorderColour::COUNT;
        }

        static const char* WrapModeToString(const TextureWrap wrapMode) noexcept
        {
            return Names::textureWrap[to_base(wrapMode)];
        }

        static TextureWrap StringToWrapMode(const string& wrapMode)
        {
            for (U8 i = 0; i < to_U8(TextureWrap::COUNT); ++i)
            {
                if (strcmp(wrapMode.c_str(), Names::textureWrap[i]) == 0)
                {
                    return static_cast<TextureWrap>(i);
                }
            }

            return TextureWrap::COUNT;
        }

        static const char* TextureFilterToString(const TextureFilter filter) noexcept
        {
            return Names::textureFilter[to_base(filter)];
        }

        static TextureFilter StringToTextureFilter(const string& filter)
        {
            for (U8 i = 0; i < to_U8(TextureFilter::COUNT); ++i)
            {
                if (strcmp(filter.c_str(), Names::textureFilter[i]) == 0)
                {
                    return static_cast<TextureFilter>(i);
                }
            }

            return TextureFilter::COUNT;
        }

        static const char* TextureMipSamplingToString(TextureMipSampling sampling) noexcept
        {
            return Names::textureMipSampling[to_base(sampling)];
        }

        static TextureMipSampling StringToTextureMipSampling(const string& sampling)
        {
            for (U8 i = 0; i < to_U8(TextureMipSampling::COUNT); ++i)
            {
                if (strcmp(sampling.c_str(), Names::textureMipSampling[i]) == 0)
                {
                    return static_cast<TextureMipSampling>(i);
                }
            }

            return TextureMipSampling::COUNT;
        }
    } //namespace TypeUtil

    namespace XMLParser
    {
        void saveToXML(const SamplerDescriptor& sampler, const XML::Node& node)
        {
            node.ensureChild("Filter").setAttribute("min", TypeUtil::TextureFilterToString(sampler._minFilter));
            node.ensureChild("Filter").setAttribute("mag", TypeUtil::TextureFilterToString(sampler._magFilter));
            node.ensureChild("Filter").setAttribute("sampling", TypeUtil::TextureMipSamplingToString(sampler._mipSampling));
            node.ensureChild("Map").setAttribute("U", TypeUtil::WrapModeToString(sampler._wrapU));
            node.ensureChild("Map").setAttribute("V", TypeUtil::WrapModeToString(sampler._wrapV));
            node.ensureChild("Map").setAttribute("W", TypeUtil::WrapModeToString(sampler._wrapW));
            node.ensureChild("comparisonFunction").setText(TypeUtil::ComparisonFunctionToString(sampler._depthCompareFunc));
            node.ensureChild("anisotropy").setValue(to_U32(sampler._anisotropyLevel));
            node.ensureChild("minLOD").setValue(sampler._lod._min);
            node.ensureChild("maxLOD").setValue(sampler._lod._max);
            node.ensureChild("biasLOD").setValue(sampler._lod._bias);
            node.ensureChild("borderColour").setText(TypeUtil::TextureBorderColourToString(sampler._borderColour));
            node.ensureChild("customBorderColour").setAttribute("r", sampler._customBorderColour.r);
            node.ensureChild("customBorderColour").setAttribute("g", sampler._customBorderColour.g);
            node.ensureChild("customBorderColour").setAttribute("b", sampler._customBorderColour.b);
            node.ensureChild("customBorderColour").setAttribute("a", sampler._customBorderColour.a);
        }

        SamplerDescriptor loadFromXML(const XML::Node& node)
        {
            SamplerDescriptor sampler = {};
            sampler._minFilter = TypeUtil::StringToTextureFilter(string{ node.child("Filter").attribute("min").value_or(TypeUtil::TextureFilterToString(TextureFilter::LINEAR)) });
            sampler._magFilter = TypeUtil::StringToTextureFilter(string{ node.child("Filter").attribute("mag").value_or(TypeUtil::TextureFilterToString(TextureFilter::LINEAR)) });
            sampler._mipSampling = TypeUtil::StringToTextureMipSampling(string{ node.child("Filter").attribute("sampling").value_or(TypeUtil::TextureMipSamplingToString(TextureMipSampling::LINEAR)) });
            sampler._wrapU = TypeUtil::StringToWrapMode(string{ node.child("Map").attribute("U").value_or(TypeUtil::WrapModeToString(TextureWrap::REPEAT)) });
            sampler._wrapV = TypeUtil::StringToWrapMode(string{ node.child("Map").attribute("V").value_or(TypeUtil::WrapModeToString(TextureWrap::REPEAT)) });
            sampler._wrapW = TypeUtil::StringToWrapMode(string{ node.child("Map").attribute("W").value_or(TypeUtil::WrapModeToString(TextureWrap::REPEAT)) });
            sampler._depthCompareFunc = TypeUtil::StringToComparisonFunction(string{ node.child("comparisonFunction").textOr("LEQUAL") }.c_str());
            sampler._anisotropyLevel = node.child("anisotropy").value(U8{ 255u });
            sampler._lod._min = node.child("minLOD").value(-1000.f);
            sampler._lod._max = node.child("maxLOD").value(1000.f);
            sampler._lod._bias = node.child("biasLOD").value(0.f);
            sampler._borderColour = TypeUtil::StringToTextureBorderColour(string{ node.child("borderColour").textOr(TypeUtil::TextureBorderColourToString(TextureBorderColour::OPAQUE_BLACK_F32)) });
            sampler._customBorderColour = UColour4
            {
                node.child("customBorderColour").attribute("r", U8_ZERO),
                node.child("customBorderColour").attribute("g", U8_ZERO),
                node.child("customBorderColour").attribute("b", U8_ZERO),
                node.child("customBorderColour").attribute("a", U8_ONE)
            };

            return sampler;
        }
    } //namespace XMLPareset
} //namespace Divide
