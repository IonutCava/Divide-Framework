// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_SCREEN_SPACE_SHADOW_SETTINGS_H_
#define DVD_SCREEN_SPACE_SHADOW_SETTINGS_H_

namespace Divide
{
    struct Configuration;
    namespace XML
    {
        class Node;
    }

    /// Scene overrides. Unset fields inherit rendering.postFX.screenSpaceShadows.
    struct SceneScreenSpaceShadowSettings
    {
        std::optional<F32> _strength;
        std::optional<F32> _reach;

        bool operator==( const SceneScreenSpaceShadowSettings& ) const = default;
    };

    struct ScreenSpaceShadowParams
    {
        /// Share of the sun's direct light a full shadow removes
        F32 _strength = 0.f;
        /// How far from a surface an occluder can shadow it, in metres
        F32 _reach = 0.f;
        /// Assumed depth of whatever the depth buffer shows, in metres
        F32 _thickness = 0.f;
        /// View distance at which the effect has faded out, in metres
        F32 _fadeDistance = 0.f;
        /// Most depth samples per ray
        U8 _sampleCount = 0u;
        U8 _rayCount = 0u;

        bool operator==( const ScreenSpaceShadowParams& ) const = default;
    };

    namespace ScreenSpaceShadows
    {
        constexpr U8 MIN_SAMPLE_COUNT = 4u;
        constexpr U8 MAX_SAMPLE_COUNT = 64u;
        constexpr U8 MIN_RAY_COUNT = 1u;
        constexpr U8 MAX_RAY_COUNT = 16u;

        [[nodiscard]] ScreenSpaceShadowParams Resolve( const Configuration& config, const SceneScreenSpaceShadowSettings& scene ) noexcept;
        /// False when the march could not darken anything, so that the pass can be skipped
        [[nodiscard]] bool HasEffect( const ScreenSpaceShadowParams& params ) noexcept;

        [[nodiscard]] SceneScreenSpaceShadowSettings LoadSceneScreenSpaceShadowSettings( const XML::Node& sceneTree );
        void SaveSceneScreenSpaceShadowSettings( const XML::Node& sceneTree, const SceneScreenSpaceShadowSettings& settings );
    }
}

#endif // DVD_SCREEN_SPACE_SHADOW_SETTINGS_H_
