// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_XML_NODE_H_
#define DVD_XML_NODE_H_


namespace pugi
{
    class xml_document;
    struct xml_node_struct;
}

namespace Divide::XML
{
    enum class KeyCase : U8
    {
        SENSITIVE,
        INSENSITIVE
    };

    enum class Whitespace : U8
    {
        // Text is kept as written. Whitespace-only text is kept when it is an element's only content.
        KEEP,
        // Text loses leading and trailing whitespace and each inner whitespace run becomes one space. Attributes are untouched.
        TRIM
    };

    enum class Indent : U8
    {
        TAB,
        FOUR_SPACES
    };

    // Routes pugixml allocations through the engine allocator and the PUGIXML allocation origin. pugixml is shared with
    // assimp and its allocation functions are global, so call this once at startup, before any thread can parse XML.
    void InstallAllocator();

    template<typename T>
    concept ScalarValue = std::is_arithmetic_v<T>;

    namespace detail
    {
        // Strips surrounding ASCII whitespace and one leading '+' that is not followed by '-'.
        [[nodiscard]] std::string_view TrimNumber( std::string_view text ) noexcept;
    }

    // Reads accept surrounding ASCII whitespace and one leading '+'. Bools accept "1", "0", "true" and "false".
    // Floats must be finite. Nothing depends on the C or C++ locale, and nothing throws.
    [[nodiscard]] bool ParseValue( std::string_view text, bool& valueOut ) noexcept;
    [[nodiscard]] bool ParseValue( std::string_view text, F32& valueOut ) noexcept;
    [[nodiscard]] bool ParseValue( std::string_view text, D64& valueOut ) noexcept;

    template<typename T> requires std::is_integral_v<T> && ( !std::is_same_v<T, bool> )
    [[nodiscard]] bool ParseValue( std::string_view text, T& valueOut ) noexcept;

    constexpr size_t MAX_FORMATTED_VALUE_LENGTH = 32u;
    using FormattedValue = std::array<char, MAX_FORMATTED_VALUE_LENGTH>;

    // Writes "true"/"false", integers in decimal, F32 with 9 and D64 with 17 significant digits (printf "%.9g" / "%.17g").
    // Returns the length written into bufferOut.
    [[nodiscard]] size_t FormatValue( bool value, FormattedValue& bufferOut ) noexcept;
    [[nodiscard]] size_t FormatValue( F32 value, FormattedValue& bufferOut ) noexcept;
    [[nodiscard]] size_t FormatValue( D64 value, FormattedValue& bufferOut ) noexcept;

    template<typename T> requires std::is_integral_v<T> && ( !std::is_same_v<T, bool> )
    [[nodiscard]] size_t FormatValue( T value, FormattedValue& bufferOut ) noexcept;

    // A non-owning handle to an element, or to the document itself for Document::root().
    // It stays valid while its document is alive and the element is not removed.
    class Node
    {
    public:
        class ChildIterator;
        class ChildRange;

        Node() noexcept = default;

        [[nodiscard]] bool valid() const noexcept { return _node != nullptr; }
        [[nodiscard]] explicit operator bool() const noexcept { return valid(); }

        [[nodiscard]] std::string_view name() const noexcept;
        // The element's first text or CDATA child, or an empty view.
        [[nodiscard]] std::string_view text() const noexcept;
        // The text when this node is valid, otherwise the fallback.
        [[nodiscard]] std::string_view textOr( std::string_view fallback ) const noexcept { return valid() ? text() : fallback; }

        // The first child element with this name, or an invalid node.
        [[nodiscard]] Node child( std::string_view name ) const noexcept;
        // The next sibling element; with a name, the next sibling element with that name.
        [[nodiscard]] Node nextSibling() const noexcept;
        [[nodiscard]] Node nextSibling( std::string_view name ) const noexcept;
        // Child elements in document order; with a name, only those with that name. Comments are skipped.
        // The range keeps a view of the name, so the name must outlive the loop.
        [[nodiscard]] ChildRange children() const noexcept;
        [[nodiscard]] ChildRange children( std::string_view name ) const noexcept;
        // The first child element, or an invalid node when there is none.
        [[nodiscard]] Node firstChild() const noexcept;

