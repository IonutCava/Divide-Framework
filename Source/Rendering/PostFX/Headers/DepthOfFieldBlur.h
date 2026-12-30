// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_DEPTH_OF_FIELD_BLUR_H_
#define DVD_DEPTH_OF_FIELD_BLUR_H_

namespace Divide
{
    enum class DepthOfFieldBlurType : U8
    {
        STANDARD = 0, ///< An even, calm blur
        BOKEH,        ///< Bright points open into discs in the shape of the lens
        COUNT
    };

    namespace Names
    {
        inline constexpr const char* depthOfFieldBlurType[] = {
            "STANDARD", "BOKEH"
        };
        static_assert( std::size( depthOfFieldBlurType ) == to_base( DepthOfFieldBlurType::COUNT ) );
    }

    namespace TypeUtil
    {
        [[nodiscard]] const char* DepthOfFieldBlurTypeToString( DepthOfFieldBlurType type ) noexcept;
        /// STANDARD for unknown names
        [[nodiscard]] DepthOfFieldBlurType StringToDepthOfFieldBlurType( std::string_view name ) noexcept;
    }

    /// The look of everything out of focus. Only BOKEH uses the numbers.
    struct DepthOfFieldBlur
    {
        F32 _highlights = 0.5f; ///< How much bright points win over their darker surroundings, 0 to 1
        F32 _rim        = 0.f;  ///< How much brighter discs are at their edge, 0 to 1
        F32 _catEye     = 0.f;  ///< How much discs narrow towards the corners of the view, 0 to 1
        U8  _blades     = 0u;   ///< Aperture blades, MIN_BLADES to MAX_BLADES. Fewer make round discs.
        DepthOfFieldBlurType _type = DepthOfFieldBlurType::STANDARD;

        static constexpr U8 MIN_BLADES = 5u;
        static constexpr U8 MAX_BLADES = 8u;

        bool operator==( const DepthOfFieldBlur& ) const = default;
    };

} //namespace Divide

#endif //DVD_DEPTH_OF_FIELD_BLUR_H_
