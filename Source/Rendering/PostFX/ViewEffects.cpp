// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ViewEffects.h"

namespace Divide
{
    namespace
    {
        /// Written so that NaN turns the effect off
        [[nodiscard]] F32 Strength( const F32 value ) noexcept
        {
            return value > 0.f ? std::min( value, 1.f ) : 0.f;
        }

        [[nodiscard]] F32 Strength( const std::optional<F32>& view, const bool isOnByDefault ) noexcept
        {
            return Strength( view.value_or( isOnByDefault ? 1.f : 0.f ) );
        }
    }

    bool IsViewEffect( const std::string_view name ) noexcept
    {
        bool isKnown = false;
        VisitViewEffects( [&]( const std::string_view effect, const auto... )
        {
            isKnown = isKnown || name == effect;
        } );
        return isKnown;
    }

    void ReleaseViewEffects( ViewEffects& effects, ViewEffects& written, const std::string_view name ) noexcept
    {
        const ViewEffects unset{};
        VisitViewEffects( [&]( const std::string_view effect, const auto... members )
        {
            if ( !name.empty() && name != effect )
            {
                return;
            }

            const bool isWritten = ((written.*members != unset.*members) || ...);
            if ( isWritten && ((effects.*members == written.*members) && ...) )
            {
                ((effects.*members = unset.*members), ...);
            }
            ((written.*members = unset.*members), ...);
        } );
    }

    ResolvedViewEffects ResolveViewEffects( const SharedViewEffects& shared, const CameraViewEffects& camera, const ViewEffects& view ) noexcept
    {
        ResolvedViewEffects ret{};
        if ( camera._lens )
        {
            ret._lens         = camera._lens;
            ret._blur         = camera._blur;
            ret._depthOfField = 1.f;
        }
        else if ( view._depthOfField )
        {
            ret._focus        = view._depthOfField;
            ret._blur         = view._depthOfField->_blur;
            ret._depthOfField = Strength( view._depthOfField->_strength );
        }
        else
        {
            ret._depthOfField = shared._depthOfField ? 1.f : 0.f;
        }

        ret._motionBlur = Strength( view._motionBlur, shared._motionBlur );
        ret._noise      = Strength( view._noise, shared._noise );
        ret._vignette   = Strength( view._vignette, shared._vignette );
        // A colour left over from an effect that is no longer set must not tint the shared vignette
        if ( view._vignette )
        {
            ret._vignetteColour = view._vignetteColour;
        }
        ret._underwater = Strength( view._underwater, shared._underwater || camera._isUnderwater );
        return ret;
    }

    ScreenFade CombineFades( const ScreenFade& view, const ScreenFade& window ) noexcept
    {
        const F32 viewStrength   = Strength( view._strength );
        const F32 windowStrength = Strength( window._strength );
        if ( viewStrength == 0.f )
        {
            return { window._colour, windowStrength };
        }

        const F32 visibleView = viewStrength * (1.f - windowStrength);
        const F32 strength    = visibleView + windowStrength;
        return { (view._colour * visibleView + window._colour * windowStrength) / strength, strength };
    }

    bool RunsDepthOfFieldBehindSplash( const bool isOn, const U64 frame, const U32 quietFrames ) noexcept
    {
        constexpr U32 ALTERNATING_FRAMES = 2u;
        return frame % 2u == 0u || (isOn && quietFrames >= ALTERNATING_FRAMES);
    }

} //namespace Divide
