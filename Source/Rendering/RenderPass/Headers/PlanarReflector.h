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
    /// like. The caller picks the plane and decides whether the reflection is visible at all.
    class PlanarReflector final : private NonCopyable, private NonMovable
    {
      public:
        struct Settings
        {
            FColour4 _clearColour{ DefaultColours::BLACK };
            /// Nodes whose bounds are smaller than this on every axis are left out of the reflection
            float3   _minExtents{ 0.f };
            /// Blurs the reflection when not 0, reaching this many texels to each side. See GFXDevice::blurTarget.
            U16      _blurKernelSize{ 0u };
            /// Gaussian weights when true, tent weights otherwise
            bool     _gaussianBlur{ true };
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

        /// Mirrors params._camera about 'mirrorPlane' and renders into params._renderTarget, clipping everything behind the
        /// plane (negative signed distance). Builds the target's mip chain afterwards.
        void render( const RenderCbkParams& params,
                     const Plane<F32>& mirrorPlane,
                     const Settings& settings,
                     GFX::CommandBuffer& bufferInOut,
                     GFX::MemoryBarrierCommand& memCmdInOut ) const;

      private:
        Camera* _camera{ nullptr };
    };

} // namespace Divide

#endif // DVD_PLANAR_REFLECTOR_H_
