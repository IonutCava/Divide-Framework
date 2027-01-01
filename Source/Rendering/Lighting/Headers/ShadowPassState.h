/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once

#include "../Assets/Shaders/glsl/common/csmShadow.cmn"

#include <algorithm>

namespace Divide
{
    // Clip-space-normalised matrix entries
    constexpr F32 SHADOW_MATRIX_TOLERANCE = 1e-5f;
    // World units
    constexpr F32 SHADOW_POSITION_TOLERANCE = 1e-3f;
    // World units
    constexpr F32 SHADOW_DISTANCE_TOLERANCE = 1e-2f;

    template<size_t N>
    [[nodiscard]] constexpr bool ShadowValuesEqual(const std::array<F32, N>& lhs, const std::array<F32, N>& rhs,
                                                   const F32 tolerance) noexcept
    {
        for (size_t i = 0u; i < N; ++i)
        {
            if (!COMPARE_TOLERANCE(lhs[i], rhs[i], tolerance))
            {
                return false;
            }
        }
        return true;
    }

    template<typename Matrix>
    [[nodiscard]] bool ShadowMatricesEqual(const Matrix& lhs, const Matrix& rhs) noexcept
    {
        if constexpr (requires { lhs.compare(rhs, SHADOW_MATRIX_TOLERANCE); })
        {
            return lhs.compare(rhs, SHADOW_MATRIX_TOLERANCE);
        }
        else
        {
            return ShadowValuesEqual(lhs, rhs, SHADOW_MATRIX_TOLERANCE);
        }
    }

    // Fraction of the general visibility distance the camera may travel before camera-dependent static shadow content
    // (terrain tessellation, vegetation visibility) is rebuilt.
    constexpr F32 SHADOW_RANGE_ANCHOR_VISIBILITY_FRACTION = 0.05f;

    [[nodiscard]] inline F32 QuantiseUpToStep(const F32 value, const F32 step) noexcept
    {
        return step > 0.f ? std::ceil(value / step) * step : value;
    }

    // Per-axis (x, y, z) anchor cell size. X and Z are multiples of the terrain snap grid so anchor cells align with
    // terrain tessellation steps.
    [[nodiscard]] inline std::array<F32, 3> ShadowRangeAnchorStep(const std::array<F32, 2>& terrainSnapXZ,
                                                                  const F32 generalVisibility) noexcept
    {
        const F32 base = std::max(0.f, generalVisibility * SHADOW_RANGE_ANCHOR_VISIBILITY_FRACTION);
        const auto alignToSnap = [base](const F32 snap) noexcept
        {
            return snap > 0.f ? std::max(1.f, std::ceil(base / snap)) * snap : base;
        };
        return { alignToSnap(terrainSnapXZ[0]), base, alignToSnap(terrainSnapXZ[1]) };
    }

    [[nodiscard]] inline std::array<F32, 3> SnapShadowRangeAnchor(const std::array<F32, 3>& eye,
                                                                  const std::array<F32, 3>& step) noexcept
    {
        std::array<F32, 3> anchor = eye;
        for (size_t i = 0u; i < anchor.size(); ++i)
        {
            if (step[i] > 0.f)
            {
                anchor[i] = std::floor(eye[i] / step[i]) * step[i];
            }
        }
        return anchor;
    }

    struct WorldAOCacheKey
    {
        I64 _sceneGUID = -1;
        U64 _revision = 0u;
        std::array<F32, 2> _center{};
        std::array<F32, 2> _height{};
        /// See SceneRenderState::worldAOCeiling
        F32 _ceiling = F32_MAX;
        U32 _renderMask = 0u;
    };

    // Distance from the centre of a world AO level to its edges, in metres.
    [[nodiscard]] constexpr F32 WorldAOLevelExtent(const U8 level) noexcept
    {
        return to_F32(Config::Lighting::WORLD_AO_LEVEL_EXTENTS[level]);
    }

