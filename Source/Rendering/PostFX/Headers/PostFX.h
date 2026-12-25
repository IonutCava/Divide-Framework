/*
   Copyright (c) 2018-2026 DIVIDE-Studio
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
#ifndef DVD_POST_EFFECTS_H_
#define DVD_POST_EFFECTS_H_

#include "PreRenderBatch.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "Platform/Video/Headers/UniformDataSnapshots.h"

namespace Divide {

class Quad3D;
class Camera;
class GFXDevice;
class ShaderProgram;
class Texture;

class PostFX final : public PlatformContextComponent {
private:
    enum class FXDisplayFunction : U8 {
        Vignette = 0,
        Noise,
        Underwater,
        Normal,
        PassThrough,
        COUNT
    };

    enum class FXRoutines : U8 {
        Vignette = 0,
        Noise,
        Screen,
        COUNT
    };

public:
    explicit PostFX(PlatformContext& context);
    ~PostFX() override;

    void prePass(PlayerIndex idx, const CameraSnapshot& cameraSnapshot,GFX::CommandBuffer& bufferInOut);
    /// Effects that dim direct light. Needs the depth of all lit geometry, alpha-tested included.
    void lightingPass(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut);
    void apply(PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const SceneToneMapSettings& sceneSettings, F32 darkness, GFX::CommandBuffer& bufferInOut);

    void idle(const Configuration& config, U64 deltaTimeUSGame);
    void update(U64 deltaTimeUSFixed, U64 deltaTimeUSApp);

    void updateResolution(U16 newWidth, U16 newHeight);

    void pushFilter(const FilterType filter, const bool overrideScene = false)
    {
        const bool wasEnabled = getFilterState(filter);
        const U32 filterMask = 1u << to_U32(filter);
        if (overrideScene)
        {
            _overrideFilterStack |= filterMask;
        }
        else
        {
            _filterStack |= filterMask;
        }

        if (!wasEnabled)
        {
            _filtersDirty = true;
            getFilterBatch().onFilterToggle(filter, true);
        }
    }

    void popFilter(const FilterType filter, const bool overrideScene = false)
    {
        const bool wasEnabled = getFilterState(filter);
        const U32 filterMask = 1u << to_U32(filter);
        if (overrideScene)
        {
            _overrideFilterStack &= ~filterMask;
        }
        else
        {
            _filterStack &= ~filterMask;
        }

        if (wasEnabled && !getFilterState(filter))
        {
            _filtersDirty = true;
            getFilterBatch().onFilterToggle(filter, false);
        }
    }

    /// Explicit user toggle (editor, menus): also writes the filter's enabled setting to the configuration so it persists.
    void setFilterState(FilterType filter, bool enabled, bool overrideScene = false);

    [[nodiscard]] bool getFilterState(const FilterType filter) const noexcept
    {
        return (activeFilterMask() & (1u << to_U32(filter))) != 0u;
    }

    [[nodiscard]] PreRenderBatch& getFilterBatch() noexcept
    {
        return _preRenderBatch;
    }

    /// Drives depth of field from a camera track: focal depth (x, metres) and aperture (y, f-number).
    /// Contributes an independent camera bit to activeFilterMask() until cleared, so the scene and editor settings are left untouched.
    void depthOfFieldOverride( float2 focalDepthAndAperture );
    void clearDepthOfFieldOverride();

    // fade the screen to the specified colour lerping over the specified time interval
    // set durationMS to instantly set fade colour
    // optionally, set a callback when fade out completes
    // waitDurationMS = how much time to wait before calling the completion callback after fade out completes
    void setFadeOut(const UColour3& targetColour, D64 durationMS, D64 waitDurationMS, DELEGATE<void> onComplete = DELEGATE<void>());
    // clear any fading effect currently active over the specified time interval
    // set durationMS to instantly clear the fade effect
    // optionally, set a callback when fade in completes
    void setFadeIn(D64 durationMS, DELEGATE<void> onComplete = DELEGATE<void>());
    // fade out to specified colour and back again within the given time slice
    // if duration is 0.0, nothing happens
    // waitDurationMS is the amount of time to wait before fading back in
    void setFadeOutIn(const UColour3& targetColour, D64 durationFadeOutMS, D64 waitDurationMS);
    void setFadeOutIn(const UColour3& targetColour, D64 durationFadeOutMS, D64 durationFadeInMS, D64 waitDurationMS);

    /// A scene may reverse its own fade, but never take over an engine transition.
    [[nodiscard]] bool setSceneFade(I64 sceneGUID, bool toBlack, D64 durationMS);
    void clearSceneFade(I64 sceneGUID);

    [[nodiscard]] static const char* FilterName(FilterType filter) noexcept;
    /// True while an enabled screen-space filter reads the display pre-pass normals. Material shaders specialise on it.
    [[nodiscard]] static bool ReadsSceneNormals(const Configuration& config) noexcept;

    // Use this to change various PostFX settings that depend on the time of day (e.g. exterior cube reflections, LUT correction, etc)
    PROPERTY_RW(bool, isDayTime, true);
private:
    void persistFilterState(FilterType filter, bool enabled);

    [[nodiscard]] U32 activeFilterMask() const noexcept
    {
        const U32 cameraDepthOfField = _depthOfFieldOverridden ? (1u << to_U32(FilterType::FILTER_DEPTH_OF_FIELD)) : 0u;
        return _filterStack | _overrideFilterStack | cameraDepthOfField;
    }

    PreRenderBatch _preRenderBatch;

    Handle<Texture> _screenBorder = INVALID_HANDLE<Texture>;
    Handle<Texture> _noise = INVALID_HANDLE<Texture>;
    Handle<Texture> _underwaterTexture = INVALID_HANDLE<Texture>;

    F32 _randomNoiseCoefficient = 0.0f, _randomFlashCoefficient = 0.0f;
    D64 _noiseTimer = 0.0, _tickInterval = 1.0;

    Handle<ShaderProgram> _postProcessingShader = INVALID_HANDLE<ShaderProgram>;
    vec2<U16> _resolutionCache;

    //fade settings
    D64 _currentFadeTimeMS = 0.0;
    D64 _targetFadeTimeMS = 0.0;
    D64 _fadeWaitDurationMS = 0.0;
    std::optional<I64> _sceneFadeOwner;
    F32 _fadeStartStrength = 0.f;
    F32 _fadeStrength = 0.f;
    bool _fadeOut = false;
    bool _fadeActive = false;
    DELEGATE<void> _fadeOutComplete;
    DELEGATE<void> _fadeInComplete;

    U32 _filterStack = 0u;
    U32 _overrideFilterStack = 0u;

    bool _filtersDirty = true;
    bool _depthOfFieldOverridden = false;

    Pipeline* _drawPipeline = nullptr;
    /// Values every view starts from
    UniformData _uniformData;
    /// All views are recorded before the first one is submitted, so each view's commands read their own copy
    UniformDataSnapshots _viewUniforms{ Config::MAX_LOCAL_PLAYER_COUNT };
    GFX::SetCameraCommand _setCameraCmd;
};

FWD_DECLARE_MANAGED_CLASS(PostFX);

}  // namespace Divide

#endif //DVD_POST_EFFECTS_H_
