
#include "ProjectManager.h"
#include "SceneLaunch.h"
#include "WorkspaceEditors.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"


#include <cstdlib>
#include <cstdio>
#include <exception>
#include <memory>
#include <string.h>
#include <string_view>
#include <vector>


#include <SDL3_image/SDL_image.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_stdinc.h>
#include <fmt/core.h>


#include "Core/Headers/StartupLaunch.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/XMLNode.h"

#include "Editor/Headers/EditorAppearance.h"
#include "Editor/Widgets/Headers/ImGuiExtensions.h"
#include "Platform/Headers/WindowChrome.h"

#include <IconsForkAwesome.h>
#include <imgui_stdlib.h>

struct Image
{
    explicit Image( const std::filesystem::path& path, SDL_Renderer* renderer );

    const std::filesystem::path _path;
    std::unique_ptr<SDL_Texture, decltype( &SDL_DestroyTexture )> _texture{ nullptr, SDL_DestroyTexture };
    Divide::F32 _aspectRatio = 1.f;

    void drawFitted( const ImVec2& position, const ImVec2& bounds ) const;
};

using ImageDB = std::vector<std::unique_ptr<Image>>;

struct ProjectEntry
{
    std::string _name;
    std::filesystem::path _path;
    bool _isDefault{ false };
    const Image* _icon = nullptr;
    std::string _startupScene{ Divide::Config::DEFAULT_SCENE_NAME };
    std::vector<Divide::StartupLaunch::SceneCandidate> _scenes;
    std::string _sceneError;

    [[nodiscard]] const Divide::StartupLaunch::SceneCandidate* findScene( const std::string_view name ) const noexcept
    {
        for ( const Divide::StartupLaunch::SceneCandidate& scene : _scenes )
        {
            if ( scene._name == name )
            {
                return &scene;
            }
        }
        return nullptr;
    }

    [[nodiscard]] bool hasLaunchableScene() const noexcept
    {
        return std::ranges::any_of( _scenes, []( const Divide::StartupLaunch::SceneCandidate& scene ) noexcept { return scene._launchable; } );
    }

    // Mirrors the engine's startup scene choice: configured scene, then Default, then the first scene.
    [[nodiscard]] std::string defaultSceneName() const
    {
        for ( const std::string_view preferred : { std::string_view{ _startupScene }, std::string_view{ Divide::Config::DEFAULT_SCENE_NAME } } )
        {
            const Divide::StartupLaunch::SceneCandidate* scene = findScene( preferred );
            if ( scene != nullptr && scene->_launchable )
            {
                return scene->_name;
            }
        }
        for ( const Divide::StartupLaunch::SceneCandidate& scene : _scenes )
        {
            if ( scene._launchable )
            {
                return scene._name;
            }
        }
        return {};
    }
};

using ProjectDB = std::vector<ProjectEntry>;

[[nodiscard]] static const char* PmText( const Divide::U64 key, const char* fallback )
{
    return Divide::Locale::IsInitialized() ? Divide::Locale::Get( key, false, fallback ) : fallback;
}

template<typename... Args>
[[nodiscard]] static std::string PmFormat( const Divide::U64 key, const char* fallback, Args&&... args )
{
    const char* const fmtStr = PmText( key, fallback );
    try
    {
        return fmt::format( fmt::runtime( fmtStr ), std::forward<Args>( args )... );
    }
    catch ( const fmt::format_error& )
    {
        return fmt::format( fmt::runtime( fallback ), std::forward<Args>( args )... );
    }
}

#define PM_TEXT( KEY, FALLBACK ) PmText( ::Divide::_ID( KEY ), FALLBACK )
#define PM_FORMAT( KEY, FALLBACK, ... ) PmFormat( ::Divide::_ID( KEY ), FALLBACK, __VA_ARGS__ )

template<typename T>
static T* SDL_ASSERT( T* object)
{
    if (object == nullptr)
    {
        printf( "%s\n", PM_FORMAT( "PM_ERROR_SDL_GENERIC", "Generic SDL error: [ {} ]", SDL_GetError() ).c_str() );
        assert(false);
    }

    return object;
}

static void SDL_ASSERT( const bool condition )
{
    if ( !condition )
    {
        printf( "%s\n", PM_FORMAT( "PM_ERROR_SDL_GENERIC", "Generic SDL error: [ {} ]", SDL_GetError() ).c_str() );
        assert(false);
    }
}

using SurfacePtr = std::unique_ptr<SDL_Surface, decltype( &SDL_DestroySurface )>;

[[nodiscard]] static SurfacePtr LoadSurface( const std::filesystem::path& path )
{
    std::string bytes;
    const auto result = Divide::readFile( Divide::ResourcePath{ path }, Divide::FileType::BINARY, bytes );
    if ( result != Divide::FileError::NONE )
    {
        throw std::runtime_error( Divide::Names::fileError[Divide::to_base( result )] );
    }

    SurfacePtr surface( IMG_Load_IO( SDL_IOFromConstMem( bytes.data(), bytes.size() ), true ), SDL_DestroySurface );
    if ( surface == nullptr )
    {
        throw std::runtime_error( SDL_GetError() );
    }
    return surface;
}

Image::Image( const std::filesystem::path& path, SDL_Renderer* renderer )
    : _path( path )
{
    const SurfacePtr surface = LoadSurface( path );
    _texture.reset( SDL_CreateTextureFromSurface( renderer, surface.get() ) );
    if ( _texture == nullptr )
    {
        throw std::runtime_error( SDL_GetError() );
    }
    _aspectRatio = Divide::to_F32( surface->w ) / Divide::to_F32( surface->h );
}

void Image::drawFitted( const ImVec2& position, const ImVec2& bounds ) const
{
    const Divide::F32 width  = std::min( bounds.x, bounds.y * _aspectRatio );
    const Divide::F32 height = width / _aspectRatio;
    const ImVec2 start( position.x + ( bounds.x - width ) * 0.5f, position.y + ( bounds.y - height ) * 0.5f );
    // SDLRenderer3 uses the texture pointer as its ImGui texture ID.
    ImGui::GetWindowDrawList()->AddImage( reinterpret_cast<ImTextureID>( _texture.get() ),
                                          start,
                                          ImVec2( start.x + width, start.y + height ) );
}

static std::string g_globalMessage = "";
static std::filesystem::path g_projectPath;
static std::filesystem::path g_iconsPath;
constexpr const char* DIVIDE_LOGO = "divide.png";

#if !defined(IS_WINDOWS_BUILD)
static void SetWindowIcon( SDL_Window* window )
{
    try
    {
        // Centre the wide logo in the square slot used by desktop window managers.
        const SurfacePtr logo = LoadSurface( g_iconsPath / DIVIDE_LOGO );
        const auto side = std::max( logo->w, logo->h );
        SurfacePtr icon( SDL_CreateSurface( side, side, SDL_PIXELFORMAT_RGBA32 ), SDL_DestroySurface );
        const SDL_Rect target{ ( side - logo->w ) / 2, ( side - logo->h ) / 2, logo->w, logo->h };
        if ( icon == nullptr || !SDL_SetSurfaceBlendMode( logo.get(), SDL_BLENDMODE_NONE ) ||
             !SDL_BlitSurface( logo.get(), nullptr, icon.get(), &target ) || !SDL_SetWindowIcon( window, icon.get() ) )
        {
            std::fprintf( stderr, "%s\n", PM_FORMAT( "PM_ERROR_SET_WINDOW_ICON", "Cannot set the Divide window icon: {}", SDL_GetError() ).c_str() );
        }
    }
    catch ( const std::runtime_error& error )
    {
        std::fprintf( stderr, "%s\n", PM_FORMAT( "PM_ERROR_LOAD_WINDOW_ICON", "Cannot load the Divide window icon: {}", error.what() ).c_str() );
    }
}
#endif

static void SetTooltip( const char* text )
{
    if ( ImGui::IsItemHovered() )
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted( text );
        ImGui::EndTooltip();
    }
}

[[nodiscard]] static const Image* LoadLauncherImage( const std::filesystem::path& targetPath, SDL_Renderer* renderer, ImageDB& imageDB )
{
    for ( const auto& image : imageDB )
    {
        if ( image->_path == targetPath )
        {
            return image.get();
        }
    }

    return imageDB.emplace_back( std::make_unique<Image>( targetPath, renderer ) ).get();
}

static Divide::XML::Document GetXmlTree( const std::filesystem::path& filePath,
                                         const Divide::XML::KeyCase keyCase = Divide::XML::KeyCase::INSENSITIVE )
{
    Divide::XML::Document document{ keyCase };
    Divide::string error;
    if ( !document.load( Divide::ResourcePath{ filePath }, Divide::XML::Whitespace::KEEP, &error ) )
    {
        g_globalMessage = PM_FORMAT( "PM_ERROR_XML_PARSE", "Failed to parse XML file: [ {} ]\n{}",
                                       Divide::StartupLaunch::Utf8Name( filePath ),
                                       error.c_str() );
    }

    return document;
}

static std::filesystem::path PathFromUtf8( const char* utf8 )
{
    const std::string_view text{ utf8 };
    // SDL returns UTF-8 in char; the path constructor needs char8_t to skip the system code page.
    return std::filesystem::path{ std::u8string{ reinterpret_cast<const char8_t*>(text.data()), text.size() } };
}