    [[nodiscard]] constexpr F32 WorldAOTexelSize(const U8 level) noexcept
    {
        return 2.f * WorldAOLevelExtent(level) / to_F32(Config::Lighting::WORLD_AO_RESOLUTION);
    }

    // Camera travel along either horizontal axis that moves a level to a new centre.
    // A level always covers at least this far around the camera.
    [[nodiscard]] constexpr F32 WorldAORecenterDistance(const U8 level) noexcept
    {
        return WorldAOLevelExtent(level) * 0.5f;
    }

    // Vertical span a level renders, bottom then top. The margin leaves room for casters outside the static height range, and a
    // ceiling cuts into it. It is at least a metre high, so the projection stays valid.
    [[nodiscard]] constexpr std::array<F32, 2> WorldAOVerticalSpan(const WorldAOCacheKey& key, const F32 margin) noexcept
    {
        const F32 top = std::min(key._ceiling, key._height[1] + margin);
        return { std::min(key._height[0] - margin, top - 1.f), top };
    }

    // Level centres sit on whole texels, so a recentred level rasterises unmoved geometry onto the same texels.
    [[nodiscard]] inline std::array<F32, 2> WorldAOSnapCenter(const std::array<F32, 2>& center, const U8 level) noexcept
    {
        const F32 texel = WorldAOTexelSize(level);
        return { std::round(center[0] / texel) * texel, std::round(center[1] / texel) * texel };
    }

    struct WorldAOCacheState
    {
        [[nodiscard]] bool needsRefresh(const WorldAOCacheKey& key, const bool pendingCasters, const F32 recenterDistance) const noexcept
        {
            return !_valid || pendingCasters || key._sceneGUID != _key._sceneGUID ||
                   key._revision != _key._revision || !ShadowValuesEqual(key._height, _key._height, SHADOW_DISTANCE_TOLERANCE) ||
                   key._renderMask != _key._renderMask || key._ceiling != _key._ceiling ||
                   std::abs(key._center[0] - _key._center[0]) >= recenterDistance ||
                   std::abs(key._center[1] - _key._center[1]) >= recenterDistance;
        }

        void invalidate() noexcept
        {
            _valid = false;
        }

        WorldAOCacheKey _key{};
        bool _valid = false;
    };

    using WorldAOStaleLevels = std::array<bool, Config::Lighting::WORLD_AO_LEVEL_COUNT>;

    // At most one level renders per frame, which bounds the cost of a refresh. Stale levels take turns, starting after
    // the level rendered last, so a scene that changes every frame cannot starve one of them.
    // Returns WORLD_AO_LEVEL_COUNT when no level is stale.
    [[nodiscard]] constexpr U8 WorldAONextLevel(const WorldAOStaleLevels& stale, const U8 lastRendered) noexcept
    {
        for (U8 i = 1u; i <= Config::Lighting::WORLD_AO_LEVEL_COUNT; ++i)
        {
            const U8 level = to_U8((lastRendered + i) % Config::Lighting::WORLD_AO_LEVEL_COUNT);
            if (stale[level])
            {
                return level;
            }
        }
        return Config::Lighting::WORLD_AO_LEVEL_COUNT;
    }

    // What shaders need to read each level. A level with a zero texel size has not rendered yet and must be skipped.
    struct WorldAOLevelData
    {
        std::array<mat4<F32>, Config::Lighting::WORLD_AO_LEVEL_COUNT> _viewProjection{};
        // x = texel size in metres, y = depth range per metre of height, zw unused
        std::array<float4, Config::Lighting::WORLD_AO_LEVEL_COUNT> _details{};
    };

