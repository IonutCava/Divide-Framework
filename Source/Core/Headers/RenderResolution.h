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

    using PlayerViewports = std::array<Rect<I32>, Config::MAX_LOCAL_PLAYER_COUNT>;

    /// How two local players share the screen. Saved in the configuration, so keep the values.
    enum class SplitScreenLayout : U8
    {
        TOP_BOTTOM = 0,
        SIDE_BY_SIDE,
        COUNT
    };

    /// Unknown values, such as from a hand-edited configuration, give the default layout.
    [[nodiscard]] constexpr SplitScreenLayout SplitScreenLayoutFromSetting( const U8 setting ) noexcept
    {
        return setting < to_base( SplitScreenLayout::COUNT ) ? static_cast<SplitScreenLayout>(setting) : SplitScreenLayout::TOP_BOTTOM;
    }

    /// Lays out count equally sized local player views inside mainViewport, first player first. The layout decides how
    /// two players split. More players fill rows of equal cells from the top, and a shorter last row is centred. Rects are
    /// x, y, width, height with y up, as viewports are. See decision 0052.
    inline void ComputePlayerViewports( const Rect<I32>& mainViewport,
                                        const U8 count,
                                        const SplitScreenLayout layout,
                                        PlayerViewports& viewportsOut ) noexcept
    {
        viewportsOut.fill( {} );
        const U8 views = std::min( count, Config::MAX_LOCAL_PLAYER_COUNT );
        if ( views == 0u )
        {
            return;
        }

        const I32 width = mainViewport.z;
        const I32 height = mainViewport.w;
        I32 columns = to_I32( minSquareMatrixSize( views ) );
        if ( views == 2u )
        {
            columns = layout == SplitScreenLayout::SIDE_BY_SIDE ? 2 : 1;
        }
        const I32 rows = ( views + columns - 1 ) / columns;
        const I32 cellWidth = width / columns;
        const I32 cellHeight = height / rows;
        for ( I32 idx = 0; idx < views; ++idx )
        {
            const I32 row = idx / columns;
            const I32 column = idx % columns;
            const I32 viewsInRow = std::min( columns, views - row * columns );
            const I32 centring = ( width - viewsInRow * cellWidth ) / 2;
            viewportsOut[idx].set( mainViewport.x + centring + column * cellWidth,
                                   mainViewport.y + ( rows - row - 1 ) * cellHeight,
                                   cellWidth,
                                   cellHeight );
        }
    }

    /// Places debug panels inside view in rows of six, from its bottom right corner to the left and then up.
    [[nodiscard]] inline Rect<I32> ComputeDebugPanelViewport( const Rect<I32>& view,
                                                              const I32 padding,
                                                              const I32 panelIndex ) noexcept
    {
        constexpr I32 COLUMN_COUNT = 6;

        const I32 width       = view.z - 2 * padding;
        const I32 height      = view.w - 2 * padding;
        const F32 aspectRatio = to_F32( width ) / height;
        const I32 panelWidth  = width / COLUMN_COUNT - padding * ( COLUMN_COUNT - 1 );
        const I32 panelHeight = to_I32( panelWidth / aspectRatio ) - padding;
        const I32 rightmostX  = view.x + view.z - padding - panelWidth;

        return { rightmostX - ( panelIndex % COLUMN_COUNT ) * ( panelWidth + padding ),
                 view.y + padding + ( panelIndex / COLUMN_COUNT ) * ( panelHeight + padding ),
                 panelWidth,
                 panelHeight };
    }

    /// Converts a mouse position from window units to pixels of the rendering resolution, which is what CEGUI and scene
    /// picking work in. Positions on the bars around the picture move to its nearest edge.
    [[nodiscard]] inline int2 WindowToRenderPosition( const int2 position, const vec2<U16> window, const vec2<U16> drawable, const vec2<U16> render ) noexcept
    {
        const Rect<I32> picture = FitRenderViewport( drawable, render );
        if ( window.x == 0 || window.y == 0 || picture.z <= 0 || picture.w <= 0 )
        {
            return position;
        }

        const auto convert = []( const I32 value, const U16 windowSize, const U16 drawableSize, const I32 pictureStart, const I32 pictureSize, const U16 renderSize )
        {
            const D64 pixel = to_D64( value ) * drawableSize / windowSize;
            return std::clamp( to_I32( ( pixel - pictureStart ) * renderSize / pictureSize ), 0, renderSize - 1 );
        };
        return { convert( position.x, window.x, drawable.x, picture.x, picture.z, render.x ),
                 convert( position.y, window.y, drawable.y, picture.y, picture.w, render.y ) };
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
