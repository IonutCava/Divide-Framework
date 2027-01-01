// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/StartupLaunch.h"
#include "Headers/Configuration.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/XMLNode.h"
#include "Platform/File/Headers/FileManagement.h"

#include <algorithm>

namespace Divide::StartupLaunch
{
    namespace
    {
        constexpr std::string_view SCENES_FOLDER = "Scenes";

        [[nodiscard]] bool ReadValue( const std::string_view value, const std::string_view flag, std::optional<std::string>& target, std::string& errorOut )
        {
            if ( target.has_value() )
            {
                errorOut = std::string{ "Duplicate " } + std::string{ flag } + " argument";
                return false;
            }

            if ( value.empty() )
            {
                errorOut = std::string{ flag } + " requires a non-empty name";
                return false;
            }
            if ( value.size() > MAX_NAME_BYTES )
            {
                errorOut = std::string{ flag } + " name is longer than " + std::to_string( MAX_NAME_BYTES ) + " bytes";
                return false;
            }

            target = std::string{ value };
            return true;
        }

        [[nodiscard]] std::optional<size_t> FindExact( const std::span<const std::string_view> names, const std::string_view name ) noexcept
        {
            const auto it = std::ranges::find( names, name );
            return it == names.end() ? std::nullopt : std::optional<size_t>{ static_cast<size_t>( it - names.begin() ) };
        }
    }

    bool ParseOptions( const std::span<const std::string_view> arguments, Options& optionsOut, std::string& errorOut )
    {
        Options options{};

        for ( const std::string_view argument : arguments )
        {
            const auto project = Util::MatchCommandLineArgument( argument, PROJECT_ARGUMENT.substr( 2u, PROJECT_ARGUMENT.size() - 3u ) );
            const auto scene = Util::MatchCommandLineArgument( argument, SCENE_ARGUMENT.substr( 2u, SCENE_ARGUMENT.size() - 3u ) );
            if ( project._kind == Util::CommandLineArgumentKind::FLAG || scene._kind == Util::CommandLineArgumentKind::FLAG )
            {
                errorOut = std::string{ argument } + " requires =<name> in the same argument";
                return false;
            }
            if ( project._kind == Util::CommandLineArgumentKind::VALUE )
            {
                if ( !ReadValue( project._value, PROJECT_ARGUMENT.substr( 0u, PROJECT_ARGUMENT.size() - 1u ), options._project, errorOut ) )
                {
                    return false;
                }
            }
            else if ( scene._kind == Util::CommandLineArgumentKind::VALUE )
            {
                if ( !ReadValue( scene._value, SCENE_ARGUMENT.substr( 0u, SCENE_ARGUMENT.size() - 1u ), options._scene, errorOut ) )
                {
                    return false;
                }
            }
            else
            {
                const bool enable = Util::MatchCommandLineArgument( argument, ENABLE_EDITOR_ARGUMENT.substr( 2u ) )._kind == Util::CommandLineArgumentKind::FLAG;
                const bool disable = Util::MatchCommandLineArgument( argument, DISABLE_EDITOR_ARGUMENT.substr( 2u ) )._kind == Util::CommandLineArgumentKind::FLAG;
                if ( enable || disable )
                {
                    const EditorOverride requested = enable ? EditorOverride::ENABLE : EditorOverride::DISABLE;
                    if ( options._editor != EditorOverride::UNSPECIFIED )
                    {
                        errorOut = options._editor == requested
                            ? "Duplicate editor mode argument"
                            : "--enableEditor and --disableEditor cannot be combined";
                        return false;
                    }
                    options._editor = requested;
                }
            }
        }

        if ( options._scene.has_value() && !options._project.has_value() )
        {
            errorOut = "--scene requires --project";
            return false;
        }

        optionsOut = std::move( options );
        return true;
    }