    template<typename LevelArray>
    [[nodiscard]] inline U8 WorldAOPrepareRefresh(LevelArray& levels, WorldAOLevelData& levelData,
                                                  const WorldAOCacheKey& key, const U8 lastRendered) noexcept
    {
        WorldAOStaleLevels stale{};
        for (U8 level = 0u; level < Config::Lighting::WORLD_AO_LEVEL_COUNT; ++level)
        {
            WorldAOCacheState& cache = levels[level]._cache;
            stale[level] = cache.needsRefresh(key, levels[level]._pendingCasters, WorldAORecenterDistance(level));
            if (cache._valid && cache._key._sceneGUID != key._sceneGUID)
            {
                // A level that still holds another scene stays unused until its turn to render, and its cache is invalidated
                // so returning to the previous scene does not treat the cleared level as up-to-date.
                levelData._details[level].x = 0.f;
                cache.invalidate();
            }
        }
        return WorldAONextLevel(stale, lastRendered);
    }

    [[nodiscard]] constexpr F32 CSMOverlapNearFraction(const F32 cameraNear, const F32 clipRange,
                                                        const F32 previousStart, const F32 previousEnd) noexcept
    {
        DIVIDE_ASSERT(clipRange > 0.f);
        return std::clamp((CSM_BLEND_START(previousStart, previousEnd) - cameraNear) / clipRange, 0.f, 1.f);
    }

    [[nodiscard]] constexpr U32 ShadowLayerMask(const U8 layerCount) noexcept
    {
        DIVIDE_ASSERT(layerCount <= 32u);
        return layerCount == 32u ? ~U32{0u} : (U32{1u} << layerCount) - 1u;
    }

    [[nodiscard]] constexpr bool ShadowLayerSelected(const U32 mask, const U8 layer) noexcept
    {
        return layer < 32u && (mask & (U32{1u} << layer)) != 0u;
    }

    [[nodiscard]] constexpr U32 ShadowLayerUpdateMask(const U8 layerCount, const U32 dirtyLayers,
                                                      const bool cacheValid, const bool fullInvalidation) noexcept
    {
        const U32 allLayers = ShadowLayerMask(layerCount);
        return !cacheValid || fullInvalidation ? allLayers : dirtyLayers & allLayers;
    }

    struct ShadowRefreshPlan
    {
        U32 _staticMask  = 0u;
        U32 _dynamicMask = 0u;
        U32 _viewMask    = 0u; ///< Layers to redraw only if the view they are drawn from has changed since they were last drawn
        PlayerIndex _player = 0u; ///< Whose view the cascades are fitted to

        [[nodiscard]] constexpr U32 updateMask() const noexcept
        {
            return _staticMask | _dynamicMask;
        }

        [[nodiscard]] constexpr U32 candidateMask() const noexcept
        {
            return updateMask() | _viewMask;
        }
    };

    struct ShadowStaticCacheKey
    {
        I64 _owner = -1;
        std::array<F32, 16> _viewProjection{};
        U64 _coverageRevision = 0u;
        U32 _renderMask = 0u;
        std::array<U16, 2> _resolution{};
        std::array<F32, 3> _visibilityDistances{};
        std::array<F32, 3> _rangeCameraEye{};
        F32 _minCasterExtent = 0.f; // Size cull threshold of the pass; cascades take it from where they start.
        U8 _samples = 0u;
        U8 _splitCount = 0u; // Spotlights have no cascades.
        U8 _treeShadowMaxCascade = 0u;
        U8 _treeWindMaxCascade = 0u;

        [[nodiscard]] bool operator==(const ShadowStaticCacheKey& other) const noexcept
        {
            return _owner == other._owner && _coverageRevision == other._coverageRevision &&
                   _renderMask == other._renderMask && _resolution == other._resolution &&
                   _samples == other._samples && _splitCount == other._splitCount &&
                   _treeShadowMaxCascade == other._treeShadowMaxCascade &&
                   _minCasterExtent == other._minCasterExtent &&
                   _treeWindMaxCascade == other._treeWindMaxCascade &&
                   matchesProjection(other) &&
                   ShadowValuesEqual(_visibilityDistances, other._visibilityDistances, SHADOW_DISTANCE_TOLERANCE) &&
                   ShadowValuesEqual(_rangeCameraEye, other._rangeCameraEye, SHADOW_POSITION_TOLERANCE);
        }

