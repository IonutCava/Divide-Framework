// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/XMLNode.h"

#include "Core/Headers/StringHelper.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

#include <pugixml.hpp>

#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
#define DVD_XML_FLOAT_CHARCONV 1
#else
// Floating-point std::from_chars is missing from some libc++ versions. Fall back to the C functions under a fixed "C" locale.
#define DVD_XML_FLOAT_CHARCONV 0
#endif

namespace Divide::XML
{
    namespace
    {
        void* Allocate( const size_t size )
        {
            Memory::RecordExternalRequest( Memory::ExternalAllocationOrigin::PUGIXML, size );
#if defined(ENABLE_MIMALLOC)
            return mi_malloc( size );
#else
            return std::malloc( size );
#endif
        }

        void Deallocate( void* ptr )
        {
#if defined(ENABLE_MIMALLOC)
            mi_free( ptr );
#else
            std::free( ptr );
#endif
        }

        [[nodiscard]] constexpr char ToLowerAscii( const char character ) noexcept
        {
            return character >= 'A' && character <= 'Z' ? static_cast<char>( character - 'A' + 'a' ) : character;
        }

        [[nodiscard]] constexpr bool EqualIgnoreAsciiCase( const std::string_view lhs, const std::string_view rhs ) noexcept
        {
            if ( lhs.size() != rhs.size() )
            {
                return false;
            }
            for ( size_t i = 0u; i < lhs.size(); ++i )
            {
                if ( ToLowerAscii( lhs[i] ) != ToLowerAscii( rhs[i] ) )
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] constexpr bool IsSpace( const char character ) noexcept
        {
            return character == ' ' || character == '\t' || character == '\n' || character == '\r';
        }


#if !DVD_XML_FLOAT_CHARCONV
        [[nodiscard]] locale_t ClassicLocale() noexcept
        {
            static const locale_t locale = newlocale( LC_ALL_MASK, "C", static_cast<locale_t>(nullptr) );
            return locale;
        }

        class ScopedClassicLocale
        {
        public:
            ScopedClassicLocale() noexcept
                : _previous( uselocale( ClassicLocale() ) )
            {
            }
            ~ScopedClassicLocale()
            {
                uselocale( _previous );
            }
            ScopedClassicLocale( const ScopedClassicLocale& ) = delete;
            ScopedClassicLocale& operator=( const ScopedClassicLocale& ) = delete;

        private:
            locale_t _previous;
        };
#endif //!DVD_XML_FLOAT_CHARCONV

        template<typename T>
        [[nodiscard]] bool ParseFloat( const std::string_view input, T& valueOut ) noexcept
        {
            const std::string_view text = detail::TrimNumber( input );
            if ( text.empty() )
            {
                return false;
            }

            T value{};
#if DVD_XML_FLOAT_CHARCONV
            const char* end = text.data() + text.size();
            const std::from_chars_result result = std::from_chars( text.data(), end, value, std::chars_format::general );
            if ( result.ec != std::errc{} || result.ptr != end )
            {
                return false;
            }
#else
            // strtod accepts more than from_chars: a second sign, inner whitespace, hex floats, inf and nan.
            constexpr size_t MAX_FLOAT_TEXT = 127u;
            const std::string_view magnitude = text.front() == '-' ? text.substr( 1u ) : text;
            if ( text.size() > MAX_FLOAT_TEXT ||
                 magnitude.empty() ||
                 !( magnitude.front() == '.' || ( magnitude.front() >= '0' && magnitude.front() <= '9' ) ) ||
                 text.find_first_of( "xXpP" ) != std::string_view::npos )
            {
                return false;
            }
            std::array<char, MAX_FLOAT_TEXT + 1u> buffer{};
            std::memcpy( buffer.data(), text.data(), text.size() );

            char* end = nullptr;
            errno = 0;
            {
                const ScopedClassicLocale classic{};
                if constexpr ( std::is_same_v<T, F32> )
                {
                    value = std::strtof( buffer.data(), &end );
                }
                else
                {
                    value = std::strtod( buffer.data(), &end );
                }
            }
            // Some C libraries set ERANGE for subnormal results. from_chars accepts those and rejects only underflow to zero.
            if ( end != buffer.data() + text.size() || ( errno == ERANGE && value == T{} ) )
            {
                return false;
            }
#endif
            if ( !std::isfinite( value ) )
            {
                return false;
            }

            valueOut = value;
            return true;
        }

        template<typename T>
        [[nodiscard]] size_t FormatFloat( const T value, FormattedValue& bufferOut ) noexcept
        {
            constexpr I32 SIGNIFICANT_DIGITS = std::numeric_limits<T>::max_digits10;
#if DVD_XML_FLOAT_CHARCONV
            const std::to_chars_result result = std::to_chars( bufferOut.data(), bufferOut.data() + bufferOut.size(), value, std::chars_format::general, SIGNIFICANT_DIGITS );
            return result.ec == std::errc{} ? to_size( result.ptr - bufferOut.data() ) : 0u;
#else
            const ScopedClassicLocale classic{};
            const I32 length = std::snprintf( bufferOut.data(), bufferOut.size(), "%.*g", SIGNIFICANT_DIGITS, to_D64( value ) );
            return length > 0 && to_size( length ) < bufferOut.size() ? to_size( length ) : 0u;
#endif
        }

        [[nodiscard]] unsigned int ParseFlags( const Whitespace whitespace ) noexcept
        {
            // No parse_wconv_attribute: attribute values keep their tabs and line breaks, as Boost keeps them.
            const unsigned int flags = pugi::parse_cdata | pugi::parse_escapes | pugi::parse_eol | pugi::parse_comments | pugi::parse_declaration;
            return whitespace == Whitespace::TRIM ? flags | pugi::parse_trim_pcdata : flags | pugi::parse_ws_pcdata_single;
        }

        [[nodiscard]] const char* IndentString( const Indent indent ) noexcept
        {
            return indent == Indent::TAB ? "\t" : "    ";
        }

        void CollapseInnerWhitespace( pugi::xml_node node )
        {
            const std::string_view value = node.value();
            bool needsCollapse = false;
            for ( size_t i = 0u; i < value.size() && !needsCollapse; ++i )
            {
                needsCollapse = value[i] != ' ' ? IsSpace( value[i] ) : i + 1u < value.size() && IsSpace( value[i + 1u] );
            }
            if ( !needsCollapse )
            {
                return;
            }

            string collapsed;
            collapsed.reserve( value.size() );
            bool previousSpace = false;
            for ( const char character : value )
            {
                const bool space = IsSpace( character );
                if ( !space || !previousSpace )
                {
                    collapsed.push_back( space ? ' ' : character );
                }
                previousSpace = space;
            }
            auto ret = node.set_value( collapsed.c_str(), collapsed.size() );
            DIVIDE_UNUSED( ret );
        }

        void CollapseTextWhitespace( const pugi::xml_document& document )
        {
            pugi::xml_node node = document.first_child();
            while ( node )
            {
                if ( node.type() == pugi::node_pcdata )
                {
                    CollapseInnerWhitespace( node );
                }

                if ( const pugi::xml_node child = node.first_child() )
                {
                    node = child;
                    continue;
                }
                while ( node && !node.next_sibling() )
                {
                    node = node.parent();
                }
                if ( node )
                {
                    node = node.next_sibling();
                }
            }
        }

        [[nodiscard]] string DescribeParseError( const pugi::xml_parse_result& result, const std::string_view text )
        {
            const size_t offset = std::min( to_size( std::max( result.offset, ptrdiff_t{ 0 } ) ), text.size() );
            size_t line = 1u;
            size_t lineStart = 0u;
            for ( size_t i = 0u; i < offset; ++i )
            {
                if ( text[i] == '\n' )
                {
                    ++line;
                    lineStart = i + 1u;
                }
            }
            return Util::StringFormat( "line {} column {}: {}", line, offset - lineStart + 1u, result.description() );
        }

        [[nodiscard]] pugi::xml_node FirstElement( pugi::xml_node node ) noexcept
        {
            while ( node && node.type() != pugi::node_element )
            {
                node = node.next_sibling();
            }
            return node;
        }

        class StringWriter final : public pugi::xml_writer
        {
        public:
            explicit StringWriter( string& output ) noexcept
                : _output( output )
            {
            }

            void write( const void* data, const size_t size ) override
            {
                _output.append( static_cast<const char*>(data), size );
            }

        private:
            string& _output;
        };
    } // namespace

