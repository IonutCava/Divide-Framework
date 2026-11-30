/*
   Copyright (c) 2026 DIVIDE-Studio
*/

#pragma once
#ifndef DVD_NAV_MESH_CONFIG_PARSER_H_
#define DVD_NAV_MESH_CONFIG_PARSER_H_

#include "NavMeshDefines.h"

#include <cctype>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace Divide::AI::NavigationMeshConfigParser
{
    inline bool TryParseInt( const char* text, I32& value )
    {
        if ( text == nullptr )
        {
            return false;
        }

        try
        {
            std::size_t parsedLength = 0u;
            const I32 parsedValue = std::stoi( text, &parsedLength );
            while ( std::isspace( static_cast<unsigned char>( text[parsedLength] ) ) )
            {
                ++parsedLength;
            }
            if ( text[parsedLength] != '\0' )
            {
                return false;
            }

            value = parsedValue;
            return true;
        }
        catch ( const std::invalid_argument& )
        {
        }
        catch ( const std::out_of_range& )
        {
        }

        return false;
    }

    inline bool TryParseFloat( const char* text, F32& value )
    {
        if ( text == nullptr )
        {
            return false;
        }

        try
        {
            std::size_t parsedLength = 0u;
            const F32 parsedValue = std::stof( text, &parsedLength );
            while ( std::isspace( static_cast<unsigned char>( text[parsedLength] ) ) )
            {
                ++parsedLength;
            }
            if ( text[parsedLength] != '\0' )
            {
                return false;
            }

            value = parsedValue;
            return true;
        }
        catch ( const std::invalid_argument& )
        {
        }
        catch ( const std::out_of_range& )
        {
        }

        return false;
    }

    inline bool TryParseIntegralDecimal( const char* text, I32& value )
    {
        if ( text == nullptr )
        {
            return false;
        }

        try
        {
            std::size_t parsedLength = 0u;
            const D64 parsedValue = std::stod( text, &parsedLength );
            while ( std::isspace( static_cast<unsigned char>( text[parsedLength] ) ) )
            {
                ++parsedLength;
            }
            if ( text[parsedLength] != '\0' || !std::isfinite( parsedValue ) ||
                 std::trunc( parsedValue ) != parsedValue ||
                 parsedValue < std::numeric_limits<I32>::min() || parsedValue > std::numeric_limits<I32>::max() )
            {
                return false;
            }
            value = to_I32( parsedValue );
            return true;
        }
        catch ( const std::invalid_argument& )
        {
        }
        catch ( const std::out_of_range& )
        {
        }
        return false;
    }
}

#endif // DVD_NAV_MESH_CONFIG_PARSER_H_
