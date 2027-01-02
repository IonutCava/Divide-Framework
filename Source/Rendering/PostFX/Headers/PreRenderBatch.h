/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_PRE_RENDER_BATCH_H_
#define DVD_PRE_RENDER_BATCH_H_

#include "PreRenderOperator.h"
#include "ToneMapSettings.h"
#include "Platform/Video/Headers/Commands.h"

namespace Divide {

FWD_DECLARE_MANAGED_CLASS(ShaderBuffer);

class PostFX;
class ShaderProgram;

class PreRenderBatch {
   private:
    struct HDRTargets {
        RenderTargetHandle _screenRef;
        RenderTargetHandle _screenCopy;
    };

    struct LDRTargets {
        RenderTargetHandle _temp[2];
    };

    struct ScreenTargets {
        HDRTargets _hdr;
        LDRTargets _ldr;
        bool _swappedHDR{ false };
        bool _swappedLDR{ false };
    };

    using OperatorBatch = vector<PreRenderOperator_uptr>;

   public:
       // Ordered by cost
       enum class EdgeDetectionMethod : U8 {
           Depth = 0,
           Luma,
           Colour,
           COUNT
       };

   public:
    PreRenderBatch(GFXDevice& context, PostFX& parent);
    ~PreRenderBatch();

    [[nodiscard]] PostFX& parent() const noexcept { return _parent; }

    void update(U64 deltaTimeUS) noexcept;

    void prePass(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, U32 filterStack, GFX::CommandBuffer& bufferInOut);
    /// Runs after prePass, once alpha-tested geometry is in the depth buffer and before anything is lit
    void lightingPass(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, U32 filterStack, GFX::CommandBuffer& bufferInOut);
    void execute(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const SceneToneMapSettings& sceneSettings, U32 filterStack, GFX::CommandBuffer& bufferInOut);
    void reshape(U16 width, U16 height);

    void onFilterToggle(FilterType filter, bool state);
    void onCameraCut(PlayerIndex idx);
    /// The next frame takes its exposure as measured instead of adapting to it
    void restartExposure(PlayerIndex idx) noexcept;

    [[nodiscard]] RenderTargetHandle getInput(bool hdr) const;
    [[nodiscard]] RenderTargetHandle getOutput(bool hdr) const;

    [[nodiscard]] RenderTargetHandle screenRT() const noexcept;
    [[nodiscard]] RenderTargetHandle edgesRT() const noexcept;
    /// Whether this player's view was drawn this frame or the last one
    [[nodiscard]] bool viewActive(PlayerIndex idx) const noexcept;
    /// The player's adapted luminance: a single texel
    [[nodiscard]] Handle<Texture> luminanceTex(PlayerIndex idx) const noexcept;
    [[nodiscard]] Handle<Texture> ssrTexture(bool enabled) const noexcept;
    /// Red: SSAO. Green: the sun's screen-space visibility. With both effects off nothing writes the target, so lighting
    /// reads a white (unoccluded) texel instead.
    [[nodiscard]] Handle<Texture> ssaoTexture(bool enabled) const noexcept;

    [[nodiscard]] PreRenderOperator* getOperator(FilterType type) const;

    /// The last value read back from `luminanceTex(idx)`. Every call asks for a new one.
    [[nodiscard]] F32 adaptiveExposureValue(PlayerIndex idx) const noexcept;
    /// The scene depth, in metres, of the last view that wrote it
    [[nodiscard]] RenderTargetHandle getLinearDepthRT() const noexcept;
    /// Whether the last executed view wrote its linear depth. Only depth of field, heat haze and the depth debug view need it.
    [[nodiscard]] bool hasLinearDepth() const noexcept;
    /// Writes the current scene depth, in metres, to the linear depth target
    void lineariseDepth(const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut);

    PROPERTY_RW(F32, edgeDetectionThreshold, 0.1f);
    PROPERTY_RW(EdgeDetectionMethod, edgeDetectionMethod, EdgeDetectionMethod::Luma);
    PROPERTY_R(SamplerDescriptor, lumaSampler);
    PROPERTY_R(U32, failedFilters, 0u); ///< Mask of the filters that failed to load and stay off

   private:

    [[nodiscard]] inline static FilterSpace GetOperatorSpace(const FilterType type) noexcept {
        // ToDo: Always keep this up-to-date with every filter we add
        switch(type)
        {

            case FilterType::FILTER_SS_AMBIENT_OCCLUSION:
            case FilterType::FILTER_SS_REFLECTIONS:
                return FilterSpace::FILTER_SPACE_PRE_PASS;

            case FilterType::FILTER_SS_SHADOWS:
                return FilterSpace::FILTER_SPACE_LIGHTING;

            case FilterType::FILTER_HEAT_HAZE:
            case FilterType::FILTER_VOLUMETRIC_SCATTERING:
            case FilterType::FILTER_BLOOM:
            case FilterType::FILTER_GOD_RAYS:
            case FilterType::FILTER_DEPTH_OF_FIELD:
            case FilterType::FILTER_MOTION_BLUR:
                return FilterSpace::FILTER_SPACE_HDR;

            case FilterType::FILTER_SS_ANTIALIASING:
                return FilterSpace::FILTER_SPACE_LDR;

            case FilterType::FILTER_LUT_CORECTION:
            case FilterType::FILTER_UNDERWATER: 
            case FilterType::FILTER_NOISE: 
            case FilterType::FILTER_VIGNETTE:
                return FilterSpace::FILTER_SPACE_POST_FX;

            case FilterType::FILTER_COUNT:
                break;

            default:
                DIVIDE_UNEXPECTED_CALL();
        }

        return FilterSpace::COUNT;
    }


    /// Runs the active operators of a space that writes its own targets instead of the screen
    void executeOffscreen(FilterSpace space, PlayerIndex idx, const CameraSnapshot& cameraSnapshot, U32 filterStack, GFX::CommandBuffer& bufferInOut);

    [[nodiscard]] RenderTargetHandle getTarget(bool hdr, bool swapped) const noexcept;

  private:
    GFXDevice& _context;
    PostFX&    _parent;

    std::array<OperatorBatch, to_base(FilterSpace::COUNT)> _operators;
    std::array<Handle<ShaderProgram>, to_base(EdgeDetectionMethod::COUNT)> _edgeDetection{};
    std::array<Pipeline*, to_base(EdgeDetectionMethod::COUNT)> _edgeDetectionPipelines{};

    ScreenTargets _screenRTs{};
    ShaderBuffer_uptr _histogramBuffer{ nullptr };
    /// Adapted scene luminance, one texel per local player. It adapts over time, so views must not share it.
    std::array<Handle<Texture>, Config::MAX_LOCAL_PLAYER_COUNT> _currentLuminance = create_array<Config::MAX_LOCAL_PLAYER_COUNT, Handle<Texture>>( INVALID_HANDLE<Texture> );
    Handle<Texture> _disabledSSR{ INVALID_HANDLE<Texture> };
    Handle<Texture> _disabledSSAO{ INVALID_HANDLE<Texture> };
    Handle<ShaderProgram> _toneMap{ INVALID_HANDLE<ShaderProgram> };
    Handle<ShaderProgram> _createHistogram{ INVALID_HANDLE<ShaderProgram> };
    Handle<ShaderProgram> _averageHistogram{ INVALID_HANDLE<ShaderProgram> };
    Handle<ShaderProgram> _lineariseDepthBuffer{ INVALID_HANDLE<ShaderProgram> };
 
    Pipeline* _pipelineLumCalcHistogram{ nullptr };
    Pipeline* _pipelineLumCalcAverage{ nullptr };
    Pipeline* _pipelineToneMap{ nullptr };
    U64 _lastDeltaTimeUS{ 0u };
    /// The frame that last measured each player's luminance
    std::array<U64, Config::MAX_LOCAL_PLAYER_COUNT> _luminanceFrame = create_array<Config::MAX_LOCAL_PLAYER_COUNT, U64>( U64_MAX );

    RenderTargetHandle _sceneEdges{};
    RenderTargetHandle _linearDepthRT{};
    std::array<F32, Config::MAX_LOCAL_PLAYER_COUNT> _adaptiveExposureValue = create_array<Config::MAX_LOCAL_PLAYER_COUNT, F32>( 1.f );
    mutable std::array<bool, Config::MAX_LOCAL_PLAYER_COUNT> _adaptiveExposureValueNeedsUpdate{};
    bool _hasLinearDepth{false};
};

}  // namespace Divide
#endif //DVD_PRE_RENDER_BATCH_H_

#include "PreRenderBatch.inl"
