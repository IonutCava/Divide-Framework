// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PLANAR_REFLECTION_FILTER_H_
#define DVD_PLANAR_REFLECTION_FILTER_H_

#include "Core/Headers/NonCopyable.h"
#include "Core/Headers/NonMovable.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"
#include "Platform/Video/Headers/Commands.h"

namespace Divide
{
    class GFXDevice;
    class ShaderProgram;
    struct CameraSnapshot;

    /// Writes a second image of a planar reflection for rough surfaces: the sharp one in level 0, then one GGX-filtered level per
    /// step of roughness (getPlanarReflectionLevelRoughness in iblComposition.cmn). Alpha holds getPlanarContactSharpness
    class PlanarReflectionFilter final : private NonCopyable, private NonMovable
    {
      public:
        struct Params
        {
            Rect<I32> _renderArea{ 0, 0, 0, 0 };       ///< Texels of the capture that hold the reflection (x, y, width, height)
            Plane<F32> _mirrorPlane{};                 ///< World space, its normal faces the camera
            const RenderTarget* _capture{ nullptr };
            const CameraSnapshot* _snapshot{ nullptr }; ///< Of the camera that looks at the mirror, not the mirrored one
            I32 _borderTexels{ 0 };                    ///< Inside the edges of _renderArea, already blurred with the clear colour
            U16 _slot{ 0u };
        };

      public:
        PlanarReflectionFilter( GFXDevice& context, std::atomic_uint& loadTasks );
        ~PlanarReflectionFilter();

        /// Only requests the target if the slot has none yet. Safe while recording on any thread
        void apply( const Params& params, GFX::CommandBuffer& bufferInOut );
        [[nodiscard]] const RTAttachment* filteredAttachment( U16 slot ) const; ///< Null until the slot has a target

        void allocateRequestedTargets(); ///< Main thread, between frames
        void releaseTargets();           ///< Main thread, while no commands are being recorded. Leaves taken attachments stale

      private:
        void resample( const Params& params,
                       const RenderTarget& target,
                       const PushConstantsStruct& pushConstants,
                       GFX::CommandBuffer& bufferInOut ) const;

      private:
        std::array<RenderTargetHandle, Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW> _filteredTargets{};
        RenderTargetHandle _source{}; ///< The capture at half resolution with its mip chain, shared by all slots
        GFXDevice& _context;
        Pipeline* _resamplePipeline{ nullptr };
        Pipeline* _filterPipeline{ nullptr };
        Handle<ShaderProgram> _resampleShader{ INVALID_HANDLE<ShaderProgram> };
        Handle<ShaderProgram> _filterShader{ INVALID_HANDLE<ShaderProgram> };
        std::atomic<U32> _requestedSlots{ 0u }; ///< One bit per slot
    };

} // namespace Divide

#endif // DVD_PLANAR_REFLECTION_FILTER_H_
