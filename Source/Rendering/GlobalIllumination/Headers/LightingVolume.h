// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_LIGHTING_VOLUME_H_
#define DVD_LIGHTING_VOLUME_H_

#include "Core/Math/BoundingVolumes/Headers/OBB.h"

namespace Divide
{
    class EditorComponent;
    struct TransformValues;

    /// The authored part of a lighting volume. Setters validate and return true if the value changed.
    class LightingVolumeSettings
    {
    public:
        using Changed = std::function<void()>;

        static void RegisterFields( EditorComponent& editorComponent, LightingVolumeSettings& settings, const Changed& onChanged );

        [[nodiscard]] const float3& size() const noexcept { return _size; }
        bool size( const float3& value ) noexcept;

        [[nodiscard]] bool reflections() const noexcept { return _reflections; }
        bool reflections( bool state ) noexcept;

        bool operator==( const LightingVolumeSettings& other ) const = default;

    private:
        float3 _size{ 10.f, 5.f, 10.f }; ///< Metres, before the node's scale
        bool _reflections{ false };
    };

    /// The world-space box of a volume with this size on a node with this world transform
    [[nodiscard]] OBB LightingVolumeBox( const float3& size, const TransformValues& world ) noexcept;

} // namespace Divide

#endif //DVD_LIGHTING_VOLUME_H_
