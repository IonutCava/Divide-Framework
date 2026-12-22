/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_CLOUD_SHADOW_MAP_H_
#define DVD_CLOUD_SHADOW_MAP_H_

#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"

namespace Divide
{

class GFXDevice;
class Pipeline;
class ShaderProgram;

namespace GFX
{
    class CommandBuffer;
}

/// Everything the contents of the cloud shadow map depend on. The wind is not part of it: it only slides the map.
struct CloudShadowKey
{
    float3 _directionToLight{ WORLD_Y_AXIS };
    float2 _layerHeights{ VECTOR2_ZERO };
    F32 _planetRadius = 0.f;
    F32 _coverage = 0.f;
    F32 _density = 0.f;
    F32 _shapeOffset = 0.f;

    bool operator==( const CloudShadowKey& ) const noexcept = default;
};

struct CloudShadowRows
{
    U32 _first = 0u;
    U32 _count = 0u;

    bool operator==( const CloudShadowRows& ) const noexcept = default;
};

/// Roughly how far the shadows shift within the map from one key to the next, in metres: a light that turns slides the top of
/// the clouds over their underside, and the noise moves through them.
[[nodiscard]] F32 CloudShadowShift( const CloudShadowKey& from, const CloudShadowKey& to ) noexcept;

/// Spreads the redraw of the map over frames, because the clouds of most scenes never stop changing. The faster the shadows
/// shift, the more rows a frame redraws: otherwise a whole landscape would jump each time the strips come round to it.
class CloudShadowSchedule
{
  public:
    /// The rows to redraw this frame: all of them the first time, then one or more strips per frame until every row was drawn since
    /// the key last changed, then none.
    [[nodiscard]] CloudShadowRows next( const CloudShadowKey& key ) noexcept;

  private:
    CloudShadowKey _key{};
    U32 _nextRow = 0u;
    U32 _staleRows = 0u;
    U32 _rowsPerFrame = Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME;
    bool _drawn = false;
};

/// The scene's strength, less the part the sky hides: it fades its clouds out towards the horizon, so a low sun behind them
/// casts no shadow either. lightHeight is the y of the unit vector towards the light.
[[nodiscard]] F32 CloudShadowStrength( F32 sceneStrength, F32 lightHeight ) noexcept;

/// The textures the clouds are made of, owned by the sky
struct CloudTextures
{
    Handle<Texture> _shape{ INVALID_HANDLE<Texture> };
    Handle<Texture> _weather{ INVALID_HANDLE<Texture> };
    Handle<Texture> _detail{ INVALID_HANDLE<Texture> };
    Handle<Texture> _curl{ INVALID_HANDLE<Texture> };
    SamplerDescriptor _sampler{};
};

/// Top-down map of how much sun gets through a sky's procedural clouds. The cloud pattern repeats, so the map covers one
/// repeat of it and tiles over the whole world.
class CloudShadowMap final
{
  public:
    explicit CloudShadowMap( GFXDevice& context );
    ~CloudShadowMap();

    /// Redraws the rows that are due, once per frame however many views call it. Call it on the frame's render thread, outside a render pass.
    void update( const CloudShadowKey& key, const CloudTextures& textures, GFX::CommandBuffer& bufferInOut );
    /// False until the map has contents
    [[nodiscard]] bool ready() const noexcept { return _target._rt != nullptr; }

    /// Binds the map for the frame, or the engine's default texture where there is none: shaders declare the slot either way.
    static void Bind( const CloudShadowMap* map, GFX::CommandBuffer& bufferInOut );

  private:
    void allocateTarget();

  private:
    CloudShadowSchedule _schedule{};
    RenderTargetHandle _target{};
    U64 _lastFrame = 0u;
    GFXDevice& _context;
    Pipeline* _pipeline = nullptr;
    Handle<ShaderProgram> _program{ INVALID_HANDLE<ShaderProgram> };
};

} //namespace Divide

#endif //DVD_CLOUD_SHADOW_MAP_H_
