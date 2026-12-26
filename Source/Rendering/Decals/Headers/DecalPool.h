/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_POOL_H_
#define DVD_DECAL_POOL_H_

#include "DecalStore.h"
#include "DecalScatter.h"
#include "DecalDefinitionAsset.h"

#include "Scenes/Headers/SceneComponent.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/BufferLocks.h"

namespace Divide
{

namespace GFX
{
    class CommandBuffer;
    struct MemoryBarrierCommand;
}

struct CameraSnapshot;
class Texture;

FWD_DECLARE_MANAGED_CLASS( ShaderBuffer );

namespace Decals
{
    /// What the decal cull dispatch of one view needs
    struct ViewBinding
    {
        ShaderBuffer* _visibleList{ nullptr };
        U32 _visibleCount{ 0u };
    };

    /// A failed write returns an empty lock. A successful staged write can also have an empty range, so only the buffer identifies success
    [[nodiscard]] inline ViewBinding BindingAfterVisibleWrite( ShaderBuffer* visibleList, const U32 visibleCount, const BufferLock& lock ) noexcept
    {
        if ( lock._buffer == nullptr )
        {
            return {};
        }
        return { visibleList, visibleCount };
    }

    struct FrameMetrics
    {
        U32 _visible{ 0u };
        U32 _capped{ 0u };
        U32 _views{ 0u };
    };
}

/// Scene-owned decal storage and uploads. Placement goes through store().
class DecalPool final : public SceneComponent,
                        public PlatformContextComponent
{
public:
    explicit DecalPool( Scene& parentScene, PlatformContext& context );
    ~DecalPool();

    [[nodiscard]] bool enabled() const noexcept { return _store != nullptr; }
    /// Only valid when enabled()
    [[nodiscard]] Decals::DecalStore& store() noexcept { return *_store; }
    [[nodiscard]] const Decals::DecalStore& store() const noexcept { return *_store; }

    /// Add to it while the scene loads: loadDefinitions builds it
    [[nodiscard]] Decals::DecalScatter& scatter() noexcept { return _scatter; }
    void updateScatter( std::span<const float3> viewers );

    /// Reads the named descriptors from Paths::g_decalsLocation, adds their definitions to the store and builds the texture
    /// arrays from their textures. Call it once, at scene load and off the frame thread, because cold texture cooks wait.
    /// A missing or broken descriptor becomes a placeholder definition and a missing texture the engine's missing-texture
    /// image; each is reported once and the load continues.
    void loadDefinitions( std::span<const Str<64>> names );
    /// INVALID_DEFINITION when no definition of that name was loaded
    [[nodiscard]] U16 findDefinition( std::string_view name ) const noexcept;
    /// index must come from findDefinition
    [[nodiscard]] const Decals::DefinitionAsset& definitionAsset( const U16 index ) const noexcept { return _definitionAssets[index]; }

    /// Once per player pass, before any view is prepared: uploads changed records on the first call of a frame and
    /// binds the record buffer (PER_FRAME 10) and the texture arrays (PER_FRAME 12 to 14).
    void prepareFrame( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

    /// Culls and uploads one view's visible list. Views the view policy excludes, and every view while this frame's
    /// record copy failed to upload, get an empty binding.
    [[nodiscard]] Decals::ViewBinding prepareView( RenderStage stage, RenderStagePass::VariantType variant, const CameraSnapshot& camera, GFX::MemoryBarrierCommand& memCmdInOut );

    [[nodiscard]] const Decals::FrameMetrics& lastFrameMetrics() const noexcept { return _lastFrameMetrics; }

private:
    /// Constructed and destroyed in DecalPool.cpp, where ShaderBuffer is complete
    struct StageViews
    {
        StageViews();
        ~StageViews();

        vector<ShaderBuffer_uptr> _visibleLists;
        vector<U64> _scratch;
        vector<U32> _visible;
        size_t _used{ 0u };
        /// Written only by this stage's views, summed by prepareFrame
        U32 _visibleTotal{ 0u };
        U32 _cappedTotal{ 0u };
        /// Eligible views prepared this frame across every player pass; _used restarts each pass for list indexing
        U32 _viewTotal{ 0u };
    };

    /// False when an array with layers could not be built. An array without layers stays invalid and binds the default array.
    [[nodiscard]] bool buildTextureArrays( const Decals::LayerFiles& files );
    void buildScatter();

    std::unique_ptr<Decals::DecalStore> _store;
    Decals::DecalScatter _scatter;
    ShaderBuffer_uptr _recordBuffer;
    /// Index-aligned with the store's definitions table
    vector<Decals::DefinitionAsset> _definitionAssets;
    std::array<Handle<Texture>, to_base( Decals::TextureArray::COUNT )> _textureArrays{};
    SamplerDescriptor _textureSampler{};
    std::array<StageViews, to_base( RenderStage::COUNT )> _stageViews{};
    std::array<Decals::UploadRange, Decals::DecalStore::MAX_UPLOAD_RANGES> _uploadRanges{};
    Decals::FrameMetrics _lastFrameMetrics{};
    U64 _lastUploadFrame{ U64_MAX };
    U64 _lastPerfLogPresent{ 0u };
    U32 _visibleCap{ Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW };
    /// False when a record write for this frame's ring copy failed; views then bind no decals rather than index stale records
    bool _recordsReady{ true };
    /// False when a texture array failed to build; views then bind no decals rather than sample an undefined image
    bool _textureArraysReady{ true };
};

FWD_DECLARE_MANAGED_CLASS( DecalPool );

} // namespace Divide

#endif //DVD_DECAL_POOL_H_