      private:
        [[nodiscard]] bool matchesProjection(const ShadowStaticCacheKey& other) const noexcept
        {
            // Distant cascades can move many texels within an absolute matrix tolerance.
            // Stabilise their coverage before rendering so a hit preserves the entire depth and texel grid.
            return _splitCount > 0u ? _viewProjection == other._viewProjection
                                    : ShadowValuesEqual(_viewProjection, other._viewProjection, SHADOW_MATRIX_TOLERANCE);
        }
    };

    enum class ShadowStaticCacheAction : U8
    {
        REUSE,  // Restore the cached static base and draw the dynamic casters over it.
        BUILD,  // Redraw the static base into the cache, then continue as for REUSE.
        BYPASS  // Draw every caster straight to the shadow map and leave the cache as it is.
    };

    struct ShadowStaticCacheState
    {
        [[nodiscard]] bool needsRefresh(const ShadowStaticCacheKey& key, const bool staticDirty) const noexcept
        {
            return !_valid || staticDirty || _key != key;
        }

        /// A static base is cached only once it is asked for twice in a row with nothing invalidating it in between.
        /// A base that changes on every refresh (a camera cut, casters animated every frame) would pay for the cache
        /// write and the restore without ever being reused.
        /// allowBuild lets the caller spread the cache writes of several layers over consecutive refreshes.
        [[nodiscard]] ShadowStaticCacheAction plan( const ShadowStaticCacheKey& key, const bool staticDirty, const bool allowBuild ) noexcept
        {
            const bool repeated = _hasRequested && _requested == key;
            _requested    = key;
            _hasRequested = true;
            if ( !needsRefresh( key, staticDirty ) )
            {
                return ShadowStaticCacheAction::REUSE;
            }
            const bool build = !staticDirty && repeated && allowBuild;
            // A bypass leaves the cached base untouched, so it stays good for the view it was built from unless
            // a static caster changed. A build rewrites it and complete() says when it is whole.
            if ( staticDirty || build )
            {
                _valid = false;
            }
            return build ? ShadowStaticCacheAction::BUILD : ShadowStaticCacheAction::BYPASS;
        }

        void complete(const ShadowStaticCacheKey& key, const bool pendingCasters) noexcept
        {
            _key = key;
            _valid = !pendingCasters;
        }

        ShadowStaticCacheKey _key{};
        ShadowStaticCacheKey _requested{};
        bool                 _valid        = false;
        bool                 _hasRequested = false;
    };

    /// pendingCascades are the layers with a caster still waiting for its shader. dynamicLayers are the layers whose
    /// dynamic casters changed. viewDirty asks about every layer and forces none.
    [[nodiscard]] constexpr ShadowRefreshPlan BuildShadowRefreshPlan( const U8 layerCount,
                                                                      const U32 dirtyLayers,
                                                                      const bool cacheValid,
                                                                      const bool staticDirty,
                                                                      const bool dynamicDirty,
                                                                      const U32 pendingCascades = 0u,
                                                                      const U32 dynamicLayers = 0u,
                                                                      const bool viewDirty = false,
                                                                      const PlayerIndex player = 0u ) noexcept
    {
        const U32 staticMask = ShadowLayerUpdateMask( layerCount, dirtyLayers, cacheValid, staticDirty );
        // A rebuilt static base must have dynamic casters composited again too.
        // An incomplete static layer already invalidated its own base. A pending dynamic caster can reuse it.
        const U32 dynamicMask = ShadowLayerUpdateMask( layerCount, dirtyLayers | pendingCascades | dynamicLayers, cacheValid, dynamicDirty );
        return { staticMask, staticMask | dynamicMask, viewDirty ? ShadowLayerMask( layerCount ) : 0u, player };
    }

    /// Bit i is set when flags[i] is.
    template<size_t N>
    [[nodiscard]] constexpr U32 ShadowLayerFlagMask( const std::array<bool, N>& flags ) noexcept
    {
        static_assert( N <= 32u );
        U32 mask = 0u;
        for ( size_t i = 0u; i < N; ++i )
        {
            if ( flags[i] )
            {
                mask |= 1u << i;
            }
        }
        return mask;
    }