[[nodiscard]] static const Image* LoadConfiguredIcon( const Divide::XML::Node config,
                                                      const std::filesystem::path& directory,
                                                      SDL_Renderer* renderer,
                                                      ImageDB& images )
{
    const std::string icon = Divide::StartupLaunch::ReadIconPath( config );
    if ( !icon.empty() )
    {
        try
        {
            const auto path = ( directory / PathFromUtf8( icon.c_str() ) ).lexically_normal();
            return LoadLauncherImage( path, renderer, images );
        }
        catch ( const std::exception& error )
        {
            g_globalMessage = PM_FORMAT( "PM_ERROR_LOAD_ICON", "Cannot load icon [ {} ] in [ {} ]: {}",
                                           icon,
                                           Divide::StartupLaunch::Utf8Name( directory ),
                                           error.what() );
            std::fprintf( stderr, "%s\n", g_globalMessage.c_str() );
        }
    }
    return {};
}

static void populateProjects( ProjectDB& projects, SDL_Renderer* renderer, ImageDB& imageDB )
{
    projects.clear();
    const auto projectsRoot = g_projectPath / PROJECTS_FOLDER_NAME;
    const Image* defaultIcon = nullptr;
    try
    {
        defaultIcon = LoadLauncherImage( g_iconsPath / DEFAULT_ICON_NAME, renderer, imageDB );
    }
    catch ( const std::runtime_error& e )
    {
        g_globalMessage = PM_FORMAT( "PM_ERROR_LOAD_DEFAULT_ICON", "Cannot load default project icon; using a placeholder: {}", e.what() );
        std::fprintf( stderr, "%s\n", g_globalMessage.c_str() );
    }
    std::string listingError;
    for ( const std::string& name : Divide::StartupLaunch::ListFolderNames( projectsRoot, listingError ) )
    {
        ProjectEntry& entry = projects.emplace_back();
        entry._name      = name;
        entry._path      = projectsRoot;
        entry._isDefault = name == Divide::Config::DEFAULT_PROJECT_NAME;
        entry._icon      = defaultIcon;
        if ( name.size() > Divide::StartupLaunch::MAX_NAME_BYTES )
        {
            entry._sceneError = PM_FORMAT( "PM_ERROR_PROJECT_NAME_TOO_LONG", "Project name exceeds {} bytes", Divide::StartupLaunch::MAX_NAME_BYTES );
            continue;
        }

        const auto root = projectsRoot / PathFromUtf8( name.c_str() );
        const auto configPath = root / PROJECT_CONFIG_FILE_NAME;
        Divide::FileSystemEntryType configType = Divide::FileSystemEntryType::NONE;
        const Divide::FileError configError = Divide::getEntryType( Divide::ResourcePath{ configPath }, configType );
        if ( configType == Divide::FileSystemEntryType::FILE )
        {
            const Divide::XML::Document document = GetXmlTree( configPath );
            const Divide::XML::Node config = document.root().child( "config" );
            entry._startupScene = config.child( "startupScene" ).textOr( entry._startupScene );
            if ( const Image* icon = LoadConfiguredIcon( config, root, renderer, imageDB ) )
            {
                entry._icon = icon;
            }
        }
        else if ( configError != Divide::FileError::NONE )
        {
            g_globalMessage = PM_FORMAT( "PM_ERROR_XML_PARSE", "Failed to parse XML file: [ {} ]\n{}",
                                           Divide::StartupLaunch::Utf8Name( configPath ),
                                           Divide::Names::fileError[Divide::to_base( configError )] );
        }

        auto discovery = Divide::StartupLaunch::DiscoverScenes( root );
        entry._scenes = std::move( discovery._scenes );
        entry._sceneError = std::move( discovery._error );
    }
    if ( !listingError.empty() )
    {
        g_globalMessage = listingError;
    }
}

static ProjectEntry* getProjectByName( ProjectDB& projects, const std::string_view name)
{
    for ( ProjectEntry& entry : projects )
    {
        if ( entry._name == name )
        {
            return &entry;
        }
    }

    return nullptr;
}

static ProjectEntry* getDefaultProject( ProjectDB& projects)
{
    for (ProjectEntry& entry : projects)
    {
        if (entry._isDefault)
        {
            return &entry;
        }
    }

    return nullptr;
}

struct LaunchedProcess
{
    std::unique_ptr<SDL_Process, decltype( &SDL_DestroyProcess )> _process;
    std::string _name;
    bool _engine;
};

static std::string OpenWorkspaceFolder()
{
    const auto path = g_projectPath.generic_u8string();
    std::string url = "file://";
    if ( !path.starts_with( u8"/" ) )
    {
        url += '/';
    }
    // Preserve path separators and drive letters. Escape spaces, UTF-8 bytes and URL delimiters.
    for ( const char8_t c : path )
    {
        if ( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) ||
             std::u8string_view{ u8"/:-_.~" }.find( c ) != std::u8string_view::npos )
        {
            url += static_cast<char>( c );
        }
        else
        {
            constexpr const char* HEX = "0123456789ABCDEF";
            url += '%';
            url += HEX[c >> 4u];
            url += HEX[c & 15u];
        }
    }
    if ( !SDL_OpenURL( url.c_str() ) )
    {
        return PM_FORMAT( "PM_ERROR_OPEN_WORKSPACE_FOLDER", "Could not open the workspace folder: {}", SDL_GetError() );
    }
    return PM_FORMAT( "PM_OPENED_WORKSPACE_FOLDER", "Opened workspace folder [ {} ].", Divide::StartupLaunch::Utf8Name( g_projectPath ) );
}

[[nodiscard]] static std::string OpenWorkspace( const Divide::Launcher::WorkspaceEditor& editor,
                                                std::vector<LaunchedProcess>& processesOut )
{
    const std::string executableUtf8 = Divide::StartupLaunch::Utf8Name( editor._executable );
    const std::string workspaceUtf8  = Divide::StartupLaunch::Utf8Name( g_projectPath );
    const char* argv[]               = { executableUtf8.c_str(),
                                         editor._newWindow ? "--new-window" : workspaceUtf8.c_str(),
                                         editor._newWindow ? workspaceUtf8.c_str() : nullptr,
                                         nullptr };

    // Electron hosts can pass down Node mode, which makes Code.exe reject editor arguments.
    constexpr const char* NODE_MODE = "ELECTRON_RUN_AS_NODE";
    std::unique_ptr<SDL_Environment, decltype( &SDL_DestroyEnvironment )> environment{ nullptr,
                                                                                     &SDL_DestroyEnvironment };
    if ( SDL_getenv( NODE_MODE ) != nullptr )
    {
        environment.reset( SDL_CreateEnvironment( true ) );
        if ( !environment || !SDL_UnsetEnvironmentVariable( environment.get(), NODE_MODE ) )
        {
            return PM_FORMAT( "PM_ERROR_START_PROCESS", "Error: failed to start [ {} ]:\n{}", executableUtf8, SDL_GetError() );
        }
    }

    const SDL_PropertiesID properties = SDL_CreateProperties();
    SDL_Process* process = nullptr;
    if ( properties != 0 &&
         ( !environment || SDL_SetPointerProperty( properties,
                                                  SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER,
                                                  environment.get() ) ) &&
         SDL_SetPointerProperty( properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv ) &&
         SDL_SetStringProperty( properties, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, workspaceUtf8.c_str() ) )
    {
        process = SDL_CreateProcessWithProperties( properties );
    }
    if ( process == nullptr )
    {
        const auto message = PM_FORMAT( "PM_ERROR_START_PROCESS", "Error: failed to start [ {} ]:\n{}", executableUtf8, SDL_GetError() );
        SDL_DestroyProperties( properties );
        return message;
    }
    SDL_DestroyProperties( properties );
    processesOut.push_back( { { process, &SDL_DestroyProcess }, editor._name, false } );

    return PM_FORMAT( "PM_OPENED_WORKSPACE_EDITOR", "Opened {} for workspace [ {} ].", editor._name, workspaceUtf8 );
}

// Each argument reaches the engine as one argv element; no shell is involved.
// Success only means the process was created, not that the scene loaded.
[[nodiscard]] static std::pair<std::string, bool> LaunchEngine( const Divide::StartupLaunch::LaunchRequest& request,
                                                                const std::filesystem::path& workingDir,
                                                                std::vector<LaunchedProcess>& processes )
{
    const char* basePath = SDL_GetBasePath();
    if ( basePath == nullptr )
    {
        return { PM_FORMAT( "PM_ERROR_LOCATE_MANAGER_DIR", "Error: cannot locate the manager directory: {}", SDL_GetError() ), true };
    }

    const std::filesystem::path enginePath = PathFromUtf8( basePath ) / ENGINE_EXECUTABLE_NAME;
    if ( !Divide::fileExists( Divide::ResourcePath{ enginePath } ) )
    {
        return { PM_FORMAT( "PM_ERROR_ENGINE_EXE_NOT_FOUND", "Error: the engine executable was not found next to the manager:\n{}", Divide::StartupLaunch::Utf8Name( enginePath ) ), true };
    }

    const std::string engineUtf8 = Divide::StartupLaunch::Utf8Name( enginePath );
    const std::string workingDirUtf8 = Divide::StartupLaunch::Utf8Name( workingDir );
    const std::vector<std::string> arguments = Divide::StartupLaunch::BuildArguments( request );

    std::vector<const char*> argv;
    argv.reserve( arguments.size() + 2u );
    argv.push_back( engineUtf8.c_str() );
    for ( const std::string& argument : arguments )
    {
        argv.push_back( argument.c_str() );
    }
    argv.push_back( nullptr );

    const SDL_PropertiesID properties = SDL_CreateProperties();
    SDL_Process* process = nullptr;
    if ( properties != 0 &&
         SDL_SetPointerProperty( properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data() ) &&
         SDL_SetStringProperty( properties, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, workingDirUtf8.c_str() ) )
    {
        process = SDL_CreateProcessWithProperties( properties );
    }
    if ( process == nullptr )
    {
        const auto message = PM_FORMAT( "PM_ERROR_START_PROCESS", "Error: failed to start [ {} ]:\n{}", engineUtf8, SDL_GetError() );
        SDL_DestroyProperties( properties );
        return { message, true };
    }
    SDL_DestroyProperties( properties );

    processes.push_back( { { process, &SDL_DestroyProcess }, ENGINE_EXECUTABLE_NAME, true } );

    const char* modeLabel = request._editorMode
        ? PM_TEXT( "PM_LABEL_EDITOR_MODE", "Editor Mode" )
        : PM_TEXT( "PM_LABEL_GAME_MODE", "Game Mode" );
    return { PM_FORMAT( "PM_LAUNCH_ENGINE_MSG", "Started {} for project [ {} ], scene [ {} ], {}.",
                          ENGINE_EXECUTABLE_NAME, request._project, request._scene, modeLabel ), false };
}

