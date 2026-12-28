// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_BOKEH_BLUR_H_
#define DVD_BOKEH_BLUR_H_

#include "Rendering/PostFX/Headers/DepthOfFieldBlur.h"

namespace Divide
{
    class GFXDevice;
    class Pipeline;
    class ShaderProgram;
    struct RenderTargetHandle;

    namespace GFX
    {
        class CommandBuffer;
    }

    struct BokehLens
    {
        F32 _blur = 0.f; ///< See `BOKEH_LENS_RADIUS`, which gives a share of the view's height
        F32 _focalLength = 0.f; ///< In metres
    };

    /// Where a view is in focus and how far everything else blurs. Distances are in metres.
    struct BokehFocus
    {
        std::optional<float2> _autoFocusPoint; ///< Focuses on what is at this point of the view instead of `_focalDepth`
        std::optional<BokehLens> _lens; ///< The radius follows the lens up to `_farRadius` and ignores starts and ranges.
        F32 _focalDepth = 10.f;
        F32 _nearStart  = 0.f;
        F32 _nearRange  = 1.f;
        F32 _farStart   = 0.f;
        F32 _farRange   = 1.f;
        F32 _nearRadius = 0.f; ///< Largest blur radius as a share of the view's height
        F32 _farRadius  = 0.f;
        bool _showFocus = false;
    };

    [[nodiscard]] BokehLens LensFrom( F32 focalLengthMM, F32 aperture ) noexcept;

    /// Focal length of a camera with this field of view and a sensor as high as 35 mm film
    [[nodiscard]] F32 FocalLengthMM( Angle::DEGREES_F verticalFoV ) noexcept;

    /// Screen pixels per side of a texel in which discs are drawn. Keeps the cost of a blur the same at every size and resolution.
    [[nodiscard]] U32 BokehTexelSize( F32 radiusPixels ) noexcept;

    /// Depth of field whose out of focus points become discs in the shape of the lens. Gathers in a small image, so it needs few samples.
    class BokehBlur final
    {
      public:
        explicit BokehBlur( GFXDevice& context, std::atomic_uint& taskCounter );
        ~BokehBlur();

        BokehBlur( const BokehBlur& ) = delete;
        BokehBlur& operator=( const BokehBlur& ) = delete;

        [[nodiscard]] bool ready() const noexcept;

        void execute( const BokehFocus& focus,
                      const DepthOfFieldBlur& blur,
                      const RenderTargetHandle& input,
                      const RenderTargetHandle& linearDepth,
                      const RenderTargetHandle& output,
                      GFX::CommandBuffer& bufferInOut ) const;

      private:
        enum class Pass : U8
        {
            SHRINK = 0,
            GATHER,
            COMBINE,
            COUNT
        };

        struct Stage
        {
            Handle<ShaderProgram> _shader = INVALID_HANDLE<ShaderProgram>;
            Pipeline* _pipeline = nullptr;
        };

        std::array<Stage, to_base( Pass::COUNT )> _stages;
        GFXDevice& _context;
    };

} //namespace Divide

#endif //DVD_BOKEH_BLUR_H_
