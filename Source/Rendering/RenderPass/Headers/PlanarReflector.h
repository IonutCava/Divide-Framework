// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PLANAR_REFLECTOR_H_
#define DVD_PLANAR_REFLECTOR_H_

#include "Core/Headers/NonCopyable.h"
#include "Core/Headers/NonMovable.h"
#include "Utility/Headers/Colours.h"

namespace Divide
{
    class BoundingBox;
    class Camera;
    struct RenderCbkParams;

    namespace GFX
    {
        class CommandBuffer;
        struct MemoryBarrierCommand;
    }

    class PlanarReflector final : private NonCopyable, private NonMovable ///< Renders the scene mirrored about a plane
    {
      public:
        struct Settings
        {
            FColour4 _clearColour{ DefaultColours::BLACK };
            float3   _minExtents{ 0.f };    ///< Leaves out nodes smaller than this on every axis
            F32      _sampleMargin{ 0.f };  ///< How far from its own pixel the surface samples, as a fraction of the screen
            U16      _blurKernelSize{ 0u }; ///< Texels to each side, 0 for no blur
            bool     _gaussianBlur{ true }; ///< Tent weights when false
            bool     _filterRoughness{ false }; ///< For rough surfaces, see PlanarReflectionFilter
        };

      public:
        explicit PlanarReflector( const Str<256>& name );
        ~PlanarReflector();

        /// Plane through the top (+Y) face of a node's local bounds, positive in front of it. Needs a positive Y scale.
        [[nodiscard]] static Plane<F32> FacePlane( const float3& worldPosition,
                                                   const quatf& worldOrientation,
                                                   const float3& worldScale,
                                                   const BoundingBox& localBounds ) noexcept;
        [[nodiscard]] static std::array<float3, 4> FaceCorners( const float3& worldPosition,
                                                                const quatf& worldOrientation,
                                                                const float3& worldScale,
                                                                const BoundingBox& localBounds ) noexcept; ///< Of FacePlane's face, in world space
        /// The texels of a screen-shaped target that show the face, grown by the margin and clamped. Empty when it is off screen
        [[nodiscard]] static Rect<I32> ScreenRect( std::span<const float3> faceCorners,
                                                   const mat4<F32>& viewProjection,
                                                   vec2<U16> targetSize,
                                                   vec2<I32> marginTexels ) noexcept;

        /// Draws only where 'faceCorners' show on screen and clips everything behind the plane.
        /// False, with nothing drawn, when the face is off screen
        bool render( const RenderCbkParams& params,
                     const Plane<F32>& mirrorPlane,
                     std::span<const float3> faceCorners,
                     const Settings& settings,
                     GFX::CommandBuffer& bufferInOut,
                     GFX::MemoryBarrierCommand& memCmdInOut ) const;

      private:
        Camera* _camera{ nullptr };
    };

} // namespace Divide

#endif // DVD_PLANAR_REFLECTOR_H_