namespace
{
    using Divide::F32;
    using Divide::I32;

    struct Appearance
    {
        I32 _theme   = Divide::EditorTheme::SYSTEM;
        I32 _percent = Divide::EditorUIScale::DEFAULT_PERCENT;
    };

    [[nodiscard]] Appearance ReadAppearance()
    {
        Appearance appearance{};
        const auto apply = [&appearance]( const std::filesystem::path& file )
        {
            if ( !Divide::fileExists( Divide::ResourcePath{ file } ) )
            {
                return false;
            }
            Divide::XML::Document document;
            Divide::string error;
            if ( !document.load( Divide::ResourcePath{ file }, Divide::XML::Whitespace::TRIM, &error ) )
            {
                g_globalMessage = PM_FORMAT( "PM_ERROR_XML_PARSE", "Failed to parse XML file: [ {} ]\n{}",
                                               Divide::StartupLaunch::Utf8Name( file ),
                                               error.c_str() );
                std::fprintf( stderr, "%s\n", g_globalMessage.c_str() );
                return false;
            }
            const auto editor = document.root().child( "editor" );
            if ( !editor.valid() )
            {
                return false;
            }
            appearance._theme   = Divide::EditorTheme::FromName( editor.child( "theme" ).textOr( Divide::EditorTheme::NAMES[appearance._theme] ) );
            appearance._percent = editor.child( "uiScalePercent" ).value( appearance._percent );
            return true;
        };
        const auto personal = g_projectPath / USER_DATA_FOLDER_NAME / EDITOR_FOLDER_NAME;
        apply( g_projectPath / CONFIG_FOLDER_NAME / EDITOR_FOLDER_NAME / Divide::EditorTheme::SETTINGS_FILE_NAME );
        // Like the editor, fall back to the backup when the personal file is missing or unreadable.
        if ( !apply( personal / Divide::EditorTheme::SETTINGS_FILE_NAME ) )
        {
            apply( personal / ( std::string{ Divide::EditorTheme::SETTINGS_FILE_NAME } + ".bak" ) );
        }
        return appearance;
    }

    void ApplyAppearance( SDL_Window* window, const Appearance& appearance )
    {
        // SDLRenderer draws in window units. Retina pixel density is applied by the renderer.
        const F32 monitor = SDL_GetDisplayContentScale( SDL_GetDisplayForWindow( window ) );
        const F32 scale   = Divide::EditorUIScale::EffectiveScale( monitor, appearance._percent );
        ImGui::GetStyle().FontScaleDpi = scale;
        SDL_Rect usable{};
        if ( SDL_GetDisplayUsableBounds( SDL_GetDisplayForWindow( window ), &usable ) )
        {
            SDL_SetWindowMinimumSize( window, std::min( usable.w, Divide::to_I32( 340.f * scale ) ),
                                      std::min( usable.h, Divide::to_I32( 360.f * scale ) ) );
        }
        Divide::Util::ApplyEditorTheme( Divide::EditorTheme::Resolve( appearance._theme, SDL_GetSystemTheme() ) );
    }

    [[nodiscard]] ImFont* LoadFonts( ImGuiIO& io )
    {
        using namespace Divide::EditorFonts;
        const auto directory = g_projectPath / ASSETS_FOLDER_NAME / "GUI" / "fonts";
        const auto load = [&directory, &io]( const char* name, const F32 size, const bool merge, const ImWchar* ranges = nullptr )
        {
            ImFontConfig config{};
            config.Flags        |= ImFontFlags_NoLoadError;
            config.MergeMode     = merge;
            config.OversampleH   = 1;
            config.OversampleV   = 1;
            config.PixelSnapH    = true;
            config.GlyphOffset.y = size == HEADING_SIZE && !merge ? 0.f : 1.f;
            const auto path = Divide::StartupLaunch::Utf8Name( directory / name );
            ImFont* font    = io.Fonts->AddFontFromFileTTF( path.c_str(), size, &config, ranges );
            if ( font == nullptr )
            {
                g_globalMessage = PM_FORMAT( "PM_ERROR_LOAD_FONT", "Cannot load font [ {} ]. Some glyphs may be missing.", name );
            }
            return font;
        };

        if ( load( REGULAR, TEXT_SIZE, false ) == nullptr )
        {
            io.Fonts->AddFontDefault();
        }
        static constexpr ImWchar ICONS_RANGE[] = { ICON_MIN_FK, ICON_MAX_FK, 0 };
        load( FONT_ICON_FILE_NAME_FK, ICON_SIZE, true, ICONS_RANGE );
        load( "DejaVuSans.ttf", TEXT_SIZE, true );
        load( "DroidSansJapanese.ttf", TEXT_SIZE, true );
        return load( BOLD, HEADING_SIZE, false );
    }

    void ToggleMaximise( SDL_Window* window )
    {
        if ( ( SDL_GetWindowFlags( window ) & SDL_WINDOW_MAXIMIZED ) != 0u )
        {
            SDL_RestoreWindow( window );
        }
        else
        {
            SDL_MaximizeWindow( window );
        }
    }

    struct Toolbar
    {
        SDL_Window* _window = nullptr;
        Divide::WindowChromeState _chrome;
        const Image* _logo = nullptr;
        ImFont* _heading = nullptr;
        bool _showProjects = true;
    };

    void DrawToolbar( Toolbar& bar,
                      std::vector<Divide::Launcher::WorkspaceEditor>& editorsInOut,
                      I32& themeInOut,
                      std::vector<LaunchedProcess>& processesInOut,
                      bool& openInOut )
    {
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 unit          = ImGui::GetFontSize();
        const F32 height        = ImGui::GetFrameHeight() + style.FramePadding.y;
        const F32 spacing       = style.ItemSpacing.x;
        const F32 width         = ImGui::GetContentRegionAvail().x;
        const bool custom       = bar._chrome._enabled.load( std::memory_order_relaxed );
        const bool compact      = width < 51.f * unit;
        const ImVec2 buttonSize( ( width < 29.f * unit ? 2.f : 2.6f ) * unit, height );
        const F32 controls      = custom ? 3.f * ( buttonSize.x + spacing ) : 0.f;
        const F32 themeX        = ImGui::GetCursorPosX() + width - controls - Divide::EditorTheme::SelectorWidth();
        const F32 top           = ImGui::GetCursorPosY();
        const Divide::Str<128> openFolderLabel = Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_FOLDER_OPEN "  {}", PM_TEXT( "PM_BUTTON_OPEN_FOLDER", "Open Folder" ) );
        const char* label = editorsInOut.empty() ? openFolderLabel.c_str() : editorsInOut.front()._label.c_str();
        const char* codeLabel = compact ? ( editorsInOut.empty() ? ICON_FK_FOLDER_OPEN : ICON_FK_CODE ) : label;
        const F32 codeWidth = ImGui::CalcTextSize( codeLabel ).x + 2.f * style.FramePadding.x;
        const F32 arrowWidth = ImGui::GetFrameHeight();
        const F32 codeX = themeX - spacing * 2.f - arrowWidth - codeWidth;

        // Extend the fade through the window padding, down to the toolbar separator.
        const ImRect bounds     = ImGui::GetCurrentWindow()->InnerRect;
        const F32 toolbarBottom = top + height + style.WindowPadding.y;
        const ImVec2 bottomRight( bounds.Max.x, ImGui::GetWindowPos().y + toolbarBottom );
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->PushClipRect( bounds.Min, bottomRight );
        Divide::EditorTheme::DrawTitleGradient( bounds.Min, bottomRight, Divide::EditorTheme::TitleState::PLAYING );
        drawList->PopClipRect();