    void InstallAllocator()
    {
        static const bool installed = []()
        {
            pugi::set_memory_management_functions( Allocate, Deallocate );
            return true;
        }();
        DIVIDE_UNUSED( installed );
    }

    namespace detail
    {
        std::string_view TrimNumber( std::string_view text ) noexcept
        {
            while ( !text.empty() && IsSpace( text.front() ) )
            {
                text.remove_prefix( 1u );
            }
            while ( !text.empty() && IsSpace( text.back() ) )
            {
                text.remove_suffix( 1u );
            }
            if ( text.size() > 1u && text.front() == '+' && text[1] != '-' )
            {
                text.remove_prefix( 1u );
            }
            return text;
        }
    } // namespace detail

    bool ParseValue( std::string_view text, bool& valueOut ) noexcept
    {
        text = detail::TrimNumber( text );
        if ( text == "1" || text == "true" )
        {
            valueOut = true;
            return true;
        }
        if ( text == "0" || text == "false" )
        {
            valueOut = false;
            return true;
        }
        return false;
    }

    bool ParseValue( const std::string_view text, F32& valueOut ) noexcept
    {
        return ParseFloat( text, valueOut );
    }

    bool ParseValue( const std::string_view text, D64& valueOut ) noexcept
    {
        return ParseFloat( text, valueOut );
    }

