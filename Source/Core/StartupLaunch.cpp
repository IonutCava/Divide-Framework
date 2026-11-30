// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/StartupLaunch.h"
#include "Headers/Configuration.h"
#include "Utility/Headers/Localization.h"

#include <algorithm>
#include <cctype>

namespace Divide::StartupLaunch
{
    namespace
    {
        constexpr std::string_view SCENES_FOLDER = "Scenes";

        [[nodiscard]] bool EqualsIgnoreAsciiCase( const std::string_view lhs, const std::string_view rhs ) noexcept
        {
            return std::ranges::equal( lhs, rhs, []( const char a, const char b ) noexcept
            {
                return std::tolower( static_cast<unsigned char>( a ) ) == std::tolower( static_cast<unsigned char>( b ) );
            } );
        }

        [[nodiscard]] bool StartsWithIgnoreAsciiCase( const std::string_view text, const std::string_view prefix ) noexcept
        {
            return text.size() >= prefix.size() && EqualsIgnoreAsciiCase( text.substr( 0u, prefix.size() ), prefix );
        }

        [[nodiscard]] bool ReadValue( const std::string_view argument, const std::string_view prefix, std::optional<std::string>& target, std::string& errorOut )
        {
            const std::string_view flag = prefix.substr( 0u, prefix.size() - 1u );
            if ( target.has_value() )
            {
                errorOut = std::string{ "Duplicate " } + std::string{ flag } + " argument";
                return false;
            }

            const std::string_view value = argument.substr( prefix.size() );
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
            if ( EqualsIgnoreAsciiCase( argument, "--project" ) || EqualsIgnoreAsciiCase( argument, "--scene" ) )
            {
                errorOut = std::string{ argument } + " requires =<name> in the same argument";
                return false;
            }
            if ( StartsWithIgnoreAsciiCase( argument, PROJECT_ARGUMENT ) )
            {
                if ( !ReadValue( argument, PROJECT_ARGUMENT, options._project, errorOut ) )
                {
                    return false;
                }
            }
            else if ( StartsWithIgnoreAsciiCase( argument, SCENE_ARGUMENT ) )
            {
                if ( !ReadValue( argument, SCENE_ARGUMENT, options._scene, errorOut ) )
                {
                    return false;
                }
            }
            else if ( EqualsIgnoreAsciiCase( argument, ENABLE_EDITOR_ARGUMENT ) || EqualsIgnoreAsciiCase( argument, DISABLE_EDITOR_ARGUMENT ) )
            {
                const EditorOverride requested = EqualsIgnoreAsciiCase( argument, ENABLE_EDITOR_ARGUMENT ) ? EditorOverride::ENABLE : EditorOverride::DISABLE;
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
        namespace fs = std::filesystem;

        template<typename Visitor>
        void VisitContent( const fs::path& root, std::string& errorOut, Visitor visit )
        {
            const auto report = [&]( const std::string& message )
            {
                if ( !errorOut.empty() )
                {
                    errorOut += '\n';
                }
                errorOut += message;
            };

            std::error_code ec;
            for ( fs::directory_iterator it{ root, ec }, end; it != end; it.increment( ec ) )
            {
                try
                {
                    const fs::path name = it->path().filename();
                    if ( name != Config::DELETED_FOLDER_NAME )
                    {
                        std::error_code entryError;
                        const fs::file_status status = it->status( entryError );
                        if ( entryError )
                        {
                            report( Utf8Name( name ) + ": " + entryError.message() );
                        }
                        else
                        {
                            visit( name, status, report );
                        }
                    }
                }
                catch ( const fs::filesystem_error& e )
                {
                    report( e.what() );
                }
            }
            if ( ec )
            {
                report( "Cannot list " + Utf8Name( root ) + ": " + ec.message() );
            }
        }
    }

    std::vector<std::string> ListFolderNames( const std::filesystem::path& root, std::string& errorOut )
    {
        std::vector<std::string> names;
        VisitContent( root, errorOut, [&]( const auto& name, const auto status, const auto& )
        {
            if ( fs::is_directory( status ) )
            {
                names.emplace_back( Utf8Name( name ) );
            }
        } );
        return names;
    }

    SceneDiscovery DiscoverScenes( const std::filesystem::path& projectRoot )
    {
        SceneDiscovery result;
        const fs::path scenesRoot = projectRoot / SCENES_FOLDER;
        VisitContent( scenesRoot, result._error, [&]( const fs::path& folderName, const fs::file_status status, const auto& report )
        {
            if ( !fs::is_directory( status ) )
            {
                if ( fs::is_regular_file( status ) && folderName.extension() == ".xml" && folderName.stem() != Config::DELETED_FOLDER_NAME )
                {
                    std::error_code ec;
                    if ( !fs::is_directory( scenesRoot / folderName.stem(), ec ) )
                    {
                        report( "No matching scene folder for " + Utf8Name( folderName ) );
                    }
                }
                return;
            }
            SceneCandidate scene;
            scene._name = Utf8Name( folderName );

            fs::path xmlName = folderName;
            xmlName += ".xml";
            std::error_code xmlEc;
            const bool hasXml = fs::is_regular_file( scenesRoot / xmlName, xmlEc );

            if ( scene._name.size() > MAX_NAME_BYTES )
            {
                scene._issue = "Name is longer than " + std::to_string( MAX_NAME_BYTES ) + " bytes";
            }
            else if ( !hasXml )
            {
                scene._issue = xmlEc ? "Cannot read " + Utf8Name( xmlName ) + ": " + xmlEc.message() : "Missing " + Utf8Name( xmlName );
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