        if ( bar._logo != nullptr && ImGui::GetCursorPosX() + height * bar._logo->_aspectRatio + 2.f * unit < codeX )
        {
            ImGui::Image( reinterpret_cast<ImTextureID>( bar._logo->_texture.get() ),
                          ImVec2( height * bar._logo->_aspectRatio, height ) );
            SetTooltip( PM_TEXT( "PM_COPYRIGHT_NOTICE", "Copyright (c) 2026 DIVIDE-Studio\nCopyright (c) 2009-2026 Ionut Cava" ) );
            ImGui::SameLine();
        }
        const F32 start = ImGui::GetCursorPosX();
        if ( bar._heading != nullptr )
        {
            ImGui::PushFont( bar._heading, Divide::EditorFonts::HEADING_SIZE );
        }
        const char* title = PM_TEXT( "PM_TOOLBAR_TITLE", "Project Manager" );
        if ( start + ImGui::CalcTextSize( title ).x + 3.f * unit < codeX )
        {
            ImGui::AlignTextToFramePadding();
            ImVec2 shadow = ImGui::GetCursorScreenPos();
            shadow.y += ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset + 1.f;
            drawList->AddText( shadow, ImGui::GetColorU32( ImVec4( 0.f, 0.f, 0.f, 0.55f ) ), title );
            ImGui::PushStyleColor( ImGuiCol_Text, IM_COL32_WHITE );
            ImGui::TextUnformatted( title );
            ImGui::PopStyleColor();
            ImGui::SameLine();
        }
        if ( bar._heading != nullptr )
        {
            ImGui::PopFont();
        }
        // SDL may consume draggable presses. Reserve the title itself for double-clicks on every backend.
        const I32 dragStart = Divide::to_I32( ImGui::GetCursorPosX() );
        bar._chrome._dragAreaX.store( dragStart, std::memory_order_relaxed );
        bar._chrome._dragAreaWidth.store( Divide::to_I32( codeX ) - dragStart, std::memory_order_relaxed );
        bar._chrome._dragAreaHeight.store( Divide::to_I32( ImGui::GetCursorPosY() + height ), std::memory_order_relaxed );

        ImGui::SetCursorPosX( codeX );
        if ( ImGui::Button( codeLabel, ImVec2( codeWidth, height ) ) )
        {
            g_globalMessage = editorsInOut.empty() ? OpenWorkspaceFolder() : OpenWorkspace( editorsInOut.front(), processesInOut );
        }
        if ( ImGui::IsItemHovered() )
        {
            if ( editorsInOut.empty() )
            {
                ImGui::SetTooltip( "%s", PM_TEXT( "PM_TOOLTIP_NO_EDITOR_OPEN_FOLDER", "No supported editor detected. Open the workspace folder." ) );
            }
            else
            {
                const Divide::Str<256> tip = Divide::Util::StringFormat<Divide::Str<256>>( PM_TEXT( "PM_TOOLTIP_OPEN_WORKSPACE_IN", "Open the workspace in {}" ), editorsInOut.front()._name );
                ImGui::SetTooltip( "%s", tip.c_str() );
            }
        }
        ImGui::SameLine( 0.f, 1.f );
        if ( ImGui::Button( ICON_FK_CARET_DOWN "##workspaceMenu", ImVec2( arrowWidth, height ) ) )
        {
            editorsInOut = Divide::Launcher::FindWorkspaceEditors();
            ImGui::OpenPopup( "##workspaceEditors" );
        }
        SetTooltip( PM_TEXT( "PM_TOOLTIP_WORKSPACE_MENU", "Open the workspace in a detected editor or the file manager." ) );
        const ImVec2 menuPosition( ImGui::GetWindowPos().x + codeX,
                                   ImGui::GetWindowPos().y + top + height + style.ItemSpacing.y );
        ImGui::SetNextWindowPos( menuPosition );
        if ( ImGui::BeginPopup( "##workspaceEditors" ) )
        {
            ImGui::TextDisabled( "%s", PM_TEXT( "PM_LABEL_OPEN_WORKSPACE_WITH", "Open workspace with" ) );
            for ( const auto& editor : editorsInOut )
            {
                if ( ImGui::MenuItem( editor._name ) )
                {
                    g_globalMessage = OpenWorkspace( editor, processesInOut );
                }
                if ( ImGui::IsItemHovered() )
                {
                    ImGui::SetTooltip( "%s", Divide::StartupLaunch::Utf8Name( editor._executable ).c_str() );
                }
            }
            if ( editorsInOut.empty() )
            {
                ImGui::TextDisabled( "%s", PM_TEXT( "PM_LABEL_NO_SUPPORTED_EDITOR", "No supported editor detected" ) );
            }
            ImGui::Separator();
            if ( ImGui::MenuItem( openFolderLabel.c_str() ) )
            {
                g_globalMessage = OpenWorkspaceFolder();
            }
            ImGui::EndPopup();
        }

        ImGui::SameLine();
        ImGui::SetCursorPos( ImVec2( themeX, top + ( height - ImGui::GetFrameHeight() ) * 0.5f ) );
        themeInOut = Divide::EditorTheme::DrawSelector( ImGui::GetCursorScreenPos(), themeInOut );

        if ( custom )
        {
            const bool maximised = ( SDL_GetWindowFlags( bar._window ) & SDL_WINDOW_MAXIMIZED ) != 0u;
            ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 0.f );
            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4() );
            ImGui::SameLine();
            ImGui::SetCursorPosY( top );
            if ( ImGui::Button( ICON_FK_WINDOW_MINIMIZE, buttonSize ) )
            {
                SDL_MinimizeWindow( bar._window );
            }
            SetTooltip( PM_TEXT( "PM_TOOLTIP_MINIMISE", "Minimise" ) );
            ImGui::SameLine();
            if ( ImGui::Button( maximised ? ICON_FK_WINDOW_RESTORE : ICON_FK_WINDOW_MAXIMIZE, buttonSize ) )
            {
                ToggleMaximise( bar._window );
            }
            SetTooltip( maximised ? PM_TEXT( "PM_TOOLTIP_RESTORE", "Restore" ) : PM_TEXT( "PM_TOOLTIP_MAXIMISE", "Maximise" ) );
            ImGui::SameLine();
            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, Divide::Util::ThemeColours::Current()._danger );
            if ( ImGui::Button( ICON_FK_TIMES, buttonSize ) )
            {
                openInOut = false;
            }
            SetTooltip( PM_TEXT( "PM_TOOLTIP_CLOSE", "Close Project Manager" ) );
            ImGui::PopStyleColor( 2 );
            ImGui::PopStyleVar();
        }
        ImGui::SetCursorPosY( toolbarBottom );
        ImGui::Separator();
    }

    // Refresh before drawing tiles: ImGui keeps submitted texture IDs until the end of the frame.
    struct ScenePreviews
    {
        ImageDB _images;
        std::vector<const Image*> _tiles;
        bool _dirty = true;

        void refresh( const ProjectEntry* project, SDL_Renderer* renderer )
        {
            _tiles.clear();
            _images.clear();
            _dirty = false;
            if ( project == nullptr )
            {
                return;
            }

            const auto scenes = project->_path / PathFromUtf8( project->_name.c_str() ) / "Scenes";
            _tiles.reserve( project->_scenes.size() );
            for ( const auto& scene : project->_scenes )
            {
                const Image* preview = nullptr;
                if ( scene._launchable )
                {
                    const auto directory = scenes / PathFromUtf8( scene._name.c_str() );
                    auto file = directory;
                    file += ".xml";
                    const auto document = GetXmlTree( file, Divide::XML::KeyCase::SENSITIVE );
                    preview = LoadConfiguredIcon( document.root(), directory, renderer, _images );
                }
                _tiles.push_back( preview );
            }
        }
    };

    [[nodiscard]] bool SceneTile( const Divide::StartupLaunch::SceneCandidate& scene,
                                  const Image* preview,
                                  const bool selected )
    {
        const auto& palette     = Divide::Util::ThemeColours::Current();
        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 unit          = ImGui::GetFontSize();
        ImGui::BeginDisabled( !scene._launchable );
        ImGui::PushStyleColor( ImGuiCol_Button, style.Colors[selected ? ImGuiCol_Header : ImGuiCol_FrameBg] );
        const F32 inset = style.FramePadding.y;
        const F32 width = ImGui::GetContentRegionAvail().x;
        const F32 imageHeight = ( width - 2.f * inset ) * 9.f / 16.f;
        const F32 captionHeight = unit + 2.f * style.FramePadding.y;
        const bool clicked = ImGui::Button( "##sceneTile", ImVec2( width, inset + imageHeight + captionHeight ) );
        ImGui::PopStyleColor();
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect( min, max, true );
        const ImVec2 imageStart( min.x + inset, min.y + inset );
        const ImVec2 imageSize( width - 2.f * inset, imageHeight );
        const ImU32 accent = ImGui::GetColorU32( palette._accent );
        if ( preview != nullptr )
        {
            preview->drawFitted( imageStart, imageSize );
        }
        else
        {
            const ImVec2 centre( min.x + ( width - unit ) * 0.5f, imageStart.y + ( imageHeight - unit ) * 0.5f );
            draw->AddText( centre, accent, ICON_FK_CUBE );
        }
        const ImVec2 caption( min.x + style.WindowPadding.x, max.y - captionHeight + style.FramePadding.y );
        if ( selected && scene._launchable )
        {
            draw->AddRect( min, max, accent, style.FrameRounding, 2.f );
            const ImVec2 check( max.x - style.WindowPadding.x - unit, caption.y );
            draw->AddText( check, accent, ICON_FK_CHECK );
            draw->PushClipRect( caption, ImVec2( check.x - inset, max.y ), true );
        }
        draw->AddText( caption, ImGui::GetColorU32( ImGuiCol_Text ), scene._name.c_str() );
        if ( selected && scene._launchable )
        {
            draw->PopClipRect();
        }
        ImGui::EndDisabled();
        if ( !scene._launchable )
        {
            draw->AddText( imageStart, ImGui::GetColorU32( palette._paused ), PM_TEXT( "PM_LABEL_UNAVAILABLE", "Unavailable" ) );
        }
        draw->PopClipRect();
        if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && ImGui::BeginTooltip() )
        {
            ImGui::PushTextWrapPos( 28.f * unit );
            ImGui::TextUnformatted( scene._name.c_str() );
            if ( !scene._launchable )
            {
                ImGui::TextUnformatted( scene._issue.c_str() );
            }
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
        return clicked;
    }
}