    /// What a shadow refresh learned from its passes. Pass recording may finish after render() returns, so the light
    /// pool owns these flags until the batch joins.
    struct ShadowRefreshFeedback
    {
        [[nodiscard]] U32 pendingCascadeMask() const noexcept
        {
            return ShadowLayerFlagMask( _pendingCascades );
        }

        [[nodiscard]] U32 dynamicCascadeMask() const noexcept
        {
            return ShadowLayerFlagMask( _dynamicCascades );
        }

        std::array<bool, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> _pendingCascades{}; ///< Skipped a caster still waiting for its shader
        std::array<bool, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> _dynamicCascades{}; ///< Drew at least one dynamic caster in this refresh
        bool _hasPendingCasters = false; ///< A light without cascades skipped a caster still waiting for its shader
    };

    /// The layers to redraw when dynamic casters move. reached are the layers the casters overlap. Any layer that holds
    /// a dynamic caster's shadow may hold an old one of theirs, so it is redrawn as well.
    [[nodiscard]] constexpr U32 ShadowLayersForMovedCasters( const U32 reached, const U32 holdingDynamic ) noexcept
    {
        return reached | holdingDynamic;
    }

    /// The layers that hold a dynamic caster's shadow after a refresh. A redrawn layer reports what it drew. The others
    /// keep what they held.
    [[nodiscard]] constexpr U32 ShadowDynamicLayersAfterRefresh( const U32 holdingDynamic, const U32 redrawn, const U32 drewDynamic ) noexcept
    {
        return ( holdingDynamic & ~redrawn ) | ( drewDynamic & redrawn );
    }

    /// Which Config::Lighting::CSM_CASTER_SIZE_BANDS keep a caster out of their cascades if it is too small
    enum class CasterSizeCull : U8
    {
        ALL_BANDS,
        UNMARKED_BANDS, ///< SceneGraphNode::Flags::SHADOW_AT_ANY_SIZE: only bands that do not draw marked casters
        NONE            ///< SceneGraphNode::Flags::VISIBILITY_LOCKED
    };

    /// Whether a moved caster can change a cascade's shadow map. shadowMatrix maps world positions to the map's [0, 1]
    /// coordinates. Only the footprint across the light is tested: a caster anywhere along the light can reach the map.
    [[nodiscard]] inline bool CSMCasterReachesCascade( const mat4<F32>& shadowMatrix, const float3& centre, const F32 radius, const F32 minCasterExtent ) noexcept
    {
        // The size cull compares the largest box extent, which never exceeds the diameter of the bounding sphere.
        if ( 2.f * radius < minCasterExtent )
        {
            return false;
        }
        const float4 origin = shadowMatrix * float4{ centre.x, centre.y, centre.z, 1.f };
        const float4 axisX  = shadowMatrix * float4{ 1.f, 0.f, 0.f, 0.f };
        const float4 axisY  = shadowMatrix * float4{ 0.f, 1.f, 0.f, 0.f };
        const float4 axisZ  = shadowMatrix * float4{ 0.f, 0.f, 1.f, 0.f };
        const F32    reachX = radius * std::sqrt( axisX.x * axisX.x + axisY.x * axisY.x + axisZ.x * axisZ.x );
        const F32    reachY = radius * std::sqrt( axisX.y * axisX.y + axisY.y * axisY.y + axisZ.y * axisZ.y );
        return origin.x + reachX >= 0.f && origin.x - reachX <= 1.f &&
               origin.y + reachY >= 0.f && origin.y - reachY <= 1.f;
    }

    [[nodiscard]] constexpr F32 ShadowBlurTexelScale(const U8 firstLayer) noexcept
    {
        DIVIDE_ASSERT(firstLayer < 32u);
        return 1.f / static_cast<F32>(U32{1u} << firstLayer);
    }

