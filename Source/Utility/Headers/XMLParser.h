/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_XML_PARSER_H_
#define DVD_XML_PARSER_H_

#include "Utility/Headers/XMLNode.h"

namespace Divide
{

class Scene;
class GFXDevice;
class SceneGraphNode;
class PlatformContext;

struct Configuration;

FWD_DECLARE_MANAGED_CLASS( Material );

namespace XML
{
    namespace detail
    {
        // Follows a dotted member path such as "debug.cache.enabled" from parent, one element per segment.
        [[nodiscard]] Node FindMemberPath( const Node& parent, std::string_view memberPath ) noexcept;
        [[nodiscard]] Node EnsureMemberPath( const Node& parent, std::string_view memberPath );

        template<typename T>
        void ReadText( const std::string_view text, T& valueInOut )
        {
            if constexpr ( ScalarValue<T> )
            {
                T value{};
                if ( ParseValue( text, value ) )
                {
                    valueInOut = value;
                }
            }
            else
            {
                valueInOut = T{ text.data(), text.size() };
            }
        }

        template<typename T>
        [[nodiscard]] std::string_view TextOf( const T& value, FormattedValue& buffer ) noexcept
        {
            if constexpr ( ScalarValue<T> )
            {
                return std::string_view{ buffer.data(), FormatValue( value, buffer ) };
            }
            else
            {
                return std::string_view{ value.data(), value.size() };
            }
        }

        // Reads and writes a settings file whose element hierarchy mirrors a C++ member path under one root element.
        // Lookups ignore case, and text is trimmed on read.
        struct SerializerContext
        {
            mutable Document _document{ KeyCase::INSENSITIVE };
            // Optional baseline for sparse settings. The owner keeps the document alive through the write.
            Node _defaults;
            string _rootNodeName;
            string _fileName;
            ResourcePath _filePath;

            [[nodiscard]] bool read( const ResourcePath& filePath, const char* fileName, std::string_view rootNodeName );
            [[nodiscard]] bool readOverrides( const ResourcePath& directory, const char* fileName );
            [[nodiscard]] bool write( const ResourcePath& filePath, const char* fileName ) const;

            [[nodiscard]] Node rootNode() const noexcept;

            template<typename T>
            void get( const std::string_view memberPath, T& valueInOut ) const
            {
                if ( const Node node = FindMemberPath( rootNode(), memberPath ) )
                {
                    ReadText( node.text(), valueInOut );
                }
            }

            template<typename T>
            void getAttribute( const std::string_view memberPath, const std::string_view attributeName, T& valueInOut ) const
            {
                if ( const std::optional<std::string_view> raw = FindMemberPath( rootNode(), memberPath ).attribute( attributeName ) )
                {
                    ReadText( *raw, valueInOut );
                }
            }

            template<typename T>
            void put( const std::string_view memberPath, const T& value ) const
            {
                FormattedValue buffer{};
                const std::string_view text = TextOf( value, buffer );
                if ( const Node baseline = FindMemberPath( _defaults, memberPath ); !baseline || baseline.text() != text )
                {
                    EnsureMemberPath( _document.root().ensureChild( _rootNodeName ), memberPath ).setText( text );
                }
            }

            template<typename T>
            void putAttribute( const std::string_view memberPath, const std::string_view attributeName, const T& value ) const
            {
                FormattedValue buffer{};
                const std::string_view text = TextOf( value, buffer );
                if ( FindMemberPath( _defaults, memberPath ).attribute( attributeName ) != text )
                {
                    EnsureMemberPath( _document.root().ensureChild( _rootNodeName ), memberPath ).setAttribute( attributeName, text );
                }
            }
        };
    }

#define GET_PARAM(X) SerializerContext.get( TO_STRING( X ), X )
#define GET_PARAM_ATTRIB(X, Y) SerializerContext.getAttribute( TO_STRING( X ), TO_STRING( Y ), X.Y )
#define PUT_PARAM(X) SerializerContext.put( TO_STRING( X ), X )
#define PUT_PARAM_ATTRIB(X, Y) SerializerContext.putAttribute( TO_STRING( X ), TO_STRING( Y ), X.Y )