int main( int, char** )
{
    Divide::XML::InstallAllocator();

    const auto findRoot = []( std::filesystem::path path ) -> std::filesystem::path
    {
        while ( !path.empty() )
        {
            if ( Divide::pathExists( Divide::ResourcePath{ path / PROJECTS_FOLDER_NAME } ) )
            {
                return path;
            }
            if ( path == path.root_path() )
            {
                break;
            }
            path = path.parent_path();
        }
        return {};
    };
    g_projectPath = findRoot( Divide::getWorkingDirectory().fileSystemPath() );
    if ( g_projectPath.empty() )
    {
        if ( const char* base = SDL_GetBasePath() )
        {
            g_projectPath = findRoot( PathFromUtf8( base ) );
        }
    }
    if ( g_projectPath.empty() )
    {
        SDL_ShowSimpleMessageBox( SDL_MESSAGEBOX_ERROR, WINDOW_TITLE_FALLBACK, "Cannot find Projects above the working directory or manager executable.", nullptr );
        return EXIT_FAILURE;
    }
    g_iconsPath = g_projectPath / ASSETS_FOLDER_NAME / ICONS_FOLDER_NAME;

    Divide::Paths::g_localisationPath = Divide::ResourcePath{ g_projectPath / ASSETS_FOLDER_NAME / "Localisation" };
    std::string configuredLanguage = Divide::Locale::DEFAULT_LANG;
    {
        const auto readLanguageFrom = [&configuredLanguage]( const std::filesystem::path& configFile )
        {
            if ( !Divide::fileExists( Divide::ResourcePath{ configFile } ) )
            {
                return;
            }
            Divide::XML::Document configDoc{ Divide::XML::KeyCase::INSENSITIVE };
            if ( configDoc.load( Divide::ResourcePath{ configFile }, Divide::XML::Whitespace::TRIM ) )
            {
                const std::string_view lang = configDoc.root().child( "config" ).child( "language" ).textOr( configuredLanguage );
                if ( !lang.empty() )
                {
                    configuredLanguage.assign( lang );
                }
            }
        };
        readLanguageFrom( g_projectPath / CONFIG_FOLDER_NAME / "Config.xml" );
        readLanguageFrom( g_projectPath / "UserData" / CONFIG_FOLDER_NAME / "Config.xml" );
    }
    if ( Divide::Locale::Init( configuredLanguage.c_str() ) != Divide::ErrorCode::NO_ERR &&
         configuredLanguage != Divide::Locale::DEFAULT_LANG )
    {
        DIVIDE_UNUSED( Divide::Locale::Init( Divide::Locale::DEFAULT_LANG ) );
    }

    // Setup SDL
#if defined(IS_WINDOWS_BUILD)
    // Use the same multi-size icon as Explorer for both window class icons.
    SDL_SetHint( SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1" );
    SDL_SetHint( SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "1" );
#endif
    SDL_ASSERT( SDL_Init( SDL_INIT_VIDEO | SDL_INIT_GAMEPAD ) );

    SDL_SetHint( SDL_HINT_IME_IMPLEMENTED_UI, "1" );

    SDL_Rect bounds{ 0, 0, 1280, 720 };
    SDL_GetDisplayUsableBounds( SDL_GetPrimaryDisplay(), &bounds );
    constexpr SDL_WindowFlags WINDOW_FLAGS = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
    SDL_Window* window = SDL_ASSERT( SDL_CreateWindow( PM_TEXT( "PM_WINDOW_TITLE", WINDOW_TITLE_FALLBACK ),
                                                       std::min( 1280, bounds.w ),
                                                       std::min( 720, bounds.h ),
                                                       WINDOW_FLAGS ) );
    Toolbar bar{ ._window = window, ._chrome = {} };
#if !defined(IS_WINDOWS_BUILD)
    SetWindowIcon( window );
#endif
    if ( SDL_SetWindowHitTest( window, Divide::CustomChromeHitTest, &bar._chrome ) &&
         SDL_SetWindowBordered( window, false ) )
    {
        bar._chrome._enabled.store( true, std::memory_order_relaxed );
    }
    SDL_Renderer* renderer = SDL_ASSERT( SDL_CreateRenderer( window, nullptr ) );

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;

    io.IniFilename = nullptr;
    Appearance appearance = ReadAppearance();
    ApplyAppearance( window, appearance );
    bar._heading = LoadFonts( io );

    // Setup Platform/Renderer backends
    ImGui_ImplSDL3_InitForSDLRenderer( window, renderer );
    ImGui_ImplSDLRenderer3_Init( renderer );

    auto editors = Divide::Launcher::FindWorkspaceEditors();
    ImageDB imageDB;
    ProjectDB projects;
    const auto loadProjects = [&projects, &bar, renderer, &imageDB]()
    {
        bar._logo = nullptr;
        try
        {
            bar._logo = LoadLauncherImage( g_iconsPath / DIVIDE_LOGO, renderer, imageDB );
        }
        catch ( const std::runtime_error& error )
        {
            g_globalMessage = PM_FORMAT( "PM_ERROR_LOAD_LOGO", "Cannot load the Divide logo: {}", error.what() );
        }
        populateProjects( projects, renderer, imageDB );
        return getDefaultProject( projects );
    };
    ProjectEntry* defaultProject = loadProjects();

    // Selection is stored by name so it survives project-list refreshes that invalidate entry addresses.
    ScenePreviews previews;
    std::string selectedProjectName;
    std::string selectedSceneName;

    const auto currentProject = [&projects, &selectedProjectName]() -> ProjectEntry*
    {
        return selectedProjectName.empty() ? nullptr : getProjectByName( projects, selectedProjectName );
    };

    const auto refreshScenes = []( ProjectEntry& project )
    {
        if ( project._name.size() > Divide::StartupLaunch::MAX_NAME_BYTES )
        {
            return;
        }
        auto discovery = Divide::StartupLaunch::DiscoverScenes( project._path / PathFromUtf8( project._name.c_str() ) );
        project._scenes = std::move( discovery._scenes );
        project._sceneError = std::move( discovery._error );
    };

    const auto setSelected = [&selectedProjectName, &selectedSceneName, &previews]( const ProjectEntry* project )
    {
        previews._dirty = true;
        selectedProjectName = project != nullptr ? project->_name : std::string{};
        selectedSceneName = project != nullptr ? project->defaultSceneName() : std::string{};
    };

    // Keeps the selected project and scene when they still exist and can be launched, otherwise re-chooses the scene.
    const auto reconcileSelection = [&currentProject, &selectedSceneName, &setSelected, &previews]()
    {
        previews._dirty = true;
        const ProjectEntry* project = currentProject();
        if ( project == nullptr )
        {
            setSelected( nullptr );
            return;
        }

        const Divide::StartupLaunch::SceneCandidate* scene = project->findScene( selectedSceneName );
        if ( scene == nullptr || !scene->_launchable )
        {
            selectedSceneName = project->defaultSceneName();
        }
    };

    LaunchMode launchMode = LaunchMode::GAME;

    SDL_ShowWindow( window );

    // Main loop
    std::vector<LaunchedProcess> processes;
    std::string launchResultMessage;
    bool done = false;
    while ( !done )
    {
        ImageDB previousImages;
        std::erase_if( processes, []( LaunchedProcess& process )
        {
            int exitCode = 0;
            if ( !SDL_WaitProcess( process._process.get(), false, &exitCode ) )
            {
                return false;
            }
            if ( exitCode != 0 )
            {
                g_globalMessage = process._engine
                    ? PM_FORMAT( "PM_ERROR_ENGINE_PROCESS_EXITED", "{} exited with code {}. Check Output/Logs/errors.log and Output/Logs/console.log.", process._name, exitCode )
                    : PM_FORMAT( "PM_ERROR_PROCESS_EXITED", "{} exited with code {}.", process._name, exitCode );
                std::fprintf( stderr, "%s\n", g_globalMessage.c_str() );
            }
            return true;
        } );
        SDL_Event event;
        while ( SDL_PollEvent( &event ) )
        {
            ImGui_ImplSDL3_ProcessEvent( &event );
            switch (event.type)
            {
                case SDL_EVENT_SYSTEM_THEME_CHANGED:
                case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
                    ApplyAppearance( window, appearance );
                    break;
                case SDL_EVENT_MOUSE_BUTTON_DOWN:
                {
                    if ( event.button.button == SDL_BUTTON_LEFT && event.button.clicks == 2 )
                    {
                        if ( bar._chrome._enabled.load( std::memory_order_relaxed ) &&
                             event.button.x < Divide::to_F32( bar._chrome._dragAreaX.load() + bar._chrome._dragAreaWidth.load() ) &&
                             event.button.y < Divide::to_F32( bar._chrome._dragAreaHeight.load() ) )
                        {
                            ToggleMaximise( window );
                        }
                    }
                } break;
                case SDL_EVENT_QUIT: done = true; break;
                case SDL_EVENT_KEY_DOWN:
                {
                    if ( event.key.key == SDLK_ESCAPE && !event.key.repeat &&
                         !ImGui::IsPopupOpen( nullptr, ImGuiPopupFlags_AnyPopup ) )
                    {
                        done = true;
                    }
                } break;
                case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                {
                    if (event.window.windowID == SDL_GetWindowID( window ) )
                    {
                        done = true;
                    }
                } break;
                default: break;
            }
        }

        I32 requestedTheme = appearance._theme;

        // Start the Dear ImGui frame
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        const ImGuiStyle& style = ImGui::GetStyle();
        const F32 unit          = ImGui::GetFontSize();
        const F32 frame         = ImGui::GetFrameHeight();
        const F32 gap           = style.ItemSpacing.x;
        bool isOpen             = true;
        {
            static char InputBuf[256];
            static size_t InputLen = 0u;

            const auto onProjectsUpdated = [&loadProjects, &imageDB, &previousImages, &defaultProject, &reconcileSelection]()
            {
                // The current frame may already reference the old icons, including the toolbar logo.
                previousImages = std::move( imageDB );
                defaultProject = loadProjects();
                reconcileSelection();
            };

            const auto duplicateProject = [&projects, setSelected, onProjectsUpdated]( const ProjectEntry& srcProject,
                                                                                       const char* targetProjectName )
            {
                const Divide::ResourcePath targetPath{ srcProject._path / PathFromUtf8( targetProjectName ) };

                bool ret = false;
                if ( !Divide::entryExists( targetPath ) )
                {
                    const Divide::FileError copyError = Divide::copyDirectory( Divide::ResourcePath{ srcProject._path / PathFromUtf8( srcProject._name.c_str() ) }, targetPath, true, false );
                    if ( copyError == Divide::FileError::NONE )
                    {
                        g_globalMessage.clear();
                        onProjectsUpdated();
                        setSelected( getProjectByName( projects, targetProjectName ) );
                        ret = true;
                    }
                    else
                    {
                        g_globalMessage = PM_FORMAT( "PM_ERROR_DUPLICATE_PROJECT", "Failed to duplicate project [ {} ]\n{}",
                                                       srcProject._name.c_str(),
                                                       Divide::Names::fileError[Divide::to_base( copyError )] );
                    }
                }
                else
                {
                    g_globalMessage = PM_FORMAT( "PM_ERROR_DUPLICATE_ENTRY", "Failed to create new project! [ {} ] already exists!", InputBuf );
                }

                memset( InputBuf, 0, sizeof( InputBuf ) );
                InputLen = 0u;
                return ret;
            };


            const auto beginModal = []( const char* name )
            {
                ImGui::SetNextWindowPos( ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2( 0.5f, 0.5f ) );
                return ImGui::BeginPopupModal( name, nullptr, ImGuiWindowFlags_AlwaysAutoResize );
            };

            const auto showYesNoModal = [unit, &beginModal]( const char* name,
                                                             const char* text,
                                                             const bool showNameInput )
            {
                bool confirmed = false;
                if ( beginModal( name ) )
                {
                    ImGui::PushTextWrapPos( std::min( 30.f * unit, ImGui::GetIO().DisplaySize.x * 0.75f ) );
                    ImGui::TextUnformatted( text );
                    ImGui::PopTextWrapPos();
                    ImGui::Separator();

                    if ( showNameInput )
                    {
                        ImGui::TextUnformatted( PM_TEXT( "PM_LABEL_TARGET_PROJECT_NAME", "Target project name:" ) );
                        ImGui::SetNextItemWidth( std::min( 22.f * unit, ImGui::GetIO().DisplaySize.x * 0.75f ) );
                        if ( ImGui::InputText( "##targetName", InputBuf, IM_ARRAYSIZE( InputBuf ) ) )
                        {
                            InputLen = strlen( InputBuf );
                        }
                    }

                    ImGui::Separator();

                    if ( Divide::Util::CancelButton( PM_TEXT( "PM_BUTTON_CANCEL", "Cancel" ), ImVec2( 7.f * unit, 0.f ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( showNameInput && InputLen == 0 )
                    {
                        ImGui::BeginDisabled();
                    }
                    if ( Divide::Util::ConfirmButton( PM_TEXT( "PM_BUTTON_YES", "YES!" ), ImVec2( 7.f * unit, 0.f ) ) )
                    {
                        confirmed = true;
                        ImGui::CloseCurrentPopup();
                    }
                    if ( showNameInput && InputLen == 0 )
                    {
                        ImGui::EndDisabled();
                    }

                    ImGui::EndPopup();
                }

                return confirmed;
            };

            constexpr ImGuiWindowFlags FLAGS = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse;
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos( viewport->WorkPos );
            ImGui::SetNextWindowSize( viewport->WorkSize );
            if ( ImGui::Begin( "##projectManager", &isOpen, FLAGS ) )
            {
                DrawToolbar( bar, editors, requestedTheme, processes, isOpen );
                const F32 available = ImGui::GetContentRegionAvail().x;
                const bool narrow   = available < 40.f * unit;
                const bool stacked  = available < 48.f * unit;
                const F32 footer    = frame + style.ItemSpacing.y +
                                      ( stacked ? ImGui::GetTextLineHeightWithSpacing() : 0.f );
                if ( narrow )
                {
                    const Divide::Str<128> toggleLabel = bar._showProjects
                        ? Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_TH_LARGE "  {}", PM_TEXT( "PM_BUTTON_SCENES", "Scenes" ) )
                        : Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_BARS "  {}", PM_TEXT( "PM_BUTTON_PROJECTS", "Projects" ) );
                    if ( ImGui::Button( toggleLabel.c_str() ) )
                    {
                        bar._showProjects = !bar._showProjects;
                    }
                    ImGui::SameLine();
                    ImGui::TextUnformatted( selectedProjectName.empty() ? PM_TEXT( "PM_LABEL_SELECT_PROJECT", "Select a project" ) : selectedProjectName.c_str() );
                    if ( !selectedProjectName.empty() )
                    {
                        SetTooltip( selectedProjectName.c_str() );
                    }
                }

                const bool projectsOnly = narrow && bar._showProjects;
                const F32 paneWidth = narrow ? available : std::clamp( available * 0.24f, 18.f * unit, 26.f * unit );
                if ( !narrow || projectsOnly )
                {
                    if ( ImGui::BeginChild( "##projectList", ImVec2( paneWidth, -footer ), ImGuiChildFlags_Borders ) )
                    {
                        const Divide::Str<128> projectsHeader = Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_FOLDER_OPEN "  {}", PM_TEXT( "PM_LABEL_PROJECTS", "Projects" ) );
                        const Divide::Str<128> newProjectLabel = Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_PLUS "  {}", PM_TEXT( "PM_BUTTON_NEW_PROJECT", "New Project" ) );
                        const Divide::Str<256> createModalID = ImGui::LocalisedLabel( PM_TEXT( "PM_CREATE_MODAL_TITLE", "Create new project?" ), "CreateNewProjectModal" );
                        ImGui::SeparatorText( projectsHeader.c_str() );
                        ImGui::BeginDisabled( defaultProject == nullptr );
                        if ( ImGui::Button( newProjectLabel.c_str(), ImVec2( -1.f, 0.f ) ) )
                        {
                            bar._showProjects = true;
                            ImGui::OpenPopup( createModalID.c_str() );
                        }
                        ImGui::EndDisabled();
                        if ( defaultProject == nullptr )
                        {
                            if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && ImGui::BeginTooltip() )
                            {
                                ImGui::TextUnformatted( PM_TEXT( "PM_TOOLTIP_RESTORE_DEFAULT_PROJECT", "Restore Projects/Default to create a new project." ) );
                                ImGui::EndTooltip();
                            }
                        }
                        else
                        {
                            SetTooltip( PM_TEXT( "PM_TOOLTIP_CREATE_PROJECT", "Create a new project.\nThis will automatically add a default empty scene to the project!" ) );
                        }
                        if ( showYesNoModal( createModalID.c_str(), PM_TEXT( "PM_CREATE_DESCRIPTION", "Are you sure you want to create a new project?" ), true ) &&
                             defaultProject != nullptr && !duplicateProject( *defaultProject, InputBuf ) )
                        {
                            ImGui::OpenPopup( createModalID.c_str() );
                        }

                        ImGui::Separator();
                        const F32 projectActionsHeight = frame + style.ItemSpacing.y * 2.f + style.SeparatorSize;
                        if ( ImGui::BeginChild( "##projectEntries", ImVec2( 0.f, -projectActionsHeight ), ImGuiChildFlags_AlwaysUseWindowPadding ) )
                        {
                            for ( ProjectEntry& project : projects )
                            {
                                ImGui::PushID( &project );
                                const bool isSelected = project._name == selectedProjectName;
                                const F32 rowHeight = 3.6f * unit;
                                const bool clicked = ImGui::Selectable( "##project", isSelected, 0, ImVec2( 0.f, rowHeight ) );
                                const ImVec2 min = ImGui::GetItemRectMin();
                                const ImVec2 max = ImGui::GetItemRectMax();
                                ImDrawList* draw = ImGui::GetWindowDrawList();
                                draw->PushClipRect( min, max, true );
                                const ImVec2 icon( min.x + gap, min.y + 0.55f * unit );
                                if ( const Image* image = project._icon )
                                {
                                    image->drawFitted( icon, ImVec2( 2.5f * unit, 2.5f * unit ) );
                                }
                                else
                                {
                                    draw->AddText( icon, ImGui::GetColorU32( ImGuiCol_TextDisabled ), ICON_FK_FOLDER_OPEN );
                                }
                                const ImVec2 text( icon.x + 2.5f * unit + gap, icon.y );
                                draw->AddText( text, ImGui::GetColorU32( ImGuiCol_Text ), project._name.c_str() );
                                const auto count = std::ranges::count_if( project._scenes,
                                                                          &Divide::StartupLaunch::SceneCandidate::_launchable );
                                const char* countFmt = count == 1
                                    ? PM_TEXT( "PM_LABEL_SCENE_COUNT_SINGULAR", "{} scene" )
                                    : PM_TEXT( "PM_LABEL_SCENE_COUNT_PLURAL", "{} scenes" );
                                const Divide::Str<64> summary = Divide::Util::StringFormat<Divide::Str<64>>( countFmt, count );
                                draw->AddText( ImVec2( text.x, text.y + ImGui::GetTextLineHeightWithSpacing() ),
                                               ImGui::GetColorU32( ImGuiCol_TextDisabled ), summary.c_str() );
                                if ( isSelected )
                                {
                                    draw->AddRectFilled( min, ImVec2( min.x + 3.f, max.y ),
                                                         ImGui::GetColorU32( Divide::Util::ThemeColours::Current()._accent ) );
                                }
                                draw->PopClipRect();

                                if ( clicked )
                                {
                                    g_globalMessage.clear();
                                    refreshScenes( project );
                                    setSelected( &project );
                                    bar._showProjects = false;
                                }
                                if ( ImGui::IsItemHovered() && ImGui::BeginItemTooltip() )
                                {
                                    if ( project._scenes.empty() )
                                    {
                                        ImGui::TextUnformatted( PM_FORMAT( "PM_TOOLTIP_INVALID_PROJECT_NO_SCENES", "This project [ {} ] is invalid as it doesn't contain any scenes!", project._name ).c_str() );
                                    }
                                    else
                                    {
                                        ImGui::TextUnformatted( PM_FORMAT( "PM_TOOLTIP_OPEN_PROJECT", "Open project [ {} ]\n{}",
                                                                             project._name,
                                                                             PM_TEXT( "PM_TOOLTIP_SCENE_LIST_HEADER", "\nScene list: \n" ) ).c_str() );
                                        for ( const Divide::StartupLaunch::SceneCandidate& scene : project._scenes )
                                        {
                                            ImGui::Bullet();
                                            ImGui::TextUnformatted( scene._launchable
                                                ? scene._name.c_str()
                                                : PM_FORMAT( "PM_TOOLTIP_SCENE_NOT_LAUNCHABLE", "Scene [ {} ] is not launchable: {}", scene._name, scene._issue ).c_str() );
                                        }
                                    }
                                    if ( !project._sceneError.empty() )
                                    {
                                        ImGui::TextUnformatted( project._sceneError.c_str() );
                                    }
                                    ImGui::EndTooltip();
                                }
                                ImGui::PopID();
                            }
                        }
                        ImGui::EndChild();
                        ImGui::Separator();
                        const ImVec2 actionSize( ( ImGui::GetContentRegionAvail().x - gap ) * 0.5f, 0.f );
                        const Divide::Str<128> duplicateLabel = Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_CLONE "  {}", PM_TEXT( "PM_BUTTON_DUPLICATE", "Duplicate" ) );
                        const Divide::Str<128> deleteLabel = Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_TRASH "  {}", PM_TEXT( "PM_BUTTON_DELETE", "Delete" ) );
                        const Divide::Str<256> duplicateModalID = ImGui::LocalisedLabel( PM_TEXT( "PM_DUPLICATE_MODAL_TITLE", "Duplicate existing project?" ), "DuplicateProjectModal" );
                        const Divide::Str<256> deleteModalID = ImGui::LocalisedLabel( PM_TEXT( "PM_DELETE_MODAL_TITLE", "Delete selected project?" ), "DeleteProjectModal" );
                        ImGui::BeginDisabled( currentProject() == nullptr );
                        if ( ImGui::Button( duplicateLabel.c_str(), actionSize ) )
                        {
                            bar._showProjects = true;
                            ImGui::OpenPopup( duplicateModalID.c_str() );
                        }
                        ImGui::EndDisabled();
                        SetTooltip( PM_TEXT( "PM_TOOLTIP_DUPLICATE_PROJECT", "Duplicate selected project" ) );
                        ImGui::SameLine();
                        const ProjectEntry* deletionCandidate = currentProject();
                        ImGui::BeginDisabled( deletionCandidate == nullptr || deletionCandidate->_isDefault );
                        if ( ImGui::Button( deleteLabel.c_str(), actionSize ) )
                        {
                            bar._showProjects = true;
                            ImGui::OpenPopup( deleteModalID.c_str() );
                        }
                        ImGui::EndDisabled();
                        SetTooltip( PM_TEXT( "PM_TOOLTIP_DELETE_PROJECT", "Delete selected project" ) );
                        if ( ProjectEntry* source = currentProject();
                             source != nullptr &&
                             ImGui::IsPopupOpen( duplicateModalID.c_str() ) &&
                             showYesNoModal( duplicateModalID.c_str(), PM_FORMAT( "PM_DUPLICATE_DESCRIPTION", "Are you sure you want to duplicate the following project: [ {} ]?\nAll scenes and assets will be copied across!", source->_name.c_str() ).c_str(), true ) &&
                             !duplicateProject( *source, InputBuf ) )
                        {
                            ImGui::OpenPopup( duplicateModalID.c_str() );
                        }
                        if ( ProjectEntry* target = currentProject();
                             target != nullptr && !target->_isDefault &&
                             ImGui::IsPopupOpen( deleteModalID.c_str() ) &&
                             showYesNoModal( deleteModalID.c_str(), PM_FORMAT( "PM_DELETE_DESCRIPTION", "Are you sure you want to delete the following project : [{}] ?", target->_name.c_str() ).c_str(), false ) )
                        {
                            const Divide::ResourcePath srcPath{ target->_path };
                            const Divide::ResourcePath deletedProjectPath = srcPath / Divide::Config::DELETED_FOLDER_NAME;
                            const Divide::ResourcePath deletedName{ PathFromUtf8( target->_name.c_str() ) };

                            g_globalMessage.clear();
                            Divide::FileError deleteError = Divide::createDirectory( deletedProjectPath );
                            if ( deleteError == Divide::FileError::NONE )
                            {
                                deleteError = Divide::movePath( srcPath / deletedName, deletedProjectPath / deletedName );
                            }
                            if ( deleteError != Divide::FileError::NONE )
                            {
                                g_globalMessage = PM_FORMAT( "PM_ERROR_DELETE_PROJECT", "Failed to move project [ {} ] to [ {} ]: {}",
                                                               target->_name,
                                                               Divide::StartupLaunch::Utf8Name( deletedProjectPath.fileSystemPath() ),
                                                               Divide::Names::fileError[Divide::to_base( deleteError )] );
                            }
                            onProjectsUpdated();
                        }
                    }
                    ImGui::EndChild();

                    if ( !narrow )
                    {
                        ImGui::SameLine();
                    }
                }
                if ( !projectsOnly )
                {
                    if ( ImGui::BeginChild( "##sceneList", ImVec2( 0.f, -footer ), ImGuiChildFlags_Borders ) )
                    {
                        const Divide::Str<128> scenesHeader = Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_TH_LARGE "  {}", PM_TEXT( "PM_LABEL_SCENES", "Scenes" ) );
                        ImGui::SeparatorText( scenesHeader.c_str() );
                        const ProjectEntry* project = currentProject();
                        if ( previews._dirty )
                        {
                            previews.refresh( project, renderer );
                        }
                        if ( project == nullptr )
                        {
                            const ImVec2 space = ImGui::GetContentRegionAvail();
                            const char* message = PM_TEXT( "PM_LABEL_SELECT_PROJECT_SCENES", "Select a project to browse its scenes." );
                            const F32 offset = ( space.x - ImGui::CalcTextSize( message ).x ) * 0.5f;
                            ImGui::SetCursorPosY( ImGui::GetCursorPosY() + std::max( 0.f, ( space.y - unit ) * 0.5f ) );
                            ImGui::SetCursorPosX( ImGui::GetCursorPosX() + std::max( 0.f, offset ) );
                            ImGui::PushStyleColor( ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled] );
                            ImGui::TextWrapped( "%s", message );
                            ImGui::PopStyleColor();
                        }
                        else
                        {
                            if ( !narrow )
                            {
                                ImGui::TextWrapped( "%s", project->_name.c_str() );
                            }
                            if ( !project->_sceneError.empty() )
                            {
                                ImGui::TextWrapped( "%s", project->_sceneError.c_str() );
                            }
                            if ( project->_scenes.empty() )
                            {
                                ImGui::TextDisabled( "%s", PM_TEXT( "PM_LABEL_NO_SCENES_IN_PROJECT", "No scenes found in this project." ) );
                            }
                            else
                            {
                                const F32 tileSpacing  = style.ItemSpacing.x;
                                const F32 tileMinWidth = 13.f * unit;
                                const F32 gridWidth    = ImGui::GetContentRegionAvail().x + tileSpacing;
                                const I32 columns      = std::clamp( Divide::to_I32( gridWidth / ( tileMinWidth + tileSpacing ) ), 1, 12 );
                                ImGui::PushStyleVar( ImGuiStyleVar_CellPadding, style.FramePadding );
                                if ( ImGui::BeginTable( "##sceneTiles", columns, ImGuiTableFlags_SizingStretchSame ) )
                                {
                                    for ( size_t i = 0u; i < project->_scenes.size(); ++i )
                                    {
                                        const Divide::StartupLaunch::SceneCandidate& scene = project->_scenes[i];
                                        ImGui::TableNextColumn();
                                        ImGui::PushID( Divide::to_I32( i ) );
                                        if ( SceneTile( scene, previews._tiles[i], scene._name == selectedSceneName ) )
                                        {
                                            g_globalMessage.clear();
                                            selectedSceneName = scene._name;
                                        }
                                        ImGui::PopID();
                                    }
                                    ImGui::EndTable();
                                }
                                ImGui::PopStyleVar();
                            }
                        }
                    }
                    ImGui::EndChild();
                }

                bool showLaunchResult = false;
                {
                    ProjectEntry* launchProject = currentProject();
                    const auto* launchScene = launchProject == nullptr ? nullptr : launchProject->findScene( selectedSceneName );
                    const bool sceneLaunchable = launchScene != nullptr && launchScene->_launchable;
                    const bool launchBlocked = !sceneLaunchable;
                    const F32 launchWidth = 8.f * unit;
                    const F32 modeWidth   = 5.5f * unit;
                    const F32 statusWidth = stacked ? available : available - launchWidth - 2.f * modeWidth - 3.f * gap;
                    const char* status = sceneLaunchable ? selectedSceneName.c_str() : PM_TEXT( "PM_LABEL_NO_SCENE_SELECTED", "No scene selected" );
                    if ( !g_globalMessage.empty() )
                    {
                        status = g_globalMessage.c_str();
                    }
                    const ImVec2 statusSize( statusWidth, stacked ? unit : frame );
                    const ImVec2 pos = ImGui::GetCursorScreenPos();
                    ImGui::Dummy( statusSize );
                    ImDrawList* draw = ImGui::GetWindowDrawList();
                    draw->PushClipRect( pos, ImGui::GetItemRectMax(), true );
                    const F32 statusY = pos.y + ( statusSize.y - unit ) * 0.5f;
                    F32 statusX = pos.x;
                    if ( sceneLaunchable && g_globalMessage.empty() )
                    {
                        draw->AddText( ImVec2( statusX, statusY ),
                                       ImGui::GetColorU32( Divide::Util::ThemeColours::Current()._playing ),
                                       ICON_FK_CHECK );
                        statusX += unit + gap;
                    }
                    draw->AddText( ImVec2( statusX, statusY ), ImGui::GetColorU32( ImGuiCol_Text ), status );
                    draw->PopClipRect();
                    if ( ImGui::IsItemHovered() )
                    {
                        ImGui::BeginTooltip();
                        ImGui::PushTextWrapPos( std::min( available, 36.f * unit ) );
                        ImGui::TextUnformatted( status );
                        ImGui::PopTextWrapPos();
                        ImGui::EndTooltip();
                    }
                    if ( !stacked )
                    {
                        ImGui::SameLine();
                    }
                    for ( const LaunchMode mode : { LaunchMode::EDITOR, LaunchMode::GAME } )
                    {
                        const bool selected = launchMode == mode;
                        ImGui::PushStyleColor( ImGuiCol_Button, style.Colors[selected ? ImGuiCol_Header : ImGuiCol_Button] );
                        ImGui::PushStyleColor( ImGuiCol_Border, selected ? Divide::Util::ThemeColours::Current()._accent
                                                                       : style.Colors[ImGuiCol_Border] );
                        const Divide::Str<128> label = mode == LaunchMode::EDITOR
                            ? Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_WRENCH "  {}", PM_TEXT( "PM_BUTTON_EDITOR_MODE", "Editor" ) )
                            : Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_GAMEPAD "  {}", PM_TEXT( "PM_BUTTON_GAME_MODE", "Game" ) );
                        if ( ImGui::Button( label.c_str(), ImVec2( modeWidth, frame ) ) )
                        {
                            launchMode = mode;
                        }
                        ImGui::PopStyleColor( 2 );
                        ImGui::SameLine();
                    }

                    ImGui::SetCursorPosX( ImGui::GetWindowWidth() - style.WindowPadding.x - launchWidth );
                    ImGui::BeginDisabled( launchBlocked );
                    const Divide::Str<128> launchLabel = Divide::Util::StringFormat<Divide::Str<128>>( ICON_FK_PLAY "  {}", PM_TEXT( "PM_BUTTON_LAUNCH", "Launch" ) );
                    const bool launchPressed = Divide::Util::ConfirmButton( launchLabel.c_str(), ImVec2( launchWidth, frame ) );
                    ImGui::EndDisabled();
                    if ( launchPressed )
                    {
                        switch ( launchMode )
                        {
                            case LaunchMode::GAME:
                            case LaunchMode::EDITOR:
                            {
                                if ( !sceneLaunchable )
                                {
                                    g_globalMessage = PM_TEXT( "PM_TOOLTIP_SELECT_PROJECT_AND_SCENE", "Select a project and a launchable scene first!" );
                                    break;
                                }

                                Divide::StartupLaunch::SceneDiscovery discovery;
                                const bool dispatched = Divide::Launcher::DispatchLaunchIfSceneAvailable(
                                    launchProject->_path / PathFromUtf8( launchProject->_name.c_str() ),
                                    selectedSceneName,
                                    discovery,
                                    [launchProject, &selectedSceneName, launchMode, &processes, &launchResultMessage, &showLaunchResult]()
                                    {
                                        const Divide::StartupLaunch::LaunchRequest request{ launchProject->_name, selectedSceneName, launchMode == LaunchMode::EDITOR };
                                        const auto [msg, error] = LaunchEngine( request, g_projectPath, processes );
                                        g_globalMessage = msg;
                                        launchResultMessage = msg;
                                        showLaunchResult = !error;
                                    } );
                                previews._dirty = true;
                                launchProject->_scenes = std::move( discovery._scenes );
                                launchProject->_sceneError = std::move( discovery._error );
                                if ( !dispatched )
                                {
                                    g_globalMessage = PM_TEXT( "PM_ERROR_SCENE_NO_LONGER_LAUNCHABLE", "The selected scene is no longer launchable. Reselect the project to refresh its scenes." );
                                }
                            } break;
                            default: break;
                        }
                    }
                    if ( launchBlocked && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && ImGui::BeginTooltip() )
                    {
                        ImGui::TextUnformatted( PM_TEXT( "PM_TOOLTIP_SELECT_PROJECT_AND_SCENE", "Select a project and a launchable scene first!" ) );
                        ImGui::EndTooltip();
                    }
                    else if ( launchMode == LaunchMode::EDITOR )
                    {
                        SetTooltip( PM_TEXT( "PM_TOOLTIP_LAUNCH_EDITOR", "Launch the selected project in the editor." ) );
                    }
                    else
                    {
                        SetTooltip( PM_TEXT( "PM_TOOLTIP_LAUNCH_GAME", "Play the selected project." ) );
                    }
                }

                if ( showLaunchResult )
                {
                    ImGui::OpenPopup( "##launchResult" );
                }
                if ( beginModal( "##launchResult" ) )
                {
                    ImGui::PushTextWrapPos( std::min( 34.f * unit, available * 0.86f ) );
                    ImGui::TextWrapped( "%s", launchResultMessage.c_str() );
                    ImGui::PopTextWrapPos();
                    ImGui::Separator();
                    if ( ImGui::Button( PM_TEXT( "PM_BUTTON_CONTINUE", "Continue" ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if ( ImGui::Button( PM_TEXT( "PM_BUTTON_CLOSE", "Close Project Manager" ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        isOpen = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::EndPopup();
                }
            }
            ImGui::End();
        }

        if ( !isOpen )
        {
            done = true;
        }

        ImGui::Render();
        SDL_SetRenderScale( renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y );
        const ImVec4& background = style.Colors[ImGuiCol_WindowBg];
        SDL_SetRenderDrawColorFloat( renderer, background.x, background.y, background.z, background.w );
        SDL_RenderClear( renderer );
        ImGui_ImplSDLRenderer3_RenderDrawData( ImGui::GetDrawData(), renderer );
        SDL_ASSERT( SDL_RenderPresent( renderer ) );

        if ( requestedTheme != appearance._theme )
        {
            appearance._theme = requestedTheme;
            ApplyAppearance( window, appearance );
            std::string error;
            if ( !Divide::EditorTheme::SavePreference( Divide::ResourcePath{ g_projectPath / USER_DATA_FOLDER_NAME / EDITOR_FOLDER_NAME }, requestedTheme, error ) )
            {
                g_globalMessage = PM_FORMAT( "PM_ERROR_SAVE_THEME", "Theme applied for this session. Could not save UserData/Editor/Editor.xml: {}", error );
            }
        }
    }

    // Cleanup
    Divide::Locale::Clear();
    processes.clear();
    previews.refresh( nullptr, renderer );
    imageDB.clear();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    SDL_DestroyRenderer( renderer );
    SDL_DestroyWindow( window );
    SDL_Quit();

    return 0;
}