    template<typename Callback>
    void ForEachShadowLayerRange(const U32 mask, const U8 layerCount, Callback&& callback)
    {
        DIVIDE_ASSERT(layerCount <= 32u);
        for (U8 layer = 0u; layer < layerCount;)
        {
            if (!ShadowLayerSelected(mask, layer))
            {
                ++layer;
                continue;
            }
            const U8 first = layer++;
            while (layer < layerCount && ShadowLayerSelected(mask, layer))
            {
                ++layer;
            }
            callback(first, static_cast<U8>(layer - first));
        }
    }

    [[nodiscard]] constexpr size_t ShadowReservationCount(const size_t contentCount,
                                                           const size_t maxCascades,
                                                           const bool directional) noexcept
    {
        if (contentCount == 0u || (directional && contentCount > maxCascades))
        {
            return 0u;
        }
        return directional ? maxCascades : contentCount;
    }

    /// Cascades each directional light uses for a configured split count. The shadow maps reserve exactly this many layers
    /// per light at start-up, and lights take the same count when they are created, which can happen first.
    [[nodiscard]] constexpr U8 CSMCascadeCount( const U8 splitCount, const U8 maxCascades ) noexcept
    {
        return std::clamp( splitCount, U8{ 1u }, maxCascades );
    }

    /// The size of a shadow map whose setting may hold any value: a power of two that every device supports
    [[nodiscard]] constexpr U16 ShadowMapResolution( const U32 configured ) noexcept
    {
        return static_cast<U16>( nextPOW2( std::clamp( configured,
                                                       Config::Lighting::MIN_SHADOW_MAP_RESOLUTION,
                                                       Config::Lighting::MAX_SHADOW_MAP_RESOLUTION ) ) );
    }

    /// How the cascaded shadow maps are split between the directional lights and local players (decision 0053).
    struct CSMSlotLayout
    {
        U16 _resolution = 0u;
        U8 _slotCount = 0u;
        U8 _cascadesPerSlot = 0u;

        [[nodiscard]] constexpr U16 layerCount() const noexcept
        {
            return static_cast<U16>( _slotCount * _cascadesPerSlot );
        }

        [[nodiscard]] constexpr bool operator==( const CSMSlotLayout& ) const noexcept = default;
    };

    /// Slots start at minSlots and double until every light and player pair has one. Each doubling halves the cascade
    /// resolution, down to minResolution, so the maps never grow past the minSlots layout until the floor is reached.
    [[nodiscard]] constexpr CSMSlotLayout ComputeCSMSlotLayout( const U8 directionalLights,
                                                                const U8 localPlayers,
                                                                const U8 cascadesPerSlot,
                                                                const U16 configuredResolution,
                                                                const U8 minSlots,
                                                                const U16 minResolution ) noexcept
    {
        const U32 pairs = U32{ std::max( directionalLights, U8{ 1u } ) } * std::max( localPlayers, U8{ 1u } );
        const U32 floor = std::min( configuredResolution, minResolution );
        U32 slots = std::max( minSlots, U8{ 1u } );
        U32 resolution = configuredResolution;
        while ( slots < pairs )
        {
            slots *= 2u;
            resolution = std::max( resolution / 2u, floor );
        }
        return { static_cast<U16>( resolution ), static_cast<U8>( slots ), cascadesPerSlot };
    }

    /// Owner of a slot's shadow layers: one light seen by one local player. Other light types use view 0.
    [[nodiscard]] constexpr I64 ShadowLayerOwner( const I64 lightGUID, const U8 view, const U8 viewCount ) noexcept
    {
        return lightGUID * viewCount + view;
    }

    template<typename Bounds>
    [[nodiscard]] bool ShadowVolumeAffectsLight(const bool directional, const Bounds& volume,
                                                 const Bounds& lightBounds) noexcept
    {
        return directional || volume.collision(lightBounds);
    }

