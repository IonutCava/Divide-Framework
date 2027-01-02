// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_TONE_MAP_SETTINGS_H_
#define DVD_TONE_MAP_SETTINGS_H_

namespace Divide
{
    struct Configuration;
    namespace XML
    {
        class Node;
    }

    enum class ToneMapFunction : U8
    {
        REINHARD,
        REINHARD_MODIFIED,
        GT,
        ACES,
        UNREAL_ACES,
        AMD_ACES,
        GT_DIFF_PARAMETERS,
        UNCHARTED_2,
        ACES_PER_CHANNEL,
        NONE,
        COUNT
    };

    namespace Names
    {
        inline constexpr const char* toneMapFunctions[] = {
            "REINHARD", "REINHARD_MODIFIED", "GT", "ACES", "UNREAL_ACES", "AMD_ACES", "GT_DIFF_PARAMETERS", "UNCHARTED_2", "ACES_PER_CHANNEL", "NONE"
        };
        static_assert( std::size( toneMapFunctions ) == to_base( ToneMapFunction::COUNT ) );
    }

    /// Colour grading applied by the tone map pass. See Docs/Decisions/0039-colour-grading-stage.md for the order and the
    /// space of each control. The defaults leave the image untouched.
    struct ColourGrading
    {
        /// Display-referred, per channel: raises the blacks, bends the midtones and scales the whites.
        FColour3 _lift{ 0.f };
        FColour3 _gamma{ 1.f };
        FColour3 _gain{ 1.f };
        /// White balance in [-1, 1]. Positive temperature warms the image, positive tint shifts it towards magenta.
        F32 _temperature = 0.f;
        F32 _tint = 0.f;
        /// Exposure offset in stops, applied on top of the manual or adaptive exposure.
        F32 _exposureOffset = 0.f;
        /// Contrast around scene mid-grey.
        F32 _contrast = 1.f;
        F32 _saturation = 1.f;
        /// Saturation change weighted towards colours that are not saturated yet.
        F32 _vibrance = 0.f;

        bool operator==( const ColourGrading& ) const = default;
    };

    struct SceneColourGrading
    {
        std::optional<FColour3> _lift;
        std::optional<FColour3> _gamma;
        std::optional<FColour3> _gain;
        std::optional<F32> _temperature;
        std::optional<F32> _tint;
        std::optional<F32> _exposureOffset;
        std::optional<F32> _contrast;
        std::optional<F32> _saturation;
        std::optional<F32> _vibrance;

        bool operator==( const SceneColourGrading& ) const = default;
    };

    /// What the tone map shader needs to apply a grading.
    struct ColourGradingShaderData
    {
        /// White balance, exposure offset and saturation as rows of one scene-linear matrix.
        float3 _sceneMatrix[3]{ { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f } };
        FColour3 _lift{ 0.f };
        FColour3 _inverseGamma{ 1.f };
        FColour3 _gain{ 1.f };
        F32 _contrast = 1.f;
        F32 _vibrance = 0.f;
        /// False when the controls applied before the curve are at their defaults, so the shader skips them.
        bool _hasSceneGrade = false;
        /// False when lift, gamma and gain are at their defaults, so the shader skips them.
        bool _hasDisplayGrade = false;
    };

    struct SceneToneMapSettings
    {
        SceneColourGrading _grading;
        /// Replaces single grading fields by night. They fade in with the moonlight.
        SceneColourGrading _nightGrading;
        std::optional<F32> _manualExposureFactor;
        std::optional<F32> _minLogLuminance; ///< By day only: by night the global limit keeps the dark dark
        std::optional<ToneMapFunction> _function;
        std::optional<bool> _adaptive;

        bool operator==( const SceneToneMapSettings& ) const = default;
    };

    struct ToneMapParams
    {
        ColourGrading _grading;
        F32 _manualExposureFactor;
        F32 _minLogLuminance; ///< The darkest light adaptive exposure tells apart, as a power of two
        ToneMapFunction _function;
        bool _adaptive;

        bool operator==( const ToneMapParams& ) const = default;
    };

    /// Darkness runs from 0 by day to 1 in full moonlight and picks how much of the scene's night grading applies.
    [[nodiscard]] ToneMapParams ResolveToneMap( const Configuration& config, const SceneToneMapSettings& scene, F32 darkness = 0.f ) noexcept;
    [[nodiscard]] SceneToneMapSettings LoadSceneToneMapSettings( const XML::Node& sceneTree );
    void SaveSceneToneMapSettings( const XML::Node& sceneTree, const SceneToneMapSettings& settings );

    [[nodiscard]] bool IsIdentity( const ColourGrading& grading ) noexcept;
    [[nodiscard]] ColourGradingShaderData ComputeColourGradingShaderData( const ColourGrading& grading ) noexcept;
}

#endif // DVD_TONE_MAP_SETTINGS_H_
