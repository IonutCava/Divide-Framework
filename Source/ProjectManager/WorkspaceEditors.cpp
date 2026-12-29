// Copyright (c) 2026 DIVIDE-Studio

#include "WorkspaceEditors.h"
#include "Core/Headers/StartupLaunch.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"

#include <SDL3/SDL_stdinc.h>
#include <charconv>
#include <IconsForkAwesome.h>

namespace Divide::Launcher
{
    namespace
    {
        using Path = std::filesystem::path;

        struct EditorCandidate
        {
            const char* _name;
            const char* _command;
            const char* _installPath;
            bool _newWindow = false;
        };

        constexpr EditorCandidate EDITORS[] = {
#if defined(IS_WINDOWS_BUILD)
            { "VS Code", "Code.exe", "Microsoft VS Code/Code.exe", true },
            { "VS Code Insiders", "code-insiders.exe", "Microsoft VS Code Insiders/Code - Insiders.exe", true },
            { "Visual Studio", "devenv.exe", nullptr },
            { "Cursor", "Cursor.exe", "cursor/Cursor.exe", true },
            { "VSCodium", "VSCodium.exe", "VSCodium/VSCodium.exe", true },
            { "Zed", "zed.exe", "Zed/zed.exe" },
            { "Sublime Text", "sublime_text.exe", "Sublime Text/sublime_text.exe" },
            { "CLion", "clion64.exe", nullptr },
#elif defined(IS_MACOS_BUILD)
            { "VS Code", "code", "Visual Studio Code.app/Contents/Resources/app/bin/code", true },
            { "VS Code Insiders", "code-insiders", "Visual Studio Code - Insiders.app/Contents/Resources/app/bin/code-insiders", true },
            { "Cursor", "cursor", "Cursor.app/Contents/Resources/app/bin/cursor", true },
            { "VSCodium", "codium", "VSCodium.app/Contents/Resources/app/bin/codium", true },
            { "Zed", "zed", "Zed.app/Contents/MacOS/cli" },
            { "Sublime Text", "subl", "Sublime Text.app/Contents/SharedSupport/bin/subl" },
            { "CLion", "clion", "CLion.app/Contents/MacOS/clion" },
#else
            { "VS Code", "code", nullptr, true },
            { "VS Code Insiders", "code-insiders", nullptr, true },
            { "Cursor", "cursor", nullptr, true },
            { "VSCodium", "codium", nullptr, true },
            { "Zed", "zed", nullptr },
            { "Sublime Text", "subl", nullptr },
            { "CLion", "clion", nullptr },
            { "Kate", "kate", nullptr },
#endif
        };

#if defined(IS_WINDOWS_BUILD)
        [[nodiscard]] Path FindVersionedInstall( const Path& root, const EditorCandidate& editor )
        {
            const bool visualStudio = std::string_view{ editor._command } == "devenv.exe";
            const Path base = root / ( visualStudio ? "Microsoft Visual Studio" : "JetBrains" );
            vector<DirectoryEntry> versions;
            if ( listDirectory( ResourcePath{ base }, false, versions ) != FileError::NONE )
            {
                return {};
            }
            // Newest first. Folder names start with a version, such as "18", "2022" or "CLion 2025.1".
            const auto version = []( const DirectoryEntry& entry )
            {
                const std::string name = StartupLaunch::Utf8Name( entry._path.fileSystemPath() );
                const size_t first     = name.find_first_of( "0123456789" );
                D64 value              = 0.;
                if ( first != std::string::npos )
                {
                    std::from_chars( name.data() + first, name.data() + name.size(), value );
                }
                // Visual Studio moved from years to product versions: 18 is newer than 2022.
                return value < 1000. ? value + 10000. : value;
            };
            std::ranges::sort( versions, [&version]( const DirectoryEntry& lhs, const DirectoryEntry& rhs )
            {
                return version( lhs ) > version( rhs );
            } );
            for ( const DirectoryEntry& version : versions )
            {
                const Path directory = base / version._path.fileSystemPath();
                if ( visualStudio )
                {
                    for ( const char* edition : { "Community", "Professional", "Enterprise", "Preview" } )
                    {
                        const Path executable = directory / edition / "Common7/IDE/devenv.exe";
                        if ( fileIsExecutable( ResourcePath{ executable } ) )
                        {
                            return executable;
                        }
                    }
                }
                else
                {
                    const Path executable = directory / "bin/clion64.exe";
                    if ( fileIsExecutable( ResourcePath{ executable } ) )
                    {
                        return executable;
                    }
                }
            }
            return {};
        }
#endif