        [[nodiscard]] std::optional<std::string_view> attribute( std::string_view name ) const noexcept;
        // The names of the attributes that match none of the known names, in document order. A reader passes the
        // names it reads to find what a file misspells.
        [[nodiscard]] vector<std::string_view> unknownAttributes( std::span<const std::string_view> known ) const;
        // The child elements whose names match none of the known names, in document order.
        [[nodiscard]] vector<Node> unknownChildren( std::span<const std::string_view> known ) const;

        template<ScalarValue T>
        [[nodiscard]] std::optional<T> tryValue() const noexcept;
        template<ScalarValue T>
        [[nodiscard]] T value( T fallback ) const noexcept;
        template<ScalarValue T>
        [[nodiscard]] std::optional<T> tryAttribute( std::string_view name ) const noexcept;
        template<ScalarValue T>
        [[nodiscard]] T attribute( std::string_view name, T fallback ) const noexcept;

        // Writes return an invalid node or false when this node is invalid.
        Node appendChild( std::string_view name ) const;
        // The first child element with this name, appended if there is none.
        Node ensureChild( std::string_view name ) const;
        // Appends a deep copy of source, which may belong to another document.
        Node appendCopy( const Node& source ) const;
        bool setText( std::string_view text ) const;
        template<ScalarValue T>
        bool setValue( T value ) const;
        // Sets an existing attribute, or appends it after the others.
        bool setAttribute( std::string_view name, std::string_view value ) const;
        template<ScalarValue T>
        bool setAttribute( std::string_view name, T value ) const;
        // Tagged scalars, such as angles, read and write their underlying value.
        template<ScalarValue T, typename Tag>
        [[nodiscard]] primitiveWrapper<T, Tag> value( const primitiveWrapper<T, Tag> fallback ) const noexcept { return value( fallback.value ); }
        template<ScalarValue T, typename Tag>
        [[nodiscard]] primitiveWrapper<T, Tag> attribute( const std::string_view name, const primitiveWrapper<T, Tag> fallback ) const noexcept { return attribute( name, fallback.value ); }
        template<ScalarValue T, typename Tag>
        bool setValue( const primitiveWrapper<T, Tag> value ) const { return setValue( value.value ); }
        template<ScalarValue T, typename Tag>
        bool setAttribute( const std::string_view name, const primitiveWrapper<T, Tag> value ) const { return setAttribute( name, value.value ); }
        bool appendComment( std::string_view text ) const;
        bool removeChild( const Node& child ) const;

        [[nodiscard]] bool operator==( const Node& other ) const noexcept { return _node == other._node; }

    private:
        friend class Document;

        Node( pugi::xml_node_struct* node, const KeyCase keyCase ) noexcept
            : _node( node )
            , _keyCase( keyCase )
        {
        }

        [[nodiscard]] bool namesMatch( std::string_view lhs, std::string_view rhs ) const noexcept;

        pugi::xml_node_struct* _node{ nullptr };
        KeyCase _keyCase{ KeyCase::SENSITIVE };
    };

    class Node::ChildIterator
    {
    public:
        using value_type = Node;
        using difference_type = std::ptrdiff_t;

        ChildIterator() noexcept = default;
        ChildIterator( const Node node, const std::string_view name ) noexcept
            : _name( name )
            , _node( node )
        {
        }

        [[nodiscard]] Node operator*() const noexcept { return _node; }
        ChildIterator& operator++() noexcept
        {
            _node = _name.empty() ? _node.nextSibling() : _node.nextSibling( _name );
            return *this;
        }
        ChildIterator operator++( int ) noexcept
        {
            ChildIterator previous = *this;
            ++*this;
            return previous;
        }
        [[nodiscard]] bool operator==( const ChildIterator& other ) const noexcept { return _node == other._node; }

    private:
        std::string_view _name;
        Node _node;
    };

    class Node::ChildRange
    {
    public:
        ChildRange( const Node first, const std::string_view name ) noexcept
            : _name( name )
            , _first( first )
        {
        }