    size_t FormatValue( const bool value, FormattedValue& bufferOut ) noexcept
    {
        const std::string_view text = value ? "true" : "false";
        std::memcpy( bufferOut.data(), text.data(), text.size() );
        return text.size();
    }

    size_t FormatValue( const F32 value, FormattedValue& bufferOut ) noexcept
    {
        return FormatFloat( value, bufferOut );
    }

    size_t FormatValue( const D64 value, FormattedValue& bufferOut ) noexcept
    {
        return FormatFloat( value, bufferOut );
    }

    bool Node::namesMatch( const std::string_view lhs, const std::string_view rhs ) const noexcept
    {
        return _keyCase == KeyCase::INSENSITIVE ? EqualIgnoreAsciiCase( lhs, rhs ) : lhs == rhs;
    }

    std::string_view Node::name() const noexcept
    {
        return valid() ? std::string_view{ pugi::xml_node( _node ).name() } : std::string_view{};
    }

    std::string_view Node::text() const noexcept
    {
        if ( !valid() )
        {
            return {};
        }

        for ( pugi::xml_node child = pugi::xml_node( _node ).first_child(); child; child = child.next_sibling() )
        {
            if ( child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata )
            {
                return child.value();
            }
        }
        return {};
    }

    Node Node::child( const std::string_view name ) const noexcept
    {
        if ( !valid() )
        {
            return {};
        }

        for ( pugi::xml_node child = FirstElement( pugi::xml_node( _node ).first_child() ); child; child = FirstElement( child.next_sibling() ) )
        {
            if ( namesMatch( child.name(), name ) )
            {
                return Node{ child.internal_object(), _keyCase };
            }
        }
        return {};
    }

