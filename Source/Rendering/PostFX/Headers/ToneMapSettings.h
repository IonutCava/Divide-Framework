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
        NONE,
        COUNT
    };

    namespace Names
    {
        inline constexpr const char* toneMapFunctions[] = {
            "REINHARD", "REINHARD_MODIFIED", "GT", "ACES", "UNREAL_ACES", "AMD_ACES", "GT_DIFF_PARAMETERS", "UNCHARTED_2", "NONE"
        };
        static_assert( std::size( toneMapFunctions ) == to_base( ToneMapFunction::COUNT ) );
    }

    struct SceneToneMapSettings
    {
        std::optional<ToneMapFunction> _function;
        std::optional<F32> _manualExposureFactor;
        std::optional<bool> _adaptive;

        bool operator==( const SceneToneMapSettings& ) const = default;
    };

    struct ToneMapParams
    {
        ToneMapFunction _function;
        F32 _manualExposureFactor;
        bool _adaptive;

        bool operator==( const ToneMapParams& ) const = default;
    };

    [[nodiscard]] ToneMapParams ResolveToneMap( const Configuration& config, const SceneToneMapSettings& scene ) noexcept;
    [[nodiscard]] SceneToneMapSettings LoadSceneToneMapSettings( const XML::Node& sceneTree );
    void SaveSceneToneMapSettings( const XML::Node& sceneTree, const SceneToneMapSettings& settings );
}

#endif // DVD_TONE_MAP_SETTINGS_H_