        [[nodiscard]] ChildIterator begin() const noexcept { return ChildIterator{ _first, _name }; }
        [[nodiscard]] ChildIterator end() const noexcept { return ChildIterator{ Node{}, _name }; }

    private:
        std::string_view _name;
        Node _first;
    };

    // Owns one XML document. Moving a document keeps its nodes valid.
    class Document
    {
    public:
        explicit Document( KeyCase keyCase = KeyCase::SENSITIVE );
        ~Document();

        Document( Document&& other ) noexcept;
        Document& operator=( Document&& other ) noexcept;
        Document( const Document& ) = delete;
        Document& operator=( const Document& ) = delete;

        // The document node. Its children are the top-level elements.
        [[nodiscard]] Node root() const noexcept;
        [[nodiscard]] KeyCase keyCase() const noexcept { return _keyCase; }

        // Parse into a new document and replace this one only on success. On failure this document is unchanged,
        // and the error is logged once with ERROR_XML_INVALID_FILE, naming the line and column. With errorOut, the
        // error is written there instead of logged, for callers that run without the engine's localization.
        [[nodiscard]] bool load( const ResourcePath& path, Whitespace whitespace, string* errorOut = nullptr );
        [[nodiscard]] bool parse( std::string_view text, Whitespace whitespace, std::string_view sourceName );

        [[nodiscard]] bool save( const ResourcePath& path, Indent indent ) const;
        [[nodiscard]] string toString( Indent indent ) const;

        void clear();

    private:
        [[nodiscard]] bool finishParse( std::unique_ptr<pugi::xml_document>& parsed, Whitespace whitespace );

        std::unique_ptr<pugi::xml_document> _document;
        KeyCase _keyCase{ KeyCase::SENSITIVE };
    };

    inline Node Node::firstChild() const noexcept
    {
        return *children().begin();
    }

    template<typename T> requires std::is_integral_v<T> && ( !std::is_same_v<T, bool> )
    bool ParseValue( std::string_view text, T& valueOut ) noexcept
    {
        text = detail::TrimNumber( text );

        T value{};
        const char* end = text.data() + text.size();
        const std::from_chars_result result = std::from_chars( text.data(), end, value );
        if ( text.empty() || result.ec != std::errc{} || result.ptr != end )
        {
            return false;
        }

        valueOut = value;
        return true;
    }

    template<typename T> requires std::is_integral_v<T> && ( !std::is_same_v<T, bool> )
    size_t FormatValue( const T value, FormattedValue& bufferOut ) noexcept
    {
        const std::to_chars_result result = std::to_chars( bufferOut.data(), bufferOut.data() + bufferOut.size(), value );
        return result.ec == std::errc{} ? to_size( result.ptr - bufferOut.data() ) : 0u;
    }

    template<ScalarValue T>
    std::optional<T> Node::tryValue() const noexcept
    {
        T value{};
        if ( valid() && ParseValue( text(), value ) )
        {
            return value;
        }
        return std::nullopt;
    }

    template<ScalarValue T>
    T Node::value( const T fallback ) const noexcept
    {
        return tryValue<T>().value_or( fallback );
    }

    template<ScalarValue T>
    std::optional<T> Node::tryAttribute( const std::string_view name ) const noexcept
    {
        const std::optional<std::string_view> raw = attribute( name );
        T value{};
        if ( raw.has_value() && ParseValue( *raw, value ) )
        {
            return value;
        }
        return std::nullopt;
    }

    template<ScalarValue T>
    T Node::attribute( const std::string_view name, const T fallback ) const noexcept
    {
        return tryAttribute<T>( name ).value_or( fallback );
    }

    template<ScalarValue T>
    bool Node::setValue( const T value ) const
    {
        FormattedValue buffer{};
        const size_t length = FormatValue( value, buffer );
        return length > 0u && setText( std::string_view{ buffer.data(), length } );
    }

    template<ScalarValue T>
    bool Node::setAttribute( const std::string_view name, const T value ) const
    {
        FormattedValue buffer{};
        const size_t length = FormatValue( value, buffer );
        return length > 0u && setAttribute( name, std::string_view{ buffer.data(), length } );
    }

} // namespace Divide::XML

#endif //DVD_XML_NODE_H_