    bool ParseOptions( const int argc, char** argv, Options& optionsOut, std::string& errorOut )
    {
        std::vector<std::string_view> arguments;
        for ( int i = 1; i < argc; ++i )
        {
            if ( argv[i] != nullptr )
            {
                arguments.emplace_back( argv[i] );
            }
        }
        return ParseOptions( arguments, optionsOut, errorOut );
    }

    bool ApplySmokeSelection( Options& options, const std::string_view smokeProject, const std::string_view smokeScene,
                              std::string& warningOut, std::string& errorOut )
    {
        if ( !smokeProject.empty() )
        {
            if ( options._project.has_value() && *options._project != smokeProject )
            {
                if ( options._scene.has_value() )
                {
                    errorOut = "--scene belongs to project [ " + *options._project + " ] but --smokeProject selects [ " + std::string{ smokeProject } + " ]";
                    return false;
                }
                warningOut = "--smokeProject [ " + std::string{ smokeProject } + " ] takes precedence over --project [ " + *options._project + " ]";
            }
            options._project = std::string{ smokeProject };
        }

        if ( !smokeScene.empty() )
        {
            if ( options._scene.has_value() && *options._scene != smokeScene )
            {
                errorOut = "--scene [ " + *options._scene + " ] conflicts with --smokeScene [ " + std::string{ smokeScene } + " ]";
                return false;
            }
            options._scene = std::string{ smokeScene };
        }

        return true;
    }

    TargetChoice ChooseProject( const std::optional<std::string>& requested, const std::span<const std::string_view> available, Configuration& config )
    {
        TargetChoice choice;
        if ( available.empty() )
        {
            choice._error = "No projects are available";
            return choice;
        }

        if ( requested.has_value() )
        {
            choice._index = FindExact( available, *requested );
            if ( !choice._index.has_value() )
            {
                choice._error = "Project [ " + *requested + " ] was not found";
            }
            return choice;
        }

        choice._index = FindExact( available, config.startupProject );
        if ( !choice._index.has_value() )
        {
            choice._index = 0u;
            Console::warnfn( LOCALE_STR( "WARN_PROJECT_NOT_FOUND" ), config.startupProject, available.front() );
            config.startupProject.assign( available.front().data(), available.front().size() );
        }
        return choice;
    }

    TargetChoice ChooseScene( const std::optional<std::string>& requested, const std::span<const std::string_view> available,
                             const std::string_view configured, const std::string_view defaultScene )
    {
        TargetChoice choice;
        if ( available.empty() )
        {
            choice._error = "The project has no scenes";
            return choice;
        }

        if ( requested.has_value() )
        {
            choice._index = FindExact( available, *requested );
            if ( !choice._index.has_value() )
            {
                choice._error = "Scene [ " + *requested + " ] was not found";
            }
            return choice;
        }

        choice._index = FindExact( available, configured );
        if ( !choice._index.has_value() )
        {
            choice._index = FindExact( available, defaultScene );
        }
        if ( !choice._index.has_value() )
        {
            choice._index = 0u;
        }
        return choice;
    }

    std::vector<std::string> BuildArguments( const LaunchRequest& request )
    {
        return {
            std::string{ PROJECT_ARGUMENT } + request._project,
            std::string{ SCENE_ARGUMENT } + request._scene,
            std::string{ request._editorMode ? ENABLE_EDITOR_ARGUMENT : DISABLE_EDITOR_ARGUMENT }
        };
    }

    std::string Utf8Name( const std::filesystem::path& path )
    {
        const std::u8string name = path.u8string();
        return std::string{ reinterpret_cast<const char*>( name.data() ), name.size() };
    }

