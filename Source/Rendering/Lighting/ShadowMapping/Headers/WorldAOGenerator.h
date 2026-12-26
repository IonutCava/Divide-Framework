/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once

#include "Rendering/Lighting/Headers/ShadowPassState.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

namespace Divide
{
    class Camera;
    class GFXDevice;

    namespace GFX
    {
        class CommandBuffer;
        struct MemoryBarrierCommand;
    }

    /// Renders the world AO levels of one player's view: top-down depth maps of the static scene around the camera, kept in
    /// one depth texture array that is separate from the shadow maps.
    class WorldAOGenerator final
    {
      public:
        WorldAOGenerator( GFXDevice& context, PlayerIndex playerPass );
        ~WorldAOGenerator();

        /// Renders at most one stale level and returns what shaders need to read all of them.
        [[nodiscard]] const WorldAOLevelData& generate( const WorldAOCacheKey& key, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

        [[nodiscard]] const RenderTargetHandle& target() const noexcept { return _target; }

      private:
        void renderLevel( U8 level, const WorldAOCacheKey& key, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

      private:
        struct Level
        {
            WorldAOCacheState _cache{};
            bool _pendingCasters = false;
        };

        WorldAOLevelData _levelData{};
        std::array<Level, Config::Lighting::WORLD_AO_LEVEL_COUNT> _levels{};
        RenderTargetHandle _target{};
        GFXDevice& _context;
        Camera* _camera = nullptr;
        // The first refresh renders the level after this one: the coarsest, which covers the whole view.
        U8 _lastRendered = Config::Lighting::WORLD_AO_LEVEL_COUNT - 2u;
    };
} //namespace Divide
