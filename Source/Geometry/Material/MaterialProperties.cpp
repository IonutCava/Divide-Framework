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
        s_averages.emplace(key, result);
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
    if (overrides()._alphaTested != state)
    {
        overrides()._alphaTested = state;
        _needsNewShader = true;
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

void Material::Properties::baseColour(const FColour4& colour) noexcept
{
    _baseColour = colour;
    _transparencyUpdated = true;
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
    }
}

void Material::Properties::saveToXML(const std::string& entryName, boost::property_tree::ptree& pt) const
{
    pt.put(entryName + ".shadingMode", TypeUtil::ShadingModeToString(shadingMode()));
    pt.put(entryName + ".skinningMode", TypeUtil::SkinningModeToString(skinningMode()));

    pt.put(entryName + ".colour.<xmlattr>.r", baseColour().r);
    pt.put(entryName + ".colour.<xmlattr>.g", baseColour().g);
    pt.put(entryName + ".colour.<xmlattr>.b", baseColour().b);
    pt.put(entryName + ".colour.<xmlattr>.a", baseColour().a);

    pt.put(entryName + ".emissive.<xmlattr>.r", emissive().r);
    pt.put(entryName + ".emissive.<xmlattr>.g", emissive().g);
    pt.put(entryName + ".emissive.<xmlattr>.b", emissive().b);

    pt.put(entryName + ".ambient.<xmlattr>.r", ambient().r);
    pt.put(entryName + ".ambient.<xmlattr>.g", ambient().g);
    pt.put(entryName + ".ambient.<xmlattr>.b", ambient().b);

    pt.put(entryName + ".specular.<xmlattr>.r", specular().r);
    pt.put(entryName + ".specular.<xmlattr>.g", specular().g);
    pt.put(entryName + ".specular.<xmlattr>.b", specular().b);

    pt.put(entryName + ".specular_factor", specGloss().x);
    pt.put(entryName + ".glossiness_factor", specGloss().y);

    pt.put(entryName + ".metallic", metallic());

    pt.put(entryName + ".roughness", roughness());

    pt.put(entryName + ".doubleSided", doubleSided());

    pt.put(entryName + ".receivesShadows", receivesShadows());

    pt.put(entryName + ".ignoreTexDiffuseAlpha", overrides().ignoreTexDiffuseAlpha());

    pt.put(entryName + ".bumpMethod", TypeUtil::BumpMethodToString(bumpMethod()));

    pt.put(entryName + ".parallaxFactor", parallaxFactor());

    pt.put(entryName + ".transparencyEnabled", overrides().transparencyEnabled());

    pt.put(entryName + ".useAlphaDiscard", overrides().useAlphaDiscard());

    pt.put(entryName + ".alphaTested", overrides().alphaTested());

    pt.put(entryName + ".specularAntiAliasing", specularAntiAliasing());

    pt.put(entryName + ".reflectiveType", TypeUtil::ReflectorTypeToString(reflectorType()));

    pt.put(entryName + ".refractiveType", TypeUtil::RefractorTypeToString(refractorType()));
}

