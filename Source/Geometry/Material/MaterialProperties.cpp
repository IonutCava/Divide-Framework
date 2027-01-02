// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/Material.h"
#include "Headers/LegacyMaterialConversion.h"

#include "Utility/Headers/ImageTools.h"
#include "Utility/Headers/Localization.h"

namespace Divide {

namespace
{
    struct LegacySpecularMapAverage
    {
        FColour3 _average{ 1.f };
        bool _readable = false;
    };

    /// Many saved materials share a specular map (WarScene's Sponza nodes reuse a handful), so decode each once.
    [[nodiscard]] LegacySpecularMapAverage AverageLegacySpecularMap(const ResourcePath& path, const std::string_view name)
    {
        static Mutex s_lock;
        static hashMap<U64, LegacySpecularMapAverage> s_averages;

        const U64 key = _ID((path / name).string());
        {
            LockGuard<Mutex> lock(s_lock);
            const auto it = s_averages.find(key);
            if (it != s_averages.cend())
            {
                return it->second;
            }
        }

        LegacySpecularMapAverage result{};
        result._readable = ImageTools::AverageColour(path, name, result._average);
        if (!result._readable)
        {
            result._average.set(1.f);
        }

        LockGuard<Mutex> lock(s_lock);
        const bool firstDecode = s_averages.emplace(key, result).second;
        if (firstDecode && !result._readable)
        {
            Console::warnfn(LOCALE_STR("MATERIAL_LEGACY_SAVED_SPECULAR_MAP_UNREADABLE"), (path / name).string());
        }
        return result;
    }
} //namespace


void Material::Properties::doubleSided(const bool state) noexcept
{
    if (_doubleSided != state)
    {
        _doubleSided = state;
        _cullUpdated = true;
    }
}

void Material::Properties::reflectorType(const ReflectorType state) noexcept
{
    if ( _reflectorType != state)
    {
        _reflectorType = state;
        _needsNewShader = true;
    }
}

void Material::Properties::roughReflections(const bool state) noexcept
{
    if (_roughReflections != state)
    {
        _roughReflections = state;
        _needsNewShader = true;
    }
}

void Material::Properties::refractorType(const RefractorType state) noexcept
{
    if (_refractorType != state)
    {
        _refractorType = state;
        _needsNewShader = true;
    }
}

void Material::Properties::receivesShadows(const bool state) noexcept
{
    if (_receivesShadows != state)
    {
        _receivesShadows = state;
        _needsNewShader = true;
    }
}

void Material::Properties::decalLayerMask(const U8 mask) noexcept
{
    _decalLayerMask = mask;
    _decalLayerMaskSet = true;
}

void Material::Properties::inheritDecalLayerMask() noexcept
{
    _decalLayerMaskSet = false;
    _decalLayerMask = _skinningMode == SkinningMode::COUNT ? Config::Decals::DEFAULT_LAYER_MASK : U8_ZERO;
}

void Material::Properties::isStatic(const bool state) noexcept
{
    if (_isStatic != state)
    {
        _isStatic = state;
        _needsNewShader = true;
    }
}

void Material::Properties::isInstanced(const bool state) noexcept
{
    if (_isInstanced != state)
    {
        _isInstanced = state;
        _needsNewShader = true;
    }
}

void Material::Properties::ignoreTexDiffuseAlpha(const bool state) noexcept
{
    if (overrides()._ignoreTexDiffuseAlpha != state)
    {
        overrides()._ignoreTexDiffuseAlpha = state;
        _transparencyUpdated = true;
        _needsNewShader = true;
    }
}

void Material::Properties::albedoAlphaIsOpacity(const bool state) noexcept
{
    if (_albedoAlphaIsOpacity != state)
    {
        _albedoAlphaIsOpacity = state;
        _transparencyUpdated = true;
        _needsNewShader = true;
    }
}

void Material::Properties::texturesInFragmentStageOnly(const bool state) noexcept
{
    if (_texturesInFragmentStageOnly != state)
    {
        _texturesInFragmentStageOnly = state;
        _needsNewShader = true;
    }
}

void Material::Properties::toggleTransparency(const bool state) noexcept
{
    if (overrides()._transparencyEnabled != state)
    {
        overrides()._transparencyEnabled = state;
        _transparencyUpdated = true;
    }
}

void Material::Properties::useAlphaDiscard(const bool state) noexcept
{
    if (overrides()._useAlphaDiscard != state)
    {
        overrides()._useAlphaDiscard = state;
        _needsNewShader = true;
    }
}

void Material::Properties::alphaTested(const bool state) noexcept
{
    alphaModeFromContent(false);
    // An explicit cutout changes the base-alpha threshold of the translucency source
    if (overrides()._alphaTested != state)
    {
        _transparencyUpdated = true;
    }
    contentAlphaTested(state);
}

void Material::Properties::contentAlphaTested(const bool state) noexcept
{
    if (overrides()._alphaTested != state)
    {
        overrides()._alphaTested = state;
        _needsNewShader = true;
        // Transmission makes a material transparent only when it is not alpha tested
        _transparencyUpdated = true;
    }
}

void Material::Properties::alphaModeFromContent(const bool state) noexcept
{
    if (overrides()._alphaModeFromContent != state)
    {
        overrides()._alphaModeFromContent = state;
        _transparencyUpdated = true;
    }
}

void Material::Properties::parallaxDepthOffset( const bool state ) noexcept
{
    if ( _parallaxDepthOffset != state )
    {
        _parallaxDepthOffset = state;
        _needsNewShader     = true;
    }
}

void Material::Properties::parallaxClipUV( const bool state ) noexcept
{
    if ( _parallaxClipUV != state )
    {
        _parallaxClipUV = state;
        _needsNewShader = true;
    }
}

void Material::Properties::parallaxCurvature( const bool state ) noexcept
{
    if ( _parallaxCurvature != state )
    {
        _parallaxCurvature = state;
        _needsNewShader = true;
    }
}

void Material::Properties::parallaxSelfShadow( const bool state ) noexcept
{
    if ( _parallaxSelfShadow != state )
    {
        _parallaxSelfShadow = state;
        _needsNewShader     = true;
    }
}

void Material::Properties::specularAntiAliasing(const bool state) noexcept
{
    if (_specularAntiAliasing != state)
    {
        _specularAntiAliasing = state;
        _needsNewShader = true;
    }
}

void Material::Properties::multipliesByVertexColour(const bool state) noexcept
{
    if (_multipliesByVertexColour != state)
    {
        _multipliesByVertexColour = state;
        _needsNewShader = true;
        _transparencyUpdated = true;
    }
}

void Material::Properties::dielectricSpecular(const MaterialExtensions::DielectricSpecular& value) noexcept
{
    if (_dielectricSpecular.isDefault() != value.isDefault())
    {
        _needsNewShader = true;
    }
    _dielectricSpecular = value;
    _extensionsUpdated = true;
}

void Material::Properties::baseColour(const FColour4& colour) noexcept
{
    _baseColour = colour;
    _transparencyUpdated = true;
}

void Material::Properties::alphaCutoff( const F32 cutoff ) noexcept
{
    if ( _alphaCutoff != cutoff )
    {
        _alphaCutoff         = cutoff;
        _transparencyUpdated = true;
    }
}

void Material::Properties::transmission(const F32 factor) noexcept
{
    const F32 clamped = CLAMPED_01(factor);
    if (_transmission != clamped)
    {
        _needsNewShader |= (_transmission > 0.f) != (clamped > 0.f);
        _transmission = clamped;
        _transparencyUpdated = true;
        _extensionsUpdated = true;
    }
}

void Material::Properties::bumpMethod(const BumpMethod newBumpMethod) noexcept
{
    if (_bumpMethod != newBumpMethod)
    {
        _bumpMethod = newBumpMethod;
        _needsNewShader = true;
    }
}

void Material::Properties::shadingMode(const ShadingMode mode) noexcept
{
    if (_shadingMode != mode)
    {
        _shadingMode = mode;
        _needsNewShader = true;
    }
}

void Material::Properties::skinningMode(const SkinningMode mode) noexcept
{
    if (_skinningMode != mode)
    {
        _skinningMode = mode;
        _needsNewShader = true;
        // A world-space projection slides across an animated mesh, so skinned materials accept no decals unless asked to
        if (!_decalLayerMaskSet)
        {
            _decalLayerMask = mode == SkinningMode::COUNT ? Config::Decals::DEFAULT_LAYER_MASK : U8_ZERO;
        }
    }
}

void Material::Properties::saveToXML(const XML::Node& node) const
{
    node.ensureChild("shadingMode").setText(TypeUtil::ShadingModeToString(shadingMode()));
    node.ensureChild("skinningMode").setText(TypeUtil::SkinningModeToString(skinningMode()));

    node.ensureChild("colour").setAttribute("r", baseColour().r);
    node.ensureChild("colour").setAttribute("g", baseColour().g);
    node.ensureChild("colour").setAttribute("b", baseColour().b);
    node.ensureChild("colour").setAttribute("a", baseColour().a);

    node.ensureChild("emissive").setAttribute("r", emissive().r);
    node.ensureChild("emissive").setAttribute("g", emissive().g);
    node.ensureChild("emissive").setAttribute("b", emissive().b);

    node.ensureChild("ambient").setAttribute("r", ambient().r);
    node.ensureChild("ambient").setAttribute("g", ambient().g);
    node.ensureChild("ambient").setAttribute("b", ambient().b);

    node.ensureChild("specular").setAttribute("r", specular().r);
    node.ensureChild("specular").setAttribute("g", specular().g);
    node.ensureChild("specular").setAttribute("b", specular().b);

    node.ensureChild("specular_factor").setValue(specGloss().x);
    node.ensureChild("glossiness_factor").setValue(specGloss().y);

    node.ensureChild("metallic").setValue(metallic());

    node.ensureChild("roughness").setValue(roughness());

    node.ensureChild("doubleSided").setValue(doubleSided());

    node.ensureChild("receivesShadows").setValue(receivesShadows());

    // Only an authored mask is saved. An inherited one follows the skinning mode, so writing it would turn the
    // unskinned default into an explicit opt-in when the material is later loaded onto a skinned mesh.
    if (_decalLayerMaskSet)
    {
        node.ensureChild("decalLayerMask").setValue(to_U32(decalLayerMask()));
    }
    else if (const XML::Node staleMask = node.child("decalLayerMask"))
    {
        node.removeChild(staleMask);
    }

    node.ensureChild("ignoreTexDiffuseAlpha").setValue(overrides().ignoreTexDiffuseAlpha());

    node.ensureChild( "albedoAlphaIsOpacity" ).setValue( albedoAlphaIsOpacity() );

    node.ensureChild("bumpMethod").setText(TypeUtil::BumpMethodToString(bumpMethod()));

    node.ensureChild("parallaxFactor").setValue(parallaxFactor());
    node.ensureChild( "parallaxSelfShadow" ).setValue( parallaxSelfShadow() );
    node.ensureChild( "parallaxClipUV" ).setValue( parallaxClipUV() );
    node.ensureChild( "parallaxCurvature" ).setValue( parallaxCurvature() );
    node.ensureChild( "parallaxDepthOffset" ).setValue( parallaxDepthOffset() );

    node.ensureChild("normalScale").setValue(normalScale());

    node.ensureChild( "occlusion" ).setValue( occlusion() );

    node.ensureChild("occlusionStrength").setValue(occlusionStrength());

    node.ensureChild("alphaCutoff").setValue(alphaCutoff());

    node.ensureChild("transmission").setValue(transmission());

    node.ensureChild("transparencyEnabled").setValue(overrides().transparencyEnabled());

    node.ensureChild("useAlphaDiscard").setValue(overrides().useAlphaDiscard());

    node.ensureChild("alphaTested").setValue(overrides().alphaTested());

    node.ensureChild("alphaModeFromContent").setValue(overrides().alphaModeFromContent());

    node.ensureChild("specularAntiAliasing").setValue(specularAntiAliasing());

    node.ensureChild("reflectiveType").setText(TypeUtil::ReflectorTypeToString(reflectorType()));
    node.ensureChild("roughReflections").setValue(roughReflections());

    XML::Node dielectricSpecularNode = node.ensureChild("dielectricSpecular");
    dielectricSpecularNode.setAttribute("r", dielectricSpecular()._colour.r);
    dielectricSpecularNode.setAttribute("g", dielectricSpecular()._colour.g);
    dielectricSpecularNode.setAttribute("b", dielectricSpecular()._colour.b);
    dielectricSpecularNode.setAttribute("factor", dielectricSpecular()._factor);
    dielectricSpecularNode.setAttribute("ior", dielectricSpecular()._ior);

    node.ensureChild("refractiveType").setText(TypeUtil::RefractorTypeToString(refractorType()));
}

void Material::Properties::loadFromXML(const XML::Node& node)
{
    const std::string_view shadingModeName = node.child("shadingMode").textOr(TypeUtil::ShadingModeToString(shadingMode()));
    const bool legacyBlinnPhong = shadingModeName == LegacyMaterial::BLINN_PHONG_NAME;
    shadingMode(legacyBlinnPhong ? ShadingMode::PBR_MR : TypeUtil::StringToShadingMode(shadingModeName));
    skinningMode(TypeUtil::StringToSkinningMode(node.child("skinningMode").textOr(TypeUtil::SkinningModeToString(skinningMode()))));

    baseColour(FColour4(node.child("colour").attribute<F32>("r", baseColour().r),
                        node.child("colour").attribute<F32>("g", baseColour().g),
                        node.child("colour").attribute<F32>("b", baseColour().b),
                        node.child("colour").attribute<F32>("a", baseColour().a)));

    emissive(FColour3(node.child("emissive").attribute<F32>("r", emissive().r),
                      node.child("emissive").attribute<F32>("g", emissive().g),
                      node.child("emissive").attribute<F32>("b", emissive().b)));
    
    ambient(FColour3(node.child("ambient").attribute<F32>("r", ambient().r),
                     node.child("ambient").attribute<F32>("g", ambient().g),
                     node.child("ambient").attribute<F32>("b", ambient().b)));

    specular(FColour3(node.child("specular").attribute<F32>("r", specular().r),
                      node.child("specular").attribute<F32>("g", specular().g),
                      node.child("specular").attribute<F32>("b", specular().b)));

    specGloss(SpecularGlossiness(node.child("specular_factor").value<F32>(specGloss().x),
                                 node.child("glossiness_factor").value<F32>(specGloss().y)));

    metallic(node.child("metallic").value<F32>(metallic()));

    roughness(node.child("roughness").value<F32>(roughness()));

    if (legacyBlinnPhong)
    {
        const F32 exponent = LegacyMaterial::SavedShininessToExponent(node.child("specular").attribute<F32>("a", 0.f));
        // Blinn-Phong scaled the highlight by the specular map. Material::loadTextureDataFromXML does not load it.
        const XML::Node specularMapNode = node.child("texture").child(TypeUtil::TextureSlotToString(TextureSlot::SPECULAR));
        const std::string_view specularMapName = specularMapNode.child("name").text();
        FColour3 specularIntensity = specular();
        if (!specularMapName.empty())
        {
            // The old importer saved a black specular colour whenever a specular map was present; the map carried the intensity
            if (specularIntensity == FColour3{ 0.f })
            {
                specularIntensity.set(1.f);
            }

            const ResourcePath specularMapPath{ specularMapNode.child("path").text() };
            const LegacySpecularMapAverage mapAverage = AverageLegacySpecularMap(specularMapPath, specularMapName);
            specularIntensity *= mapAverage._average;
        }

        // Without a highlight there is nothing to convert. Engine-owned nodes (water, sky) saved their tuned
        // roughness this way, and imported meshes saved the roughness 1 that the conversion would produce anyway.
        const bool hasHighlightData = !specularMapName.empty() || specularIntensity != FColour3{ 0.f };
        if (hasHighlightData || !node.child("roughness"))
        {
            metallic(0.f);
            roughness(LegacyMaterial::Roughness(specularIntensity, exponent));
        }
    }

    doubleSided(node.child("doubleSided").value<bool>(doubleSided()));

    receivesShadows(node.child("receivesShadows").value<bool>(receivesShadows()));

    if (const XML::Node maskNode = node.child("decalLayerMask"))
    {
        decalLayerMask(to_U8(std::min(maskNode.value<U32>(to_U32(decalLayerMask())), U32{ U8_MAX })));
    }

    ignoreTexDiffuseAlpha(node.child("ignoreTexDiffuseAlpha").value<bool>(overrides().ignoreTexDiffuseAlpha()));

    albedoAlphaIsOpacity( node.child( "albedoAlphaIsOpacity" ).value<bool>( albedoAlphaIsOpacity() ) );

    bumpMethod(TypeUtil::StringToBumpMethod(node.child("bumpMethod").textOr(TypeUtil::BumpMethodToString(bumpMethod()))));

    parallaxFactor(node.child("parallaxFactor").value<F32>(parallaxFactor()));
    parallaxSelfShadow( node.child( "parallaxSelfShadow" ).value<bool>( parallaxSelfShadow() ) );
    parallaxClipUV( node.child( "parallaxClipUV" ).value<bool>( parallaxClipUV() ) );
    parallaxCurvature( node.child( "parallaxCurvature" ).value<bool>( parallaxCurvature() ) );
    parallaxDepthOffset( node.child( "parallaxDepthOffset" ).value<bool>( parallaxDepthOffset() ) );

    normalScale(node.child("normalScale").value<F32>(normalScale()));

    occlusion( node.child( "occlusion" ).value<F32>( occlusion() ) );

    occlusionStrength(node.child("occlusionStrength").value<F32>(occlusionStrength()));

    alphaCutoff(node.child("alphaCutoff").value<F32>(alphaCutoff()));

    transmission(node.child("transmission").value<F32>(transmission()));

    toggleTransparency(node.child("transparencyEnabled").value<bool>(overrides().transparencyEnabled()));
    
    useAlphaDiscard(node.child("useAlphaDiscard").value<bool>(overrides().useAlphaDiscard()));

    // Read first: restoring alphaTested ends the content-driven mode, and a file saved before the key existed keeps the importer's choice
    const bool savedAlphaModeFromContent = node.child("alphaModeFromContent").value<bool>(overrides().alphaModeFromContent());
    alphaTested(node.child("alphaTested").value<bool>(overrides().alphaTested()));
    alphaModeFromContent(savedAlphaModeFromContent);

    specularAntiAliasing(node.child("specularAntiAliasing").value(specularAntiAliasing()));

    const XML::Node dielectricSpecularNode = node.child("dielectricSpecular");
    dielectricSpecular(MaterialExtensions::DielectricSpecular
    {
        ._colour = FColour3(dielectricSpecularNode.attribute<F32>("r", dielectricSpecular()._colour.r),
                            dielectricSpecularNode.attribute<F32>("g", dielectricSpecular()._colour.g),
                            dielectricSpecularNode.attribute<F32>("b", dielectricSpecular()._colour.b)),
        ._factor = dielectricSpecularNode.attribute<F32>("factor", dielectricSpecular()._factor),
        ._ior = dielectricSpecularNode.attribute<F32>("ior", dielectricSpecular()._ior)
    });

    reflectorType(TypeUtil::StringToReflectorType(node.child("reflectiveType").textOr(TypeUtil::ReflectorTypeToString(reflectorType()))));
    roughReflections(node.child("roughReflections").value(roughReflections()));

    refractorType(TypeUtil::StringToRefractorType(node.child("refractiveType").textOr(TypeUtil::RefractorTypeToString(refractorType()))));
}

} //namespace Divide
