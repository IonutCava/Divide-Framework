// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DepthOfFieldBlur.h"

namespace Divide
{
    const char* TypeUtil::DepthOfFieldBlurTypeToString( const DepthOfFieldBlurType type ) noexcept
    {
        return Names::depthOfFieldBlurType[to_base( type )];
    }

    DepthOfFieldBlurType TypeUtil::StringToDepthOfFieldBlurType( const std::string_view name ) noexcept
    {
        for ( U8 i = 0u; i < to_base( DepthOfFieldBlurType::COUNT ); ++i )
        {
            if ( name == Names::depthOfFieldBlurType[i] )
            {
                return static_cast<DepthOfFieldBlurType>( i );
            }
        }
        return DepthOfFieldBlurType::STANDARD;
    }

} //namespace Divide