        [[nodiscard]] Path EnvironmentPath( const char* name )
        {
            const char* value = SDL_getenv( name );
            // SDL returns UTF-8 in char; the path constructor needs char8_t to skip the system code page.
            return value == nullptr ? Path{} : Path{ reinterpret_cast<const char8_t*>( value ) };
        }

        [[nodiscard]] std::vector<Path> SearchDirectories()
        {
            std::vector<Path> directories;
            const Path paths = EnvironmentPath( "PATH" );
#if defined(IS_WINDOWS_BUILD)
            constexpr auto SEPARATOR = L';';
#else
            constexpr auto SEPARATOR = ':';
#endif
            std::basic_string_view<Path::value_type> remaining{ paths.native() };
            while ( !remaining.empty() )
            {
                const size_t end = remaining.find( SEPARATOR );
                auto part = remaining.substr( 0, end );
                if ( part.size() >= 2u && part.front() == '"' && part.back() == '"' )
                {
                    part = part.substr( 1u, part.size() - 2u );
                }
                const Path directory{ part };
                if ( directory.is_absolute() )
                {
                    directories.push_back( directory );
                }
                if ( end == remaining.npos )
                {
                    break;
                }
                remaining.remove_prefix( end + 1u );
            }
            return directories;
        }
    }

    std::vector<WorkspaceEditor> FindWorkspaceEditors()
    {
        std::vector<WorkspaceEditor> found;
        const auto directories = SearchDirectories();
        std::vector<Path> installs;
#if defined(IS_WINDOWS_BUILD)
        installs = { EnvironmentPath( "LOCALAPPDATA" ) / "Programs", EnvironmentPath( "ProgramFiles" ),
                     EnvironmentPath( "ProgramFiles(x86)" ) };
#elif defined(IS_MACOS_BUILD)
        installs = { EnvironmentPath( "HOME" ) / "Applications", "/Applications" };
#endif
        for ( const EditorCandidate& editor : EDITORS )
        {
            Path executable;
            for ( const Path& root : installs )
            {
                if ( !root.is_absolute() )
                {
                    continue;
                }
                if ( editor._installPath != nullptr )
                {
                    const Path candidate = root / editor._installPath;
                    if ( fileIsExecutable( ResourcePath{ candidate } ) )
                    {
                        executable = candidate;
                        break;
                    }
                }
#if defined(IS_WINDOWS_BUILD)
                else
                {
                    executable = FindVersionedInstall( root, editor );
                    if ( !executable.empty() )
                    {
                        break;
                    }
                }
#endif
            }
            if ( executable.empty() )
            {
                for ( const Path& directory : directories )
                {
                    const Path candidate = directory / editor._command;
                    if ( fileIsExecutable( ResourcePath{ candidate } ) )
                    {
                        executable = candidate;
                        break;
                    }
#if defined(IS_WINDOWS_BUILD)
                    // VS Code installers add a bin directory containing a wrapper to PATH.
                    if ( editor._newWindow && editor._installPath != nullptr )
                    {
                        const Path base = directory.filename() == "bin" ? directory.parent_path() : directory;
                        const Path application = base / Path{ editor._installPath }.filename();
                        if ( fileIsExecutable( ResourcePath{ application } ) )
                        {
                            executable = application;
                            break;
                        }
                    }
#endif
                }
            }
            if ( !executable.empty() )
            {
                std::string formattedLabel;
                if ( Locale::IsInitialized() )
                {
                    try
                    {
                        formattedLabel = fmt::format( fmt::runtime( Locale::Get( _ID( "PM_BUTTON_OPEN_EDITOR" ), false, "Open {}" ) ), editor._name );
                    }
                    catch ( const fmt::format_error& )
                    {
                        formattedLabel = fmt::format( "Open {}", editor._name );
                    }
                }
                else
                {
                    formattedLabel = fmt::format( "Open {}", editor._name );
                }
                const std::string buttonLabel = fmt::format( ICON_FK_CODE "  {}", formattedLabel );
                found.push_back( { editor._name,
                                   buttonLabel,
                                   std::move( executable ),
                                   editor._newWindow } );
            }
        }
        return found;
    }
}