    Node Node::nextSibling() const noexcept
    {
        if ( !valid() )
        {
            return {};
        }

        const pugi::xml_node sibling = FirstElement( pugi::xml_node( _node ).next_sibling() );
        return sibling ? Node{ sibling.internal_object(), _keyCase } : Node{};
    }

    Node Node::nextSibling( const std::string_view name ) const noexcept
    {
        for ( Node sibling = nextSibling(); sibling.valid(); sibling = sibling.nextSibling() )
        {
            if ( namesMatch( sibling.name(), name ) )
            {
                return sibling;
            }
        }
        return {};
    }

    Node::ChildRange Node::children() const noexcept
    {
        if ( !valid() )
        {
            return ChildRange{ Node{}, {} };
        }

        const pugi::xml_node first = FirstElement( pugi::xml_node( _node ).first_child() );
        return ChildRange{ first ? Node{ first.internal_object(), _keyCase } : Node{}, {} };
    }

    Node::ChildRange Node::children( const std::string_view name ) const noexcept
    {
        return ChildRange{ child( name ), name };
    }

    std::optional<std::string_view> Node::attribute( const std::string_view name ) const noexcept
    {
        if ( !valid() )
        {
            return std::nullopt;
        }

        for ( pugi::xml_attribute attribute = pugi::xml_node( _node ).first_attribute(); attribute; attribute = attribute.next_attribute() )
        {
            if ( namesMatch( attribute.name(), name ) )
            {
                return std::string_view{ attribute.value() };
            }
        }
        return std::nullopt;
    }

    vector<std::string_view> Node::unknownAttributes( const std::span<const std::string_view> known ) const
    {
        vector<std::string_view> unknown;
        if ( !valid() )
        {
            return unknown;
        }

        for ( pugi::xml_attribute attribute = pugi::xml_node( _node ).first_attribute(); attribute; attribute = attribute.next_attribute() )
        {
            const std::string_view name{ attribute.name() };
            if ( std::ranges::none_of( known, [this, name]( const std::string_view knownName ) { return namesMatch( name, knownName ); } ) )
            {
                unknown.push_back( name );
            }
        }
        return unknown;
    }

    vector<Node> Node::unknownChildren( const std::span<const std::string_view> known ) const
    {
        vector<Node> unknown;
        for ( const Node child : children() )
        {
            const std::string_view name = child.name();
            if ( std::ranges::none_of( known, [this, name]( const std::string_view knownName ) { return namesMatch( name, knownName ); } ) )
            {
                unknown.push_back( child );
            }
        }
        return unknown;
    }

    Node Node::appendChild( const std::string_view name ) const
    {
        if ( !valid() )
        {
            return {};
        }

        const pugi::xml_node child = pugi::xml_node( _node ).append_child( name );
        return child ? Node{ child.internal_object(), _keyCase } : Node{};
    }

    Node Node::ensureChild( const std::string_view name ) const
    {
        const Node existing = child( name );
        return existing.valid() ? existing : appendChild( name );
    }

    Node Node::appendCopy( const Node& source ) const
    {
        if ( !valid() || !source.valid() )
        {
            return {};
        }

        const pugi::xml_node copy = pugi::xml_node( _node ).append_copy( pugi::xml_node( source._node ) );
        return copy ? Node{ copy.internal_object(), _keyCase } : Node{};
    }

    bool Node::setText( const std::string_view text ) const
    {
        if ( !valid() || pugi::xml_node( _node ).type() != pugi::node_element )
        {
            return false;
        }

        return pugi::xml_node( _node ).text().set( text );
    }

    bool Node::setAttribute( const std::string_view name, const std::string_view value ) const
    {
        if ( !valid() || pugi::xml_node( _node ).type() != pugi::node_element )
        {
            return false;
        }

        pugi::xml_node node( _node );
        for ( pugi::xml_attribute attribute = node.first_attribute(); attribute; attribute = attribute.next_attribute() )
        {
            if ( namesMatch( attribute.name(), name ) )
            {
                return attribute.set_value( value );
            }
        }

        pugi::xml_attribute attribute = node.append_attribute( name );
        return attribute && attribute.set_value( value );
    }