    class IXMLSerializable
    {
        public:
        virtual ~IXMLSerializable() = default;

        protected:
        friend bool loadFromXML( IXMLSerializable& object, const ResourcePath& filePath, const char* fileName );
        friend bool saveToXML( const IXMLSerializable& object, const ResourcePath& filePath, const char* fileName );

        virtual bool fromXML( const ResourcePath& xmlFilePath, const char* fileName ) = 0;
        virtual bool toXML( const ResourcePath& xmlFilePath, const char* fileName ) const = 0;

        detail::SerializerContext SerializerContext;
    };

    bool loadFromXML( IXMLSerializable& object, const ResourcePath& filePath, const char* fileName );
    bool saveToXML( const IXMLSerializable& object, const ResourcePath& filePath, const char* fileName );

    // Text is kept as written. On failure the error is logged once and the document is left unchanged.
    [[nodiscard]] bool readXML( const ResourcePath& path, Document& documentOut );
    [[nodiscard]] bool writeXML( const ResourcePath& path, const Document& document );

    // An XML file built in memory, to be written later (possibly on another thread).
    struct FileSnapshot
    {
        enum class Backup : U8
        {
            NONE,
            // Copy _backupSource to "<_backupSource>.bak" first. A missing or empty source is fine; any other
            // copy error skips the write.
            IF_PRESENT,
            // Write only after _backupSource was copied to "<_backupSource>.bak".
            REQUIRED_TO_WRITE
        };

        Document _document;
        ResourcePath _folder;
        string _fileName;
        string _backupSource;
        string _progressMessage;
        /// The scene graph node in the file, or -1
        I64 _nodeGUID{ -1 };
        /// TransformEdit::FileID of the transform in the file, or 0 without one
        U64 _transformFileID{ 0u };
        Backup _backup{ Backup::NONE };
        bool _transformEdited{ false }; ///< The node's file does not have this transform yet
    };

    /// A scene graph node whose file was written, for it or for another node with the same file name
    struct WrittenNode
    {
        I64 _guid{ -1 };
        /// FileSnapshot::_transformFileID of what the file has now. If several nodes have the same file name, the last write wins
        U64 _transformFileID{ 0u };

        [[nodiscard]] bool operator==( const WrittenNode& ) const = default;
    };

    struct SaveSnapshot
    {
        vector<ResourcePath> _directories;
        vector<FileSnapshot> _files;
        /// The nodes whose files writeSnapshot has written, sorted by GUID. A skipped file does not count. Outlives the
        /// snapshot for whoever collected it. Read it only after the write ended
        std::shared_ptr<vector<WrittenNode>> _writtenNodes = std::make_shared<vector<WrittenNode>>();
    };

    enum class WriteResult : U8
    {
        /// A backup copy failed for another reason than a missing source, or a file could not be written
        FAILED = 0u,
        /// Every file was written, but one has the transform of another node with the same file name instead of an edited one
        EDIT_REPLACED,
        COMPLETE
    };

    // File I/O only; safe on any thread. Creates the directories, then writes the files in order, reporting each
    // non-empty progress message first. A file whose required backup source is missing is skipped.
    [[nodiscard]] WriteResult writeSnapshot( const SaveSnapshot& snapshot, const DELEGATE<void, std::string_view>& msgCallback );
    /// Child Functions
    void loadDefaultKeyBindings( const ResourcePath& file, const Scene* scene );
    void loadMusicPlaylist( const ResourcePath& scenePath, const Str<64>& fileName, Scene* scene, [[maybe_unused]] const Configuration& config );

    struct SceneNode
    {
        Str<64> name;
        U64 typeHash = 0u;

        vector<SceneNode> children;
        std::shared_ptr<const FileSnapshot> snapshot; ///< Load from here instead of from the node's file
        /// How many earlier siblings have the same name and the same generated mark
        U32 sameNameIndex = 0u;
        /// Saved from a node its parent's scene node generates (a model's transform hierarchy): it restores that node
        /// and never creates one
        bool generated = false;
    };

    void ReadSceneNode( const Node& node, SceneNode& nodeOut );

}  // namespace XML
}  // namespace Divide

#endif //DVD_XML_PARSER_H_