    template<typename Queue, typename Bounds>
    void AppendShadowVolumeChange(Queue& pending, const Bounds& previous, const bool previousStatic,
                                  const Bounds& current, const bool currentStatic, const CasterSizeCull sizeCull)
    {
        pending.push_back({ previous, previousStatic, sizeCull });
        pending.push_back({ current, currentStatic, sizeCull });
    }

    template<typename Layers, typename Owner>
    [[nodiscard]] bool TryReuseShadowLayers(Layers& layers, const Owner owner,
                                             const size_t offset, const size_t count,
                                             const size_t contentCount) noexcept
    {
        if (count == 0u || contentCount == 0u || offset > layers.size() || count > layers.size() - offset)
        {
            return false;
        }
        for (size_t i = offset; i < offset + count; ++i)
        {
            if (layers[i]._lightGUID != owner || layers[i]._contentLayers != contentCount)
            {
                return false;
            }
        }
        for (size_t i = offset; i < offset + count; ++i)
        {
            layers[i]._lifetime = 0u;
        }
        return true;
    }

    template<typename Layers, typename Owner, typename Lifetime>
    void ReleaseShadowLayers(Layers& layers, const Owner owner, const Lifetime expired) noexcept
    {
        for (auto& layer : layers)
        {
            if (layer._lightGUID == owner)
            {
                layer._lifetime = expired;
                layer._lightGUID = -1;
                layer._contentLayers = 0u;
            }
        }
    }

    /// Releases what a light holds for `firstView` and every later one
    template<typename Layers, typename Lifetime>
    void ReleaseShadowViews( Layers& layers, const I64 lightGUID, const U8 firstView, const U8 viewCount, const Lifetime expired ) noexcept
    {
        for ( U8 view = firstView; view < viewCount; ++view )
        {
            ReleaseShadowLayers( layers, ShadowLayerOwner( lightGUID, view, Config::MAX_LOCAL_PLAYER_COUNT ), expired );
        }
    }

    template<typename Layers, typename Lifetime>
    [[nodiscard]] size_t FindAvailableShadowLayers(const Layers& layers, const size_t count,
                                                    const Lifetime expired) noexcept
    {
        if (count == 0u || count > layers.size())
        {
            return layers.size();
        }
        for (size_t offset = 0u; offset <= layers.size() - count; ++offset)
        {
            bool available = true;
            for (size_t i = offset; i < offset + count; ++i)
            {
                if (layers[i]._lifetime < expired)
                {
                    available = false;
                    break;
                }
            }
            if (available)
            {
                return offset;
            }
        }
        return layers.size();
    }

    template<size_t TypeCount>
    class ShadowPassSlots
    {
      public:
        explicit ShadowPassSlots(const U32 totalLimit) noexcept
            : _totalLimit(totalLimit)
        {
        }

        [[nodiscard]] bool hasCapacity(const size_t type, const U32 typeLimit) const noexcept
        {
            DIVIDE_ASSERT(type < TypeCount);
            return _total < _totalLimit && _perType[type] < typeLimit;
        }

        [[nodiscard]] I32 reserve(const size_t type, const U32 typeLimit) noexcept
        {
            if (!hasCapacity(type, typeLimit))
            {
                return -1;
            }

            ++_total;
            return to_I32(_perType[type]++);
        }

      private:
        std::array<U32, TypeCount> _perType{};
        U32 _total = 0u;
        U32 _totalLimit;
    };

    class ShadowMovementBatch
    {
      public:
        struct Snapshot
        {
            size_t _count;
            bool _invalidateAll;
        };

        [[nodiscard]] Snapshot begin(const size_t pendingCount) noexcept
        {
            if (!_active)
            {
                _count = pendingCount;
                _active = true;
            }
            return { _count, _invalidateAll };
        }

        [[nodiscard]] size_t finish(const size_t pendingCount) noexcept
        {
            size_t consumed = 0u;
            if (_active)
            {
                DIVIDE_ASSERT(_count <= pendingCount);
                consumed = _count;
                _invalidateAll = false;
            }
            else if (pendingCount > 0u)
            {
                consumed = pendingCount;
                _invalidateAll = true;
            }
            _count = 0u;
            _active = false;
            return consumed;
        }