void Material::Properties::loadFromXML(const std::string& entryName, const boost::property_tree::ptree& pt)
{
    const std::string shadingModeName = pt.get<std::string>(entryName + ".shadingMode", TypeUtil::ShadingModeToString(shadingMode()));
    const bool legacyBlinnPhong = shadingModeName == LegacyMaterial::BLINN_PHONG_NAME;
    shadingMode(legacyBlinnPhong ? ShadingMode::PBR_MR : TypeUtil::StringToShadingMode(shadingModeName));
    skinningMode(TypeUtil::StringToSkinningMode(pt.get<std::string>(entryName + ".skinningMode", TypeUtil::SkinningModeToString(skinningMode()))));

    baseColour(FColour4(pt.get<F32>(entryName + ".colour.<xmlattr>.r", baseColour().r),
                        pt.get<F32>(entryName + ".colour.<xmlattr>.g", baseColour().g),
                        pt.get<F32>(entryName + ".colour.<xmlattr>.b", baseColour().b),
                        pt.get<F32>(entryName + ".colour.<xmlattr>.a", baseColour().a)));

    emissive(FColour3(pt.get<F32>(entryName + ".emissive.<xmlattr>.r", emissive().r),
                      pt.get<F32>(entryName + ".emissive.<xmlattr>.g", emissive().g),
                      pt.get<F32>(entryName + ".emissive.<xmlattr>.b", emissive().b)));
    
    ambient(FColour3(pt.get<F32>(entryName + ".ambient.<xmlattr>.r", ambient().r),
                     pt.get<F32>(entryName + ".ambient.<xmlattr>.g", ambient().g),
                     pt.get<F32>(entryName + ".ambient.<xmlattr>.b", ambient().b)));

    specular(FColour3(pt.get<F32>(entryName + ".specular.<xmlattr>.r", specular().r),
                      pt.get<F32>(entryName + ".specular.<xmlattr>.g", specular().g),
                      pt.get<F32>(entryName + ".specular.<xmlattr>.b", specular().b)));

    specGloss(SpecularGlossiness(pt.get<F32>(entryName + ".specular_factor", specGloss().x),
                                 pt.get<F32>(entryName + ".glossiness_factor", specGloss().y)));

    metallic(pt.get<F32>(entryName + ".metallic", metallic()));

    roughness(pt.get<F32>(entryName + ".roughness", roughness()));

    if (legacyBlinnPhong)
    {
        const F32 exponent = LegacyMaterial::SavedShininessToExponent(pt.get<F32>(entryName + ".specular.<xmlattr>.a", 0.f));
        // Blinn-Phong scaled the highlight by the specular map. Material::loadTextureDataFromXML does not load it.
        const std::string specularMapNode = entryName + ".texture." + TypeUtil::TextureSlotToString(TextureSlot::SPECULAR);
        const std::string specularMapName = pt.get<std::string>(specularMapNode + ".name", "");
        FColour3 specularIntensity = specular();
        if (!specularMapName.empty())
        {
            // The old importer saved a black specular colour whenever a specular map was present; the map carried the intensity
            if (specularIntensity == FColour3{ 0.f })
            {
                specularIntensity.set(1.f);
            }

            const ResourcePath specularMapPath{ pt.get<std::string>(specularMapNode + ".path", "") };
            const LegacySpecularMapAverage mapAverage = AverageLegacySpecularMap(specularMapPath, specularMapName);
            if (mapAverage._readable)
            {
                specularIntensity *= mapAverage._average;
            }
            else
            {
                Console::warnfn(LOCALE_STR("MATERIAL_LEGACY_SPECULAR_MAP_UNREADABLE"), entryName.c_str(), specularMapName.c_str());
            }
        }
        metallic(0.f);
        roughness(LegacyMaterial::Roughness(specularIntensity, exponent));
    }

    doubleSided(pt.get<bool>(entryName + ".doubleSided", doubleSided()));

    receivesShadows(pt.get<bool>(entryName + ".receivesShadows", receivesShadows()));

    ignoreTexDiffuseAlpha(pt.get<bool>(entryName + ".ignoreTexDiffuseAlpha", overrides().ignoreTexDiffuseAlpha()));

    bumpMethod(TypeUtil::StringToBumpMethod(pt.get<std::string>(entryName + ".bumpMethod", TypeUtil::BumpMethodToString(bumpMethod()))));

    parallaxFactor(pt.get<F32>(entryName + ".parallaxFactor", parallaxFactor()));

    toggleTransparency(pt.get<bool>(entryName + ".transparencyEnabled", overrides().transparencyEnabled()));
    
    useAlphaDiscard(pt.get<bool>(entryName + ".useAlphaDiscard", overrides().useAlphaDiscard()));

    alphaTested(pt.get<bool>(entryName + ".alphaTested", overrides().alphaTested()));

    specularAntiAliasing(pt.get<bool>(entryName + ".specularAntiAliasing", specularAntiAliasing()));

    reflectorType(TypeUtil::StringToReflectorType(pt.get<std::string>(entryName + ".reflectiveType", TypeUtil::ReflectorTypeToString(reflectorType()))));

    refractorType(TypeUtil::StringToRefractorType(pt.get<std::string>(entryName + ".refractiveType", TypeUtil::RefractorTypeToString(refractorType()))));

    //Clear this flag when loading from XML as it will conflict with our custom RenderStateBlock when loading it from XML!!
    //doubleSided calls set this flag to true thus invalidating our recently loaded render state.
    cullUpdated(false);

}

} //namespace Divide