    namespace
    {
        template<typename Visitor>
        void VisitContent( const std::filesystem::path& root, std::string& errorOut, Visitor visit )
        {
            const auto report = [&]( const std::string& message )
            {
                if ( !errorOut.empty() )
                {
                    errorOut += '\n';
                }
                errorOut += message;
            };

            vector<DirectoryEntry> entries;
            const FileError listError = listDirectory( ResourcePath{ root }, false, entries );
            for ( const DirectoryEntry& entry : entries )
            {
                const std::filesystem::path& name = entry._path.fileSystemPath();
                if ( name == Config::DELETED_FOLDER_NAME )
                {
                    continue;
                }

                if ( entry._type == FileSystemEntryType::NONE || entry._type == FileSystemEntryType::UNKNOWN )
                {
                    report( Utf8Name( name ) + ": cannot read the entry's type" );
                }
                else
                {
                    visit( name, entry._type, report );
                }
            }
            if ( listError != FileError::NONE )
            {
                report( "Cannot list " + Utf8Name( root ) + ": " + Names::fileError[to_base( listError )] );
            }
        }
    }

    std::vector<std::string> ListFolderNames( const std::filesystem::path& root, std::string& errorOut )
    {
        std::vector<std::string> names;
        VisitContent( root, errorOut, [&]( const auto& name, const FileSystemEntryType type, const auto& )
        {
            if ( type == FileSystemEntryType::DIRECTORY )
            {
                names.emplace_back( Utf8Name( name ) );
            }
        } );
        return names;
    }

    std::string ReadIconPath( const XML::Node config )
    {
        constexpr std::string_view WHITESPACE = " \t\r\n";
        const std::string_view text = config.child( "Icon" ).text();
        const size_t first = text.find_first_not_of( WHITESPACE );
        if ( first == std::string_view::npos )
        {
            return {};
        }
        return std::string{ text.substr( first, text.find_last_not_of( WHITESPACE ) - first + 1u ) };
    }

    void WriteIconPath( const XML::Node config, const std::string_view path )
    {
        if ( !path.empty() )
        {
            config.ensureChild( "Icon" ).setText( path );
        }
    }

    SceneDiscovery DiscoverScenes( const std::filesystem::path& projectRoot )
    {
        SceneDiscovery result;
        const std::filesystem::path scenesRoot = projectRoot / SCENES_FOLDER;
        VisitContent( scenesRoot, result._error, [&]( const std::filesystem::path& folderName, const FileSystemEntryType type, const auto& report )
        {
            if ( type != FileSystemEntryType::DIRECTORY )
            {
                if ( type == FileSystemEntryType::FILE && folderName.extension() == ".xml" && folderName.stem() != Config::DELETED_FOLDER_NAME )
                {
                    if ( !pathExists( ResourcePath{ scenesRoot / folderName.stem() } ) )
                    {
                        report( "No matching scene folder for " + Utf8Name( folderName ) );
                    }
                }
                return;
            }
            SceneCandidate scene;
            scene._name = Utf8Name( folderName );

            std::filesystem::path xmlName = folderName;
            xmlName += ".xml";
            FileSystemEntryType xmlType = FileSystemEntryType::NONE;
            const FileError xmlError = getEntryType( ResourcePath{ scenesRoot / xmlName }, xmlType );
            const bool hasXml = xmlError == FileError::NONE && xmlType == FileSystemEntryType::FILE;

            if ( scene._name.size() > MAX_NAME_BYTES )
            {
                scene._issue = "Name is longer than " + std::to_string( MAX_NAME_BYTES ) + " bytes";
            }
            else if ( !hasXml )
            {
                scene._issue = xmlError != FileError::NONE ? "Cannot read " + Utf8Name( xmlName ) + ": " + Names::fileError[to_base( xmlError )] : "Missing " + Utf8Name( xmlName );
            }
            else if ( fileIsEmpty( ResourcePath{ scenesRoot / xmlName } ) )
            {
                scene._issue = Utf8Name( xmlName ) + " is empty";
            }
            else
            {
                scene._launchable = true;
            }

            result._scenes.emplace_back( std::move( scene ) );
        } );

        std::ranges::sort( result._scenes, []( const SceneCandidate& lhs, const SceneCandidate& rhs )
        {
            return lhs._name < rhs._name;
        } );

        return result;
    }
}