    bool Node::appendComment( const std::string_view text ) const
    {
        if ( !valid() )
        {
            return false;
        }

        pugi::xml_node comment = pugi::xml_node( _node ).append_child( pugi::node_comment );
        return comment && comment.set_value( text );
    }

    bool Node::removeChild( const Node& child ) const
    {
        return valid() && child.valid() && pugi::xml_node( _node ).remove_child( pugi::xml_node( child._node ) );
    }

    Document::Document( const KeyCase keyCase )
        : _keyCase( keyCase )
    {
        _document = std::make_unique<pugi::xml_document>();
    }

    Document::~Document() = default;
    Document::Document( Document&& other ) noexcept = default;
    Document& Document::operator=( Document&& other ) noexcept = default;

    Node Document::root() const noexcept
    {
        return _document ? Node{ _document->internal_object(), _keyCase } : Node{};
    }

    bool Document::load( const ResourcePath& path, const Whitespace whitespace, string* errorOut )
    {
        const auto report = [&path, errorOut]( const std::string_view description )
        {
            if ( errorOut != nullptr )
            {
                *errorOut = string{ description };
            }
            else
            {
                Console::errorfn( LOCALE_STR( "ERROR_XML_INVALID_FILE" ), path, description );
            }
        };

        if ( !fileExists( path ) )
        {
            report( "not a regular file" );
            return false;
        }

        auto parsed = std::make_unique<pugi::xml_document>();
        const pugi::xml_parse_result result = parsed->load_file( path.string().c_str(), ParseFlags( whitespace ) );
        if ( result )
        {
            return finishParse( parsed, whitespace );
        }

        if ( result.status == pugi::status_file_not_found || result.status == pugi::status_io_error || result.status == pugi::status_out_of_memory )
        {
            report( result.description() );
            return false;
        }

        string contents;
        const FileNameAndPath file = splitPathToNameAndLocation( path );
        if ( readFile( file._path, file._fileName, FileType::BINARY, contents ) != FileError::NONE )
        {
            contents.clear();
        }
        report( DescribeParseError( result, contents ) );
        return false;
    }

    bool Document::parse( const std::string_view text, const Whitespace whitespace, const std::string_view sourceName )
    {
        auto parsed = std::make_unique<pugi::xml_document>();
        const pugi::xml_parse_result result = parsed->load_buffer( text.data(), text.size(), ParseFlags( whitespace ) );
        if ( result )
        {
            return finishParse( parsed, whitespace );
        }

        Console::errorfn( LOCALE_STR( "ERROR_XML_INVALID_FILE" ), sourceName, DescribeParseError( result, text ) );
        return false;
    }

    bool Document::finishParse( std::unique_ptr<pugi::xml_document>& parsed, const Whitespace whitespace )
    {
        if ( whitespace == Whitespace::TRIM )
        {
            CollapseTextWhitespace( *parsed );
        }
        _document.swap( parsed );
        return true;
    }

    bool Document::save( const ResourcePath& path, const Indent indent ) const
    {
        if ( !_document || !_document->save_file( path.string().c_str(), IndentString( indent ), pugi::format_default, pugi::encoding_utf8 ) )
        {
            Console::errorfn( "Failed to write XML file '{}'", path );
            return false;
        }
        return true;
    }

    string Document::toString( const Indent indent ) const
    {
        string output;
        if ( _document )
        {
            StringWriter writer{ output };
            _document->save( writer, IndentString( indent ), pugi::format_default, pugi::encoding_utf8 );
        }
        return output;
    }

    void Document::clear()
    {
        if ( _document )
        {
            _document->reset();
        }
        else
        {
            _document = std::make_unique<pugi::xml_document>();
        }
    }

} // namespace Divide::XML
