// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PLANAR_TARGETS_H_
#define DVD_PLANAR_TARGETS_H_

#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"

namespace Divide
{

class GFXRTPool;
struct PerPassUtils;

/// Loaded surfaces that can ask for a planar view, on screen or not
struct PlanarTargetDemand
{
    U32 _reflectors{ 0u };
    U32 _refractors{ 0u };
};

/// Planar reflection and refraction targets, held only while a loaded surface can need them. IDs are published in RenderTargetNames.
class PlanarTargets
{
public:
    PlanarTargets( GFXRTPool& pool, const TextureDescriptor& oitNormals );
    ~PlanarTargets();

    /// Returns true if handles taken from these targets are now stale. Main thread, while no commands are being recorded.
    [[nodiscard]] bool update( const PlanarTargetDemand& demand, vec2<U16> resolution );

    [[nodiscard]] static size_t SlotCount( U32 surfaces, size_t slotLimit ) noexcept;

private:
    enum class Kind : U8
    {
        REFLECTION = 0,
        REFRACTION,
        COUNT
    };

    struct KindNames
    {
        std::span<RenderTargetID> _planar;
        std::span<RenderTargetID> _oit;
        PerPassUtils& _utils;
        std::string_view _label;
    };

    [[nodiscard]] static KindNames NamesOf( Kind kind ) noexcept;

    void allocateShared( Kind kind );
    void allocateSlot( Kind kind, size_t slot );
    void release( RenderTargetID& target );
    void resize( RenderTargetID target );
    [[nodiscard]] RenderTargetID allocate( const RenderTargetDescriptor& descriptor );

private:
    GFXRTPool& _pool;
    const TextureDescriptor _oitNormals;
    std::array<size_t, to_base( Kind::COUNT )> _heldSlots{};
    vec2<U16> _resolution{ 1u, 1u };
};

} //namespace Divide

#endif //DVD_PLANAR_TARGETS_H_
