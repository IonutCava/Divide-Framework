#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#include "Core/Headers/DisplayManager.h"
#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    [[nodiscard]] inline const DisplayManager::OutputDisplayProperties* AdjacentDisplayMode(
        const DisplayManager::OutputDisplayPropertiesContainer& modes, const SDL_DisplayID display,
        const vec2<U16> current, const bool increment ) noexcept
    {
        const auto key = []( const vec2<U16> size )
        {
            return std::pair{ to_U32( size.x ) * size.y, size.x };
        };

        const DisplayManager::OutputDisplayProperties* best = nullptr;
        for ( const auto& mode : modes )
        {
            if ( mode._internalMode.displayID != display )
            {
                continue;
            }

            const auto candidate = key( mode._resolution );
            if ( increment ? candidate <= key( current ) : candidate >= key( current ) )
            {
                continue;
            }
            if ( best == nullptr || ( increment ? candidate < key( best->_resolution ) : candidate > key( best->_resolution ) ) )
            {
                best = &mode;
            }
        }
        return best;
    }

    [[nodiscard]] inline Rect<I32> FitRenderViewport( const vec2<U16> drawable, const vec2<U16> render ) noexcept
    {
        if ( drawable.x == 0 || drawable.y == 0 || render.x == 0 || render.y == 0 )
        {
            return {};
        }
        const U32 widthProduct = to_U32( drawable.y ) * render.x;
        const U32 heightProduct = to_U32( drawable.x ) * render.y;
        const I32 width = widthProduct < heightProduct ? to_I32( std::max( 1u, widthProduct / render.y ) ) : drawable.x;
        const I32 height = widthProduct > heightProduct ? to_I32( std::max( 1u, heightProduct / render.x ) ) : drawable.y;
        return { ( drawable.x - width ) / 2, ( drawable.y - height ) / 2, width, height };
    }

    inline void ResizePerspectiveCamera( Camera& camera, const F32 aspectRatio )
    {
        const auto& state = camera.snapshot();
        if ( !state._isOrthoCamera && state._aspectRatio != aspectRatio )
        {
            const D64 halfVertical = to_D64( Angle::to_RADIANS( state._fov ) ) * 0.5;
            const D64 halfWidth = std::tan( halfVertical ) * state._aspectRatio;
            const auto verticalFoV = Angle::to_DEGREES( Angle::RADIANS_F( to_F32( 2.0 * std::atan( halfWidth / aspectRatio ) ) ) );
            camera.setProjection( aspectRatio, verticalFoV, state._zPlanes );
            camera.updateLookAt();
        }
    }

    inline void FitSavedCamera( Camera& camera, const Camera& view )
    {
        const auto& state = camera.snapshot();
        const bool hasUsableShape = state._isOrthoCamera || state._aspectRatio > 0.f;
        if ( !hasUsableShape )
        {
            camera.setProjection( view.snapshot()._aspectRatio, view.snapshot()._fov, state._zPlanes );
            camera.updateLookAt();
            return;
        }
        ResizePerspectiveCamera( camera, view.snapshot()._aspectRatio );
    }
}
