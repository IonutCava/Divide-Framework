/*
   Copyright (c) 2026 DIVIDE-Studio
   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_HEAT_HAZE_COMPONENT_H_
#define DVD_HEAT_HAZE_COMPONENT_H_

#include "SGNComponent.h"
#include "Rendering/HeatHaze/Headers/HeatHaze.h"

namespace Divide
{

/// The authored values of a heat haze volume. Setters ignore values that are not finite and clamp the rest to the bounds in
/// Config::HeatHaze.
class HeatHazeSettings
{
public:
    /// Width, height and depth in metres, before the node's scale
    [[nodiscard]] const float3& size() const noexcept { return _size; }
    void size( const float3& value ) noexcept;

    /// Largest sideways shift of the background in metres, as seen at the volume. 0 draws nothing.
    [[nodiscard]] F32 strength() const noexcept { return _strength; }
    void strength( F32 value ) noexcept;

    /// How fast the shimmer rises, in metres per second
    [[nodiscard]] F32 speed() const noexcept { return _speed; }
    void speed( F32 value ) noexcept;

    [[nodiscard]] F32 rippleSize() const noexcept { return _rippleSize; }
    void rippleSize( F32 value ) noexcept;

    /// Faded part of the way from the surface to the centre
    [[nodiscard]] F32 edgeSoftness() const noexcept { return _edgeSoftness; }
    void edgeSoftness( F32 value ) noexcept;

    [[nodiscard]] HeatHaze::Shape shape() const noexcept { return _shape; }
    void shape( HeatHaze::Shape value ) noexcept;

private:
    float3          _size{ 1.f, 1.5f, 1.f };
    F32             _strength{ 0.015f };
    F32             _speed{ 0.8f };
    F32             _rippleSize{ 0.12f };
    F32             _edgeSoftness{ 0.6f };
    HeatHaze::Shape _shape{ HeatHaze::Shape::BOX };
};

/// Bends the picture behind a box or sphere at the node's world transform, so the volume follows whatever its node is attached to
BEGIN_COMPONENT(HeatHaze, ComponentType::HEAT_HAZE)
    public:
        /// Registers the serialised editor fields over settings, so they can be exercised without a scene graph node
        static void RegisterFields( EditorComponent& editorComponent, HeatHazeSettings& settings );

        HeatHazeComponent( SceneGraphNode* parentSGN, PlatformContext& context );

        [[nodiscard]] HeatHazeSettings& settings() noexcept { return _settings; }
        [[nodiscard]] const HeatHazeSettings& settings() const noexcept { return _settings; }

        PROPERTY_RW( bool, showBounds, false );

    private:
        HeatHazeSettings _settings{};
END_COMPONENT(HeatHaze)

} // namespace Divide

#endif //DVD_HEAT_HAZE_COMPONENT_H_
