// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VIEW_EFFECTS_H_
#define DVD_VIEW_EFFECTS_H_

#include "DepthOfFieldBlur.h"

namespace Divide
{
    /// Depth of field by distance, in metres. Blur starts `_nearStart` in front of and `_farStart` behind the focal plane and is
    /// full after the matching range. A limit that must stay at a fixed distance from the eye, such as one behind a held object,
    /// is the focal depth minus that distance. Distances are in drawn depth: a node drawn closer to the eye than it stands counts
    /// as closer.
    struct ViewDepthOfField
    {
        DepthOfFieldBlur _blur;
        F32 _strength   = 1.f;
        F32 _focalDepth = 10.f;
        F32 _nearStart  = 1.f;
        F32 _nearRange  = 2.f;
        F32 _farStart   = 1.f;
        F32 _farRange   = 3.f;
        /// Largest blur radius on each side as a share of the view's height, so a view looks the same at any size
        F32 _nearRadius = 0.01f;
        F32 _farRadius  = 0.01f;

        static constexpr F32 MAX_RADIUS = 0.05f;

        bool operator==( const ViewDepthOfField& ) const = default;
    };

    /// What one player's view changes about the post effects everybody shares. Unset fields keep the shared setting. Set strengths
    /// go from 0 to 1 and replace it, even when lower: a vignette of 0.3 also weakens a shared vignette of 1. 0 turns the effect
    /// off for this view, which then skips its pass.
    struct ViewEffects
    {
        /// Waits while a camera track with depth of field plays in this view
        std::optional<ViewDepthOfField> _depthOfField;
        FColour3 _fadeColour = VECTOR3_ZERO;
        FColour3 _vignetteColour = VECTOR3_ZERO;
        /// Scales the configured velocity scale
        std::optional<F32> _motionBlur;
        std::optional<F32> _noise;
        std::optional<F32> _vignette;
        std::optional<F32> _underwater;
        /// Fades this view only. Engine and scene fades cover the whole window on top of it.
        F32 _fadeStrength = 0.f;

        bool operator==( const ViewEffects& ) const = default;
    };

    /// Calls `visitor( name, members... )` with the member pointers of each effect
    template<typename Visitor>
    constexpr void VisitViewEffects( Visitor&& visitor )
    {
        // Does not compile while a member is missing here. List it below as well, and give it a script call.
        [[maybe_unused]] constexpr auto countMembers = []( const ViewEffects& effects )
        {
            [[maybe_unused]] const auto& [depthOfField, fadeColour, vignetteColour, motionBlur, noise, vignette, underwater, fadeStrength] = effects;
        };

        visitor( "DepthOfField", &ViewEffects::_depthOfField );
        visitor( "MotionBlur", &ViewEffects::_motionBlur );
        visitor( "Noise", &ViewEffects::_noise );
        visitor( "Vignette", &ViewEffects::_vignette, &ViewEffects::_vignetteColour );
        visitor( "Underwater", &ViewEffects::_underwater );
        visitor( "Fade", &ViewEffects::_fadeStrength, &ViewEffects::_fadeColour );
    }

    [[nodiscard]] bool IsViewEffect( std::string_view name ) noexcept;

    /// Unsets the effects in `effects` that still hold the value in `written` and forgets them there. Values somebody else set
    /// since then stay. An empty name means every effect.
    void ReleaseViewEffects( ViewEffects& effects, ViewEffects& written, std::string_view name = {} ) noexcept;

    /// Effects that are on for every view: configuration, editor and menus
    struct SharedViewEffects
    {
        bool _depthOfField = false;
        bool _motionBlur   = false;
        bool _noise        = false;
        bool _vignette     = false;
        bool _underwater   = false;
    };

    /// Effects caused by the camera that renders a view
    struct CameraViewEffects
    {
        std::optional<DepthOfFieldBlur> _blur; ///< The look of `_lens`. Unset keeps the shared look.
        /// Focal depth (x, metres) and aperture (y, f-number) of a playing camera track
        std::optional<float2> _lens;
        bool _isUnderwater = false;
    };

    /// The effects of one view with every layer applied. An effect with a strength of 0 is off.
    struct ResolvedViewEffects
    {
        /// Set when the view's own focus is used
        std::optional<ViewDepthOfField> _focus;
        std::optional<DepthOfFieldBlur> _blur; ///< Unset uses the shared look
        /// Set when a camera track drives the lens. Never set together with `_focus`.
        std::optional<float2> _lens;
        /// The shared vignette is black
        FColour3 _vignetteColour = VECTOR3_ZERO;
        F32 _depthOfField = 0.f;
        F32 _motionBlur   = 0.f;
        F32 _noise        = 0.f;
        F32 _vignette     = 0.f;
        F32 _underwater   = 0.f;
    };

    struct ScreenFade
    {
        FColour3 _colour = VECTOR3_ZERO;
        F32 _strength = 0.f;
    };

    /// A view's own settings win over its camera, which wins over the shared settings. Only the lens of a camera track wins over the
    /// view's own depth of field, because the track was composed with it.
    [[nodiscard]] ResolvedViewEffects ResolveViewEffects( const SharedViewEffects& shared, const CameraViewEffects& camera, const ViewEffects& view ) noexcept;

    /// The single fade that looks like `view` with `window` on top
    [[nodiscard]] ScreenFade CombineFades( const ScreenFade& view, const ScreenFade& window ) noexcept;

    /// Alternates, so that every run of quiet frames draws with and without depth of field. The later ones, of which the last is
    /// shown, keep a depth of field that is on.
    [[nodiscard]] bool RunsDepthOfFieldBehindSplash( bool isOn, U64 frame, U32 quietFrames ) noexcept;

} //namespace Divide

#endif //DVD_VIEW_EFFECTS_H_