      private:
        size_t _count = 0u;
        bool _active = false;
        bool _invalidateAll = false;
    };

    /// Shadow casters that moved on the latest simulation tick. Rendered poses interpolate between the last two
    /// ticks, so these casters are drawn at a new pose on every frame until the next tick, and once more at the pose
    /// that tick settles them at.
    template<typename Storage>
    class InterpolatingShadowCasters
    {
      public:
        using Volume = typename Storage::value_type;

        void simulationTick() noexcept
        {
            _moved.clear();
        }

        void casterMoved(const Volume& volume)
        {
            _moved.push_back(volume);
        }

        /// Called once per frame, after the frame consumed its pending movement, so the next frame redraws these
        /// casters at their next interpolated pose.
        template<typename Pending>
        void requeue(Pending& pending) const
        {
            pending.insert(pending.end(), _moved.begin(), _moved.end());
        }

        [[nodiscard]] size_t size() const noexcept
        {
            return _moved.size();
        }

      private:
        Storage _moved;
    };

    /// End of frame: drop the movement the shadow passes consumed, then queue the interpolating casters for the next frame.
    template<typename Pending, typename Storage>
    void FinishShadowMovementFrame(ShadowMovementBatch& batch, Pending& pending, const InterpolatingShadowCasters<Storage>& interpolating)
    {
        const size_t consumed = batch.finish(pending.size());
        if (consumed > 0u)
        {
            pending.erase(pending.begin(), pending.begin() + consumed);
        }
        interpolating.requeue(pending);
    }

    template<typename Matrix>
    class ShadowCameraState
    {
      public:
        [[nodiscard]] bool update(const Matrix& view, const Matrix& projection,
                                  const F32 nearPlane, const F32 farPlane) noexcept
        {
            const bool changed = !_valid ||
                                 !COMPARE_TOLERANCE(_nearPlane, nearPlane, SHADOW_DISTANCE_TOLERANCE) ||
                                 !COMPARE_TOLERANCE(_farPlane, farPlane, SHADOW_DISTANCE_TOLERANCE) ||
                                 !ShadowMatricesEqual(_view, view) || !ShadowMatricesEqual(_projection, projection);
            if (changed)
            {
                _view = view;
                _projection = projection;
                _nearPlane = nearPlane;
                _farPlane = farPlane;
                _valid = true;
            }
            return changed;
        }

      private:
        Matrix _view{};
        Matrix _projection{};
        F32 _nearPlane = 0.f;
        F32 _farPlane = 0.f;
        bool _valid = false;
    };

    class ShadowRangeState
    {
      public:
        [[nodiscard]] bool update(const F32 range) noexcept
        {
            if (!_valid || !COMPARE_TOLERANCE(_range, range, SHADOW_DISTANCE_TOLERANCE))
            {
                _range = range;
                _valid = true;
                return true;
            }
            return false;
        }

      private:
        F32 _range = 0.f;
        bool _valid = false;
    };

    template<std::size_t SplitCount>
    class ShadowDirectionalSettingsState
    {
      public:
        [[nodiscard]] bool update(const F32 nearClipOffset, const std::array<bool, SplitCount>& sceneFit, const bool softSource) noexcept
        {
            const bool changed = !_valid || !COMPARE_TOLERANCE(_nearClipOffset, nearClipOffset, SHADOW_DISTANCE_TOLERANCE) ||
                                 _sceneFit != sceneFit || _softSource != softSource;
            if (changed)
            {
                _nearClipOffset = nearClipOffset;
                _sceneFit = sceneFit;
                _softSource = softSource;
                _valid = true;
            }
            return changed;
        }

      private:
        std::array<bool, SplitCount> _sceneFit{};
        F32 _nearClipOffset = 0.f;
        bool _softSource = false; // The blur stores different caster depths for soft shadows
        bool _valid = false;
    };
}
