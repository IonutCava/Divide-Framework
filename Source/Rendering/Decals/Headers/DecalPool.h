/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_POOL_H_
#define DVD_DECAL_POOL_H_

#include "DecalStore.h"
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
class SceneGraph;
class Texture;

FWD_DECLARE_MANAGED_CLASS( ShaderBuffer );

namespace Decals
{
    class SpawnQueue;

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

    /// Moves a placement from its owner's space to the world. False when the owner is gone; transparent while it is inactive.
    [[nodiscard]] bool ResolveAttachment( const SceneGraph& graph, I64 owner, Placement& worldInOut );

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
    /// One writer per stable requester index, joined before finishStep. Key zero belongs to the scene script.
    /// With an owner the placement is local to that node. Unattached placements use world coordinates.
    /// Always false when decals are off, so gameplay must not depend on the result.
    [[nodiscard]] bool spawnDecal( U32 requester, const Decals::Placement& placement, I64 owner = -1 ) noexcept;
    void beginStep( U32 gameTimeMS );
    void finishStep( U32 gameTimeMS );
    void resetTransients();

    /// Only valid when enabled()
    [[nodiscard]] Decals::DecalStore& store() noexcept { return *_store; }
    [[nodiscard]] const Decals::DecalStore& store() const noexcept { return *_store; }

    /// Reads the named descriptors from Paths::g_decalsLocation, adds their definitions to the store and builds the texture
    /// arrays from their textures. Call it once, at scene load and off the frame thread, because cold texture cooks wait.
    /// A missing or broken descriptor becomes a placeholder definition and a missing texture the engine's missing-texture
    /// image; each is reported once and the load continues.
    void loadDefinitions( std::span<const Str<64>> names );
    /// INVALID_DEFINITION when no definition of that name was loaded
    [[nodiscard]] U16 findDefinition( std::string_view name ) const noexcept;

    /// Queues a definition the scene has not loaded, for the editor. frameEnded() loads queued definitions on an asset
    /// loader task, after the loaded ones, and rebuilds the texture arrays; definitionGeneration() changes once they are
    /// in. Loaded definitions keep their indices and stay loaded until the scene reloads. True when the definition is
    /// loaded or on its way; false when the definition table is full.
    [[nodiscard]] bool requestDefinition( std::string_view name );
    /// Adopts a finished definition load and starts the next one. Call once per frame, at frame end, on the main thread.
    void frameEnded();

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

    using TextureArrays = std::array<Handle<Texture>, to_base( Decals::TextureArray::COUNT )>;

    /// Definitions being read and texture arrays being built, by loadDefinitions() inline or by an asset loader task.
    /// Only that load touches it until the load finishes.
    struct DefinitionLoad
    {
        Decals::LayerFiles              _files{};
        vector<Decals::DefinitionAsset> _assets; ///< The loaded ones, then the new ones from _firstNew on
        TextureArrays                   _textureArrays{};
        size_t                          _firstNew{ 0u };
        U32                             _droppedLayers{ 0u };
        bool                            _arraysBuilt{ false };
    };

    /// Reads the new descriptors, assigns layers to every texture and builds the arrays, named for generation
    void runDefinitionLoad( DefinitionLoad& loadInOut, U32 generation ) const;
    /// Replaces the arrays and adds the new definitions to the store. Main thread, or the loading thread before the scene runs.
    void adoptDefinitionLoad( DefinitionLoad& loadInOut );
    /// False when an array with layers could not be built. An array without layers stays invalid and binds the default array.
    [[nodiscard]] bool buildTextureArrays( const Decals::LayerFiles& files,
                                           U32 generation,
                                           TextureArrays& arraysOut ) const;

    std::unique_ptr<Decals::DecalStore> _store;
    std::unique_ptr<Decals::SpawnQueue> _spawns;
    bool _acceptSpawns{ false };
    ShaderBuffer_uptr _recordBuffer;
    /// Index-aligned with the store's definitions table
    vector<Decals::DefinitionAsset> _definitionAssets;
    TextureArrays _textureArrays{};
    std::array<U16, to_base( Decals::TextureArray::COUNT )> _textureArrayLayers{};
    vector<Str<64>> _requestedDefinitions; ///< Not yet handed to a load
    vector<Str<64>> _loadingDefinitions;
    DefinitionLoad _definitionLoad{}; ///< ~DecalPool waits for the task that uses it
    /// The task slot can be recycled before the main thread consumes the result.
    std::atomic_bool _definitionLoadFinished{ false };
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

    PROPERTY_R( U32, definitionGeneration, 0u );
};

FWD_DECLARE_MANAGED_CLASS( DecalPool );

} // namespace Divide

#endif //DVD_DECAL_POOL_H_
