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

    /// Turns the sharp image of a planar reflection pass into one that rough surfaces can sample: level 0 holds the image itself,
    /// and each further level holds the image filtered with the GGX lobe of a higher roughness
    /// (getPlanarReflectionLevelRoughness in iblComposition.cmn). Alpha tells how close the reflected objects are to the surface,
    /// so that surfaces can blur near ones less (getPlanarContactSharpness). Each reflection slot has its own filtered target,
    /// allocated when a rough reflector first uses the slot.
    class PlanarReflectionFilter final : private NonCopyable, private NonMovable
    {
      public:
        struct Params
        {
            /// Texels of the capture that hold the reflection (x, y, width, height)
            Rect<I32> _renderArea{ 0, 0, 0, 0 };
            /// The mirror plane in world space. Its normal faces the camera.
            Plane<F32> _mirrorPlane{};
            const RenderTarget* _capture{ nullptr };
            /// The camera that looks at the mirror, not the mirrored one
            const CameraSnapshot* _snapshot{ nullptr };
            /// Texels next to the edges of _renderArea that a blur mixed with the clear colour around it
            I32 _borderTexels{ 0 };
            U16 _slot{ 0u };
        };

      public:
        PlanarReflectionFilter( GFXDevice& context, std::atomic_uint& loadTasks );
        ~PlanarReflectionFilter();

        /// Records the filtering of a capture that is ready to be sampled. The first call for a slot only requests its target, so
        /// until allocateRequestedTargets() runs, the slot has no filtered image. Safe to call while recording on any thread.
        void apply( const Params& params, GFX::CommandBuffer& bufferInOut );
        /// The filtered image of a slot. Null until the slot has a target; the caller falls back to the sharp capture.
        [[nodiscard]] const RTAttachment* filteredAttachment( U16 slot ) const;

        /// Allocates the targets that apply() requested. Call on the main thread between frames.
        void allocateRequestedTargets();
        void updateResolution( vec2<U16> planarResolution );

      private:
        void resample( const Params& params,
                       const RenderTarget& target,
                       const PushConstantsStruct& pushConstants,
                       GFX::CommandBuffer& bufferInOut ) const;

      private:
        std::array<RenderTargetHandle, Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW> _filteredTargets{};
        /// The capture at half resolution, with contact sharpness in alpha and a mip chain. Shared by all slots: the filter reads it
        /// and nothing else does.
        RenderTargetHandle _source{};
        GFXDevice& _context;
        Pipeline* _resamplePipeline{ nullptr };
        Pipeline* _filterPipeline{ nullptr };
        Handle<ShaderProgram> _resampleShader{ INVALID_HANDLE<ShaderProgram> };
        Handle<ShaderProgram> _filterShader{ INVALID_HANDLE<ShaderProgram> };
        /// One bit per slot
        std::atomic<U32> _requestedSlots{ 0u };
    };

} // namespace Divide

#endif // DVD_PLANAR_REFLECTION_FILTER_H_
