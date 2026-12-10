// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_UNIT_TESTS_XML_TEST_HELPERS_H_
#define DVD_UNIT_TESTS_XML_TEST_HELPERS_H_

#include "Utility/Headers/XMLParser.h"

namespace Divide::UnitTests
{
    // Paths are dotted element names, optionally ending in "@attribute", such as "particles.position@x".
    // Missing elements are created on write.
    template<typename T>
    XML::Node PutXML( const XML::Node& root, const std::string_view path, const T& value )
    {
        const size_t at = path.find( '@' );
        const XML::Node node = XML::detail::EnsureMemberPath( root, path.substr( 0u, at ) );
        XML::FormattedValue buffer{};
        const std::string_view text = XML::detail::TextOf( value, buffer );
        if ( at == std::string_view::npos )
        {
            node.setText( text );
        }
        else
        {
            node.setAttribute( path.substr( at + 1u ), text );
        }
        return node;
    }

    inline XML::Node PutXML( const XML::Node& root, const std::string_view path, const char* value )
    {
        return PutXML( root, path, std::string_view{ value } );
    }

    [[nodiscard]] inline std::optional<std::string_view> GetXML( const XML::Node& root, const std::string_view path )
    {
        const size_t at = path.find( '@' );
        const XML::Node node = XML::detail::FindMemberPath( root, path.substr( 0u, at ) );
        if ( at != std::string_view::npos )
        {
            return node.attribute( path.substr( at + 1u ) );
        }
        return node.valid() ? std::optional<std::string_view>{ node.text() } : std::nullopt;
    }

    template<XML::ScalarValue T>
    [[nodiscard]] std::optional<T> GetXML( const XML::Node& root, const std::string_view path )
    {
        const std::optional<std::string_view> text = GetXML( root, path );
        T value{};
        if ( text.has_value() && XML::ParseValue( *text, value ) )
        {
            return value;
        }
        return std::nullopt;
    }
} // namespace Divide::UnitTests

#endif //DVD_UNIT_TESTS_XML_TEST_HELPERS_H_
