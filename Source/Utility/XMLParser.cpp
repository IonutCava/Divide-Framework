// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/XMLParser.h"

#include "Core/Headers/Configuration.h"
#include "Geometry/Material/Headers/Material.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Scenes/Headers/SceneInput.h"
#include "Utility/Headers/Localization.h"

#include <SDL3/SDL_gamepad.h>

namespace Divide::XML {

bool loadFromXML(IXMLSerializable& object, const ResourcePath& filePath, const char* fileName )
{
    return object.fromXML(filePath, fileName);
}

bool saveToXML(const IXMLSerializable& object, const ResourcePath& filePath, const char* fileName )
{
    return object.toXML(filePath, fileName);
}

namespace detail
{
    Node FindMemberPath( const Node& parent, std::string_view memberPath ) noexcept
    {
        Node node = parent;
        while ( node.valid() && !memberPath.empty() )
        {
            const size_t separator = memberPath.find( '.' );
            node = node.child( memberPath.substr( 0u, separator ) );
            memberPath = separator == std::string_view::npos ? std::string_view{} : memberPath.substr( separator + 1u );
        }
        return node;
    }

    Node EnsureMemberPath( const Node& parent, std::string_view memberPath )
    {
        Node node = parent;
        while ( node.valid() && !memberPath.empty() )
        {
            const size_t separator = memberPath.find( '.' );
            node = node.ensureChild( memberPath.substr( 0u, separator ) );
            memberPath = separator == std::string_view::npos ? std::string_view{} : memberPath.substr( separator + 1u );
        }
        return node;
    }

    Node SerializerContext::rootNode() const noexcept
    {
        return _document.root().child( _rootNodeName );
    }

    bool SerializerContext::read(const ResourcePath& filePath, const char* fileName, const std::string_view rootNodeName)
    {
        _filePath = filePath;
        _fileName = fileName;
        _rootNodeName.assign( rootNodeName.data(), rootNodeName.size() );

        const ResourcePath loadPath = filePath / fileName;

        if (!fileExists( loadPath ) || fileIsEmpty( loadPath ))
        {
            const FileNameAndPath data = splitPathToNameAndLocation( loadPath );
            const FileError backupReturnCode = copyFile( data._path, (data._fileName + ".bak"), data._path, data._fileName, true);
            if (backupReturnCode != FileError::NONE &&
                backupReturnCode != FileError::FILE_NOT_FOUND &&
                backupReturnCode != FileError::FILE_EMPTY)
            {
                Console::errorfn(LOCALE_STR( "ERROR_XML_FAILED_RESTORE_XML_BACKUP" ), loadPath, Names::fileError[to_base(backupReturnCode)]);
            }
        }

        return _document.load( loadPath, Whitespace::TRIM ) && rootNode().valid();
    }

    bool SerializerContext::readOverrides( const ResourcePath& directory, const char* fileName )
    {
        _document.clear();
        const auto load = [this]( const ResourcePath& path )
        {
            return fileExists( path ) && _document.load( path, Whitespace::TRIM ) && rootNode().valid();
        };
        if ( load( directory / fileName ) )
        {
            return true;
        }

        const string backup = string{ fileName } + ".bak";
        if ( load( directory / backup ) )
        {
            // Restore only a verified backup. Never rotate a broken primary over the last valid copy.
            return copyFile( directory, backup, directory, fileName, true ) == FileError::NONE;
        }
        _document.clear();
        return !fileExists( directory / fileName ) && !fileExists( directory / backup );
    }

