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
            U16      _blurKernelSize{ 0u }; ///< Texels to each side, 0 for no blur
            bool     _gaussianBlur{ true }; ///< Tent weights when false
        };

      public:
        explicit PlanarReflector( const Str<256>& name );
        ~PlanarReflector();

        /// Plane through the top (+Y) face of a node's local bounds, positive in front of it. Needs a positive Y scale.
        [[nodiscard]] static Plane<F32> FacePlane( const float3& worldPosition,
                                                   const quatf& worldOrientation,
                                                   const float3& worldScale,
                                                   const BoundingBox& localBounds ) noexcept;

        /// Clips everything behind the plane and builds the target's mip chain.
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
