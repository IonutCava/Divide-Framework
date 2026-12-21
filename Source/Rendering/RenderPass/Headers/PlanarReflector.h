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

    /// Renders the scene mirrored about a plane into a planar reflection target, for any reflector: water, mirrors and the
    /// like. The caller picks the plane and the face that shows the reflection. Only the part of the target that the face covers
    /// on screen is rendered.
    class PlanarReflector final : private NonCopyable, private NonMovable
    {
      public:
        struct Settings
        {
            FColour4 _clearColour{ DefaultColours::BLACK };
            /// Nodes whose bounds are smaller than this on every axis are left out of the reflection
            float3   _minExtents{ 0.f };
            /// How far from its own screen position the reflecting surface samples the reflection, as a fraction of the screen, for
            /// distortion. The pass renders this far beyond the face.
            F32      _sampleMargin{ 0.f };
            /// Blurs the reflection when not 0, reaching this many texels to each side. See GFXDevice::blurTarget.
            U16      _blurKernelSize{ 0u };
            /// Gaussian weights when true, tent weights otherwise
            bool     _gaussianBlur{ true };
            /// Filters the reflection for rough surfaces. See PlanarReflectionFilter.
            bool     _filterRoughness{ false };
        };

      public:
        explicit PlanarReflector( const Str<256>& name );
        ~PlanarReflector();

        /// The plane through the top of a node's local bounds, facing along its local +Y axis: the mirror face of a node
        /// that reflects like a pane of glass. Points in front of the face have a positive signed distance. Assumes a positive
        /// Y scale: a node mirrored along its Y axis would need the bottom face and the opposite normal.
        [[nodiscard]] static Plane<F32> FacePlane( const float3& worldPosition,
                                                   const quatf& worldOrientation,
                                                   const float3& worldScale,
                                                   const BoundingBox& localBounds ) noexcept;
        /// The world-space corners of the face that FacePlane passes through
        [[nodiscard]] static std::array<float3, 4> FaceCorners( const float3& worldPosition,
                                                                const quatf& worldOrientation,
                                                                const float3& worldScale,
                                                                const BoundingBox& localBounds ) noexcept;
        /// The texels of a 'targetSize' target, laid out like the screen, that show 'faceCorners' through 'viewProjection'. The
        /// rectangle (x, y, width, height) grows by 'marginTexels' on each side, snaps outwards to whole texels and stays inside the
        /// target. It is empty when no part of the face is in front of the eye and on screen.
        [[nodiscard]] static Rect<I32> ScreenRect( std::span<const float3> faceCorners,
                                                   const mat4<F32>& viewProjection,
                                                   vec2<U16> targetSize,
                                                   vec2<I32> marginTexels ) noexcept;

        /// Mirrors params._camera about 'mirrorPlane' and renders into params._renderTarget, clipping everything behind the
        /// plane (negative signed distance). Only the part of the target that 'faceCorners' cover on screen is drawn; the rest
        /// keeps the clear colour. Returns false, rendering nothing, when the face is off screen.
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
