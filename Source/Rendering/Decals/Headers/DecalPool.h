/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_POOL_H_
#define DVD_DECAL_POOL_H_

#include "DecalStore.h"
#include "DecalPlaceholders.h"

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

    /// Once per player pass, before any view is prepared: uploads changed records on the first call of a frame and
    /// binds the record buffer and the texture arrays (PER_FRAME 10 to 13).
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

    enum class TextureArray : U8
    {
        COLOUR = 0u,
        NORMAL,
        SURFACE,
        COUNT
    };

    /// True when every shared array holds texels, whether uploaded here or by an earlier pool
    [[nodiscard]] bool createPlaceholderArrays();

    std::unique_ptr<Decals::DecalStore> _store;
    ShaderBuffer_uptr _recordBuffer;
    std::array<Handle<Texture>, to_base( TextureArray::COUNT )> _textureArrays{};
    SamplerDescriptor _textureSampler{};
    std::array<StageViews, to_base( RenderStage::COUNT )> _stageViews{};
    std::array<Decals::UploadRange, Decals::DecalStore::MAX_UPLOAD_RANGES> _uploadRanges{};
    Decals::FrameMetrics _lastFrameMetrics{};
    U64 _lastUploadFrame{ U64_MAX };
    U64 _lastPerfLogPresent{ 0u };
    U32 _visibleCap{ Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW };
    /// False when a record write for this frame's ring copy failed; views then bind no decals rather than index stale records
    bool _recordsReady{ true };
    /// False when a placeholder array upload failed; views then bind no decals rather than sample an undefined image
    bool _textureArraysReady{ false };
};

FWD_DECLARE_MANAGED_CLASS( DecalPool );

} // namespace Divide

#endif //DVD_DECAL_POOL_H_
