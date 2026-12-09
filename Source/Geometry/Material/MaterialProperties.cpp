// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/Material.h"

namespace Divide {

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

void Material::Properties::decalLayerMask(const U8 mask) noexcept
{
    _decalLayerMask = mask;
    _decalLayerMaskSet = true;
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
    overrides()._alphaModeFromContent = false;
    contentAlphaTested(state);
}

void Material::Properties::contentAlphaTested(const bool state) noexcept
{
    if (overrides()._alphaTested != state)
    {
        overrides()._alphaTested = state;
        _needsNewShader = true;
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
    }
}

void Material::Properties::dielectricSpecular(const MaterialExtensions::DielectricSpecular& value) noexcept
{
    if (_dielectricSpecular == value)
    {
        return;
    }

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
    pt.put(entryName + ".specular.<xmlattr>.a", shininess());

    pt.put(entryName + ".specular_factor", specGloss().x);
    pt.put(entryName + ".glossiness_factor", specGloss().y);

    pt.put(entryName + ".metallic", metallic());

    pt.put(entryName + ".roughness", roughness());

    pt.put(entryName + ".doubleSided", doubleSided());

    pt.put(entryName + ".receivesShadows", receivesShadows());

    pt.put(entryName + ".decalLayerMask", to_U32(decalLayerMask()));

    pt.put(entryName + ".ignoreTexDiffuseAlpha", overrides().ignoreTexDiffuseAlpha());

    pt.put(entryName + ".bumpMethod", TypeUtil::BumpMethodToString(bumpMethod()));

    pt.put(entryName + ".parallaxFactor", parallaxFactor());

    pt.put(entryName + ".normalScale", normalScale());

    pt.put(entryName + ".occlusionStrength", occlusionStrength());

    pt.put(entryName + ".alphaCutoff", alphaCutoff());

    pt.put(entryName + ".transparencyEnabled", overrides().transparencyEnabled());

    pt.put(entryName + ".useAlphaDiscard", overrides().useAlphaDiscard());

    pt.put(entryName + ".alphaTested", overrides().alphaTested());

    pt.put(entryName + ".alphaModeFromContent", overrides().alphaModeFromContent());

    pt.put(entryName + ".specularAntiAliasing", specularAntiAliasing());

    pt.put(entryName + ".dielectricSpecular.<xmlattr>.r", dielectricSpecular()._colour.r);
    pt.put(entryName + ".dielectricSpecular.<xmlattr>.g", dielectricSpecular()._colour.g);
    pt.put(entryName + ".dielectricSpecular.<xmlattr>.b", dielectricSpecular()._colour.b);
    pt.put(entryName + ".dielectricSpecular.<xmlattr>.factor", dielectricSpecular()._factor);
    pt.put(entryName + ".dielectricSpecular.<xmlattr>.ior", dielectricSpecular()._ior);

    pt.put(entryName + ".reflectiveType", TypeUtil::ReflectorTypeToString(reflectorType()));

    pt.put(entryName + ".refractiveType", TypeUtil::RefractorTypeToString(refractorType()));
}

void Material::Properties::loadFromXML(const std::string& entryName, const boost::property_tree::ptree& pt)
{
    shadingMode(TypeUtil::StringToShadingMode(pt.get<std::string>(entryName + ".shadingMode", TypeUtil::ShadingModeToString(shadingMode()))));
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

    shininess(pt.get<F32>(entryName + ".specular.<xmlattr>.a", shininess()));

    specGloss(SpecularGlossiness(pt.get<F32>(entryName + ".specular_factor", specGloss().x),
                                 pt.get<F32>(entryName + ".glossiness_factor", specGloss().y)));

    metallic(pt.get<F32>(entryName + ".metallic", metallic()));

    roughness(pt.get<F32>(entryName + ".roughness", roughness()));

    doubleSided(pt.get<bool>(entryName + ".doubleSided", doubleSided()));

    receivesShadows(pt.get<bool>(entryName + ".receivesShadows", receivesShadows()));

    if (const auto mask = pt.get_optional<U32>(entryName + ".decalLayerMask"))
    {
        decalLayerMask(to_U8(std::min(*mask, U32{ U8_MAX })));
    }

    ignoreTexDiffuseAlpha(pt.get<bool>(entryName + ".ignoreTexDiffuseAlpha", overrides().ignoreTexDiffuseAlpha()));

    bumpMethod(TypeUtil::StringToBumpMethod(pt.get<std::string>(entryName + ".bumpMethod", TypeUtil::BumpMethodToString(bumpMethod()))));

    parallaxFactor(pt.get<F32>(entryName + ".parallaxFactor", parallaxFactor()));

    normalScale(pt.get<F32>(entryName + ".normalScale", normalScale()));

    occlusionStrength(pt.get<F32>(entryName + ".occlusionStrength", occlusionStrength()));

    alphaCutoff(pt.get<F32>(entryName + ".alphaCutoff", alphaCutoff()));

    toggleTransparency(pt.get<bool>(entryName + ".transparencyEnabled", overrides().transparencyEnabled()));
    
    useAlphaDiscard(pt.get<bool>(entryName + ".useAlphaDiscard", overrides().useAlphaDiscard()));

    // Read first: restoring alphaTested ends the content-driven mode, and a file saved before the key existed keeps the importer's choice
    const bool savedAlphaModeFromContent = pt.get<bool>(entryName + ".alphaModeFromContent", overrides().alphaModeFromContent());
    alphaTested(pt.get<bool>(entryName + ".alphaTested", overrides().alphaTested()));
    alphaModeFromContent(savedAlphaModeFromContent);

    specularAntiAliasing(pt.get<bool>(entryName + ".specularAntiAliasing", specularAntiAliasing()));

    dielectricSpecular(MaterialExtensions::DielectricSpecular
    {
        ._colour = FColour3(pt.get<F32>(entryName + ".dielectricSpecular.<xmlattr>.r", dielectricSpecular()._colour.r),
                            pt.get<F32>(entryName + ".dielectricSpecular.<xmlattr>.g", dielectricSpecular()._colour.g),
                            pt.get<F32>(entryName + ".dielectricSpecular.<xmlattr>.b", dielectricSpecular()._colour.b)),
        ._factor = pt.get<F32>(entryName + ".dielectricSpecular.<xmlattr>.factor", dielectricSpecular()._factor),
        ._ior = pt.get<F32>(entryName + ".dielectricSpecular.<xmlattr>.ior", dielectricSpecular()._ior)
    });

    reflectorType(TypeUtil::StringToReflectorType(pt.get<std::string>(entryName + ".reflectiveType", TypeUtil::ReflectorTypeToString(reflectorType()))));

    refractorType(TypeUtil::StringToRefractorType(pt.get<std::string>(entryName + ".refractiveType", TypeUtil::RefractorTypeToString(refractorType()))));

    //Clear this flag when loading from XML as it will conflict with our custom RenderStateBlock when loading it from XML!!
    //doubleSided calls set this flag to true thus invalidating our recently loaded render state.
    cullUpdated(false);

}

} //namespace Divide