    bool SerializerContext::write( const ResourcePath& filePath, const char* fileName ) const
    {
        const ResourcePath savePath = filePath / fileName;

        if (fileExists(savePath))
        {
            const auto[file, path] = splitPathToNameAndLocation(savePath);

            const FileError backupReturnCode = copyFile(path, file, path, (file + ".bak"), true);
            if ( backupReturnCode != FileError::NONE )
            {
                Console::errorfn( LOCALE_STR( "ERROR_XML_FAILED_BACK_UP_XML_FILE" ), savePath, Names::fileError[to_base( backupReturnCode )] );
                if ( _defaults )
                {
                    return false;
                }
            }
        }
        else if (!createFile(savePath, true))
        {
            return false;
        }

        return _document.save( savePath, Indent::TAB );
    }
}

static void PopulatePressRelease(const Node& binding, PressReleaseActions::Entry& entryOut)
{
    static vector<std::string> modifiersOut, actionsUpOut, actionsDownOut;

    entryOut.clear();
    modifiersOut.resize(0);
    actionsUpOut.resize(0);
    actionsDownOut.resize(0);

    U16 id = 0;

    const std::string modifiers{ binding.attribute("modifier").value_or("") };
    if (!modifiers.empty())
    {
        Util::Split<vector<std::string>, std::string>(modifiers.c_str(), ',', modifiersOut);
        for (const auto& it : modifiersOut)
        {
            for (U8 i = 0; i < to_base(PressReleaseActions::Modifier::COUNT); ++i)
            {
                if (it == PressReleaseActions::s_modifierNames[i])
                {
                    entryOut.modifiers().insert(PressReleaseActions::s_modifierMappings[i]);
                    break;
                }
            }
        }
    }

    const std::string actionsUp{ binding.attribute("actionUp").value_or("") };
    if (!actionsUp.empty())
    {
        Util::Split<vector<std::string>, std::string>(actionsUp.c_str(), ',', actionsUpOut);
        for (const auto& it : actionsUpOut)
        {
            if (!it.empty() && ParseValue(it, id))
            {
                entryOut.releaseIDs().insert(id);
            }
        }
    }

    const std::string actionsDown{ binding.attribute("actionDown").value_or("") };
    if (!actionsDown.empty())
    {
        Util::Split<vector<std::string>, std::string>(actionsDown.c_str(), ',', actionsDownOut);
        for (const auto& it : actionsDownOut)
        {
            if (!it.empty() && ParseValue(it, id))
            {
                entryOut.pressIDs().insert(id);
            }
        }
    }
}

void loadDefaultKeyBindings(const ResourcePath& file, const Scene* scene) {
    Document document;
    Console::printfn(LOCALE_STR("XML_LOAD_DEFAULT_KEY_BINDINGS"), file);
    if (!readXML(file, document))
    {
        return;
    }

    const Node root = document.root();
    for (const Node action : root.child("actions").children())
    {
        scene->input()->actionList().getInputAction(action.attribute<U16>("id", 0)).displayName(string{ action.attribute("name").value_or("") }.c_str());
    }

    PressReleaseActions::Entry entry = {};
    for (const Node key : root.child("keys").children())
    {
        PopulatePressRelease(key, entry);

        const Input::KeyCode keyCode = Input::KeyCodeByName(Util::Trim(std::string{ key.text() }).c_str());
        scene->input()->addKeyMapping(keyCode, entry);
    }

    for (const Node button : root.child("mouseButtons").children())
    {
        PopulatePressRelease(button, entry);

        const Input::MouseButton btn = Input::mouseButtonByName(Util::Trim(std::string{ button.text() }).c_str());

        scene->input()->addMouseMapping(btn, entry);
    }

    const Node joystickButtons = root.child("joystickButtons");
    for (U32 i = 0 ; i < to_base(Input::Joystick::COUNT); ++i) {
        const Input::Joystick joystick = static_cast<Input::Joystick>(i);
        const std::string joystickName = "joystick" + std::to_string(i + 1);

        for (const Node button : joystickButtons.child(joystickName).children())
        {
            PopulatePressRelease(button, entry);

            const auto[element, index] = Input::joystickElementByName(Util::Trim(std::string{ button.text() }).c_str());

            // AXIS stands for every axis. The bound action tells them apart.
            const U32 axisCount = element == Input::JoystickElementType::AXIS_MOVE ? to_U32(SDL_GAMEPAD_AXIS_COUNT) : 1u;
            for (U32 axis = 0u; axis < axisCount; ++axis)
            {
                scene->input()->addJoystickMapping(joystick, element, index + axis, entry);
            }
        }
    }
}

void loadMusicPlaylist(const ResourcePath& scenePath, const Str<64>& fileName, Scene* scene, [[maybe_unused]] const Configuration& config)
{
    const ResourcePath file = scenePath / fileName;

    if (!fileExists(file))
    {
        return;
    }

    Console::printfn(LOCALE_STR("XML_LOAD_MUSIC"), file);

    Document document;
    if (!readXML(file, document))
    {
        return;
    }

    for (const Node theme : document.root().child("backgroundThemes").children())
    {
        scene->addMusic(MusicType::TYPE_BACKGROUND,
                        string{ theme.attribute("name").value_or("") }.c_str(),
                        Paths::g_musicLocation / string{ theme.attribute("src").value_or("") } );
    }
}

bool writeXML(const ResourcePath& path, const Document& document)
{
    return document.save(path, Indent::FOUR_SPACES);
}

WriteResult writeSnapshot( const SaveSnapshot& snapshot, const DELEGATE<void, std::string_view>& msgCallback )
{
    for ( const ResourcePath& directory : snapshot._directories )
    {
        if ( createDirectory( directory ) != FileError::NONE )
        {
            NOP();
        }
    }

    vector<WrittenNode>& writtenNodes = *snapshot._writtenNodes;
    writtenNodes.clear();
    // The file of each node in writtenNodes, and what each file has now
    vector<std::pair<U64, const FileSnapshot*>> nodeFiles;
    hashMap<U64, const FileSnapshot*> fileContents;

    WriteResult ret = WriteResult::COMPLETE;
    for ( const FileSnapshot& file : snapshot._files )
    {
        if ( msgCallback && !file._progressMessage.empty() )
        {
            msgCallback( file._progressMessage );
        }

        if ( file._backup != FileSnapshot::Backup::NONE )
        {
            const FileError backupError = copyFile( file._folder, file._backupSource, file._folder, file._backupSource + ".bak", true );
            if ( file._backup == FileSnapshot::Backup::REQUIRED_TO_WRITE && backupError != FileError::NONE )
            {
                continue;
            }
            if ( backupError != FileError::NONE && backupError != FileError::FILE_NOT_FOUND && backupError != FileError::FILE_EMPTY )
            {
                ret = WriteResult::FAILED;
                if constexpr ( !Config::Build::IS_SHIPPING_BUILD )
                {
                    DIVIDE_UNEXPECTED_CALL();
                }
                continue;
            }
        }

        const ResourcePath path = file._folder / file._fileName;
        const bool written = writeXML( path, file._document );
        if ( !written )
        {
            ret = WriteResult::FAILED;
        }
        if ( file._nodeGUID != -1 )
        {
            const U64 fileHash = filePathKey( path.string() );
            // After a failed write nobody knows what the file has
            fileContents[fileHash] = written ? &file : nullptr;
            writtenNodes.push_back( { ._guid = file._nodeGUID } );
            nodeFiles.emplace_back( fileHash, &file );
        }
    }

    size_t sharedCount = 0u;
    const FileSnapshot* sharedFile = nullptr;
    for ( size_t i = 0u; i < writtenNodes.size(); ++i )
    {
        WrittenNode& node = writtenNodes[i];
        const auto [fileHash, ownContent] = nodeFiles[i];
        const FileSnapshot* content = fileContents[fileHash];
        if ( content == nullptr )
        {
            node._guid = -1;
            continue;
        }
        node._transformFileID = content->_transformFileID;
        if ( content->_nodeGUID != node._guid )
        {
            ++sharedCount;
            sharedFile = content;
            if ( ownContent->_transformEdited && ownContent->_transformFileID != content->_transformFileID )
            {
                ret = std::min( ret, WriteResult::EDIT_REPLACED );
            }
        }
    }
    if ( sharedFile != nullptr )
    {
        Console::warnfn( LOCALE_STR( "WARN_XML_SHARED_NODE_FILES" ), sharedCount, sharedFile->_fileName );
    }
    dvd_erase_if( writtenNodes, []( const WrittenNode& node ) { return node._guid == -1; } );

    std::ranges::sort( writtenNodes, {}, &WrittenNode::_guid );
    return ret;
}

bool readXML(const ResourcePath& path, Document& documentOut)
{
    return documentOut.load(path, Whitespace::KEEP);
}

void ReadSceneNode( const Node& node, SceneNode& nodeOut )
{
    if ( const std::optional<std::string_view> name = node.attribute( "name" ) )
    {
        nodeOut.name = *name;
    }
    if ( const std::optional<std::string_view> type = node.attribute( "type" ) )
    {
        nodeOut.typeHash = _ID( *type );
    }
    nodeOut.generated = node.attribute<bool>( "generated", false );

    for ( const Node childNode : node.children( "node" ) )
    {
        SceneNode& child = nodeOut.children.emplace_back();
        ReadSceneNode( childNode, child );

        for ( size_t i = 0u; i + 1u < nodeOut.children.size(); ++i )
        {
            // Generated entries index only the parent's generated children (SceneGraphNode::findGeneratedChild)
            if ( nodeOut.children[i].generated == child.generated && nodeOut.children[i].name == child.name )
            {
                ++child.sameNameIndex;
            }
        }
    }
}
}  // namespace Divide::XML
