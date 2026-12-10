// ProjectManager.cpp : Defines the entry point for the application.

#include "ProjectManager.h"
#include "SceneLaunch.h"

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
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_process.h>
#include <SDL3/SDL_main.h>
#include <fmt/core.h>


#include "Core/Headers/StartupLaunch.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Utility/Headers/XMLNode.h"

#include <ImGuiMisc/imguistyleserializer/imguistyleserializer.h>
#include <imgui_stdlib.h>

#if defined(IS_WINDOWS_BUILD)
#define _WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

struct Image
{
    explicit Image( const std::filesystem::path& path, SDL_Renderer* renderer );
    ~Image();

    const std::filesystem::path _path;
    SDL_Surface* _surface = nullptr;
    SDL_Texture* _texture = nullptr;
    int _width = 1, _height = 1;
    Sint64 _access = 0;
    SDL_PixelFormat _format;
    float _aspectRatio = 1.f;

    bool operator==( const Image& other ) const noexcept;
};

using Image_ptr = std::shared_ptr<Image>;
using ImageDB = std::vector<Image_ptr>;

struct ProjectEntry
{
    std::string _name;
    std::filesystem::path _path;
    bool _isDefault{ false };
    std::weak_ptr<Image> _logo;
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

template<typename T>
static T* SDL_ASSERT( T* object)
{
    if (object == nullptr)
    {
        printf("%s", fmt::format(ERRORS[9], SDL_GetError()).c_str());
        assert(false);
    }

    return object;
}

static void SDL_ASSERT( const bool condition )
{
    if ( !condition )
    {
        printf("%s", fmt::format(ERRORS[9], SDL_GetError()).c_str());
        assert(false);
    }
}

Image::Image( const std::filesystem::path& path, SDL_Renderer* renderer )
    : _path( path )
{
    std::unique_ptr<SDL_Surface, decltype( &SDL_DestroySurface )> surface(
        IMG_Load( Divide::StartupLaunch::Utf8Name( path ).c_str() ), SDL_DestroySurface );
    if ( surface == nullptr )
    {
        throw std::runtime_error( SDL_GetError() );
    }
    std::unique_ptr<SDL_Texture, decltype( &SDL_DestroyTexture )> texture(
        SDL_CreateTextureFromSurface( renderer, surface.get() ), SDL_DestroyTexture );
    if ( texture == nullptr )
    {
        throw std::runtime_error( SDL_GetError() );
    }

    float w = 0.f, h = 0.f;
    if ( !SDL_GetTextureSize( texture.get(), &w, &h ) || w <= 0.f || h <= 0.f )
    {
        throw std::runtime_error( SDL_GetError() );
    }
    _width = static_cast<int>(std::floor(w));
    _height = static_cast<int>(std::floor(h));
    SDL_PropertiesID properties = SDL_GetTextureProperties(texture.get());
    _aspectRatio = _width / float( _height );
    _format = (SDL_PixelFormat)SDL_GetNumberProperty(properties, SDL_PROP_TEXTURE_FORMAT_NUMBER, 0);
    _access = SDL_GetNumberProperty(properties, SDL_PROP_TEXTURE_ACCESS_NUMBER, 0);
    _surface = surface.release();
    _texture = texture.release();
}

Image::~Image()
{
    SDL_DestroyTexture( _texture );
    SDL_DestroySurface( _surface );
}

bool Image::operator==( const Image& other ) const noexcept
{
    return _path == other._path;
}

static std::string g_globalMessage = "";
static std::stack<bool> g_readOnlyFaded;
static std::filesystem::path g_projectPath;
static std::filesystem::path g_iconsPath;

static void SetTooltip( const char* text )
{
    if ( ImGui::IsItemHovered() )
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted( text );
        ImGui::EndTooltip();
    }
}

static std::weak_ptr<Image> loadImage( const std::filesystem::path& targetPath, SDL_Renderer* renderer, ImageDB& imageDB )
{
    for ( const Image_ptr& image : imageDB )
    {
        if ( image->_path == targetPath )
        {
            return image;
        }
    }

    return imageDB.emplace_back( std::make_shared<Image>( targetPath, renderer ) );
}

static Divide::XML::Document GetXmlTree( const std::filesystem::path& filePath )
{
    Divide::XML::Document document{ Divide::XML::KeyCase::INSENSITIVE };
    Divide::string error;
    if ( !document.load( Divide::ResourcePath{ filePath }, Divide::XML::Whitespace::KEEP, &error ) )
    {
        g_globalMessage = fmt::format( ERRORS[7], filePath.string(), error.c_str() );
    }

    return document;
}

static void populateProjects( ProjectDB& projects, SDL_Renderer* renderer, ImageDB& imageDB )
{
    projects.clear();
    const auto projectsRoot = g_projectPath / PROJECTS_FOLDER_NAME;
    std::weak_ptr<Image> defaultLogo;
    try
    {
        defaultLogo = loadImage( g_iconsPath / DEFAULT_ICON_NAME, renderer, imageDB );
    }
    catch ( const std::runtime_error& e )
    {
        g_globalMessage = fmt::format( "Cannot load default project icon; using a placeholder: {}", e.what() );
        std::fprintf( stderr, "%s\n", g_globalMessage.c_str() );
    }
    std::string listingError;
    for ( const std::string& name : Divide::StartupLaunch::ListFolderNames( projectsRoot, listingError ) )
    {
        ProjectEntry& entry = projects.emplace_back();
        entry._name = name;
        entry._path = projectsRoot;
        entry._isDefault = name == Divide::Config::DEFAULT_PROJECT_NAME;
        entry._logo = defaultLogo;
        if ( name.size() > Divide::StartupLaunch::MAX_NAME_BYTES )
        {
            entry._sceneError = fmt::format( "Project name exceeds {} bytes", Divide::StartupLaunch::MAX_NAME_BYTES );
            continue;
        }

        const auto root = projectsRoot / name;
        const auto configPath = root / PROJECT_CONFIG_FILE_NAME;
        Divide::FileSystemEntryType configType = Divide::FileSystemEntryType::NONE;
        const Divide::FileError configError = Divide::getEntryType( Divide::ResourcePath{ configPath }, configType );
        if ( configType == Divide::FileSystemEntryType::FILE )
        {
            const Divide::XML::Document document = GetXmlTree( configPath );
            const Divide::XML::Node config = document.root().child( "config" );
            entry._startupScene = config.child( "startupScene" ).textOr( entry._startupScene );
            const std::string logo = Divide::Util::Trim( std::string{ config.child( "logo" ).text() } );
            if ( !logo.empty() )
            {
                try
                {
                    entry._logo = loadImage( root / logo, renderer, imageDB );
                }
                catch ( const std::runtime_error& e )
                {
                    g_globalMessage = fmt::format( "Cannot load logo [ {} ] for [ {} ]: {}", logo, name, e.what() );
                }
            }
        }
        else if ( configError != Divide::FileError::NONE )
        {
            g_globalMessage = fmt::format( ERRORS[7], Divide::StartupLaunch::Utf8Name( configPath ), Divide::Names::fileError[Divide::to_base( configError )] );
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

static std::filesystem::path PathFromUtf8( const char* utf8 )
{
    const std::string_view text{ utf8 };
    return std::filesystem::path{ std::u8string{ reinterpret_cast<const char8_t*>(text.data()), text.size() } };
}

static bool IsExecutableFile( const std::filesystem::path& path )
{
    return Divide::fileIsExecutable( Divide::ResourcePath{ path } );
}

// Falls back to the input if the working directory cannot be read
static std::filesystem::path AbsolutePath( const std::filesystem::path& path )
{
    Divide::ResourcePath absolutePath;
    return Divide::getAbsolutePath( Divide::ResourcePath{ path }, absolutePath ) == Divide::FileError::NONE ? absolutePath.fileSystemPath() : path;
}

#if defined(IS_WINDOWS_BUILD)
static std::wstring GetWindowsEnvironmentValue( const wchar_t* name )
{
    const DWORD requiredLength = GetEnvironmentVariableW( name, nullptr, 0 );
    if ( requiredLength == 0 )
    {
        return {};
    }

    std::wstring value( requiredLength, L'\0' );
    const DWORD copiedLength = GetEnvironmentVariableW( name, value.data(), requiredLength );
    if ( copiedLength == 0 || copiedLength >= requiredLength )
    {
        return {};
    }

    value.resize( copiedLength );
    return value;
}
#endif

static std::filesystem::path FindVSCodeExecutable()
{
#if defined(IS_WINDOWS_BUILD)
    const std::filesystem::path localAppData = GetWindowsEnvironmentValue( L"LOCALAPPDATA" );
    const std::filesystem::path programFiles = GetWindowsEnvironmentValue( L"ProgramFiles" );
    const std::filesystem::path programFilesX86 = GetWindowsEnvironmentValue( L"ProgramFiles(x86)" );
    const std::filesystem::path localPrograms = localAppData.empty() ? std::filesystem::path{} : localAppData / L"Programs";
    for ( const std::filesystem::path& installBase : { localPrograms, programFiles, programFilesX86 } )
    {
        if ( installBase.empty() )
        {
            continue;
        }

        for ( const wchar_t* installFolder : { L"Microsoft VS Code", L"Microsoft VS Code Insiders" } )
        {
            for ( const wchar_t* executableName : { L"Code.exe", L"Code - Insiders.exe" } )
            {
                const std::filesystem::path candidate = installBase / installFolder / executableName;
                if ( IsExecutableFile( candidate ) )
                {
                    return AbsolutePath( candidate );
                }
            }
        }
    }

    const std::wstring pathValue = GetWindowsEnvironmentValue( L"PATH" );
    size_t start = 0;
    while ( start < pathValue.size() )
    {
        const size_t end = pathValue.find( L';', start );
        std::wstring directoryValue = pathValue.substr( start, end == std::wstring::npos ? std::wstring::npos : end - start );
        start = end == std::wstring::npos ? pathValue.size() : end + 1;
        if ( directoryValue.empty() )
        {
            continue;
        }
        if ( directoryValue.size() > 1 && directoryValue.front() == L'"' && directoryValue.back() == L'"' )
        {
            directoryValue = directoryValue.substr( 1, directoryValue.size() - 2 );
        }

        const std::filesystem::path directory = directoryValue;
        for ( const wchar_t* executableName : { L"Code.exe", L"code.exe", L"Code - Insiders.exe", L"code-insiders.exe" } )
        {
            const std::filesystem::path candidate = directory / executableName;
            if ( IsExecutableFile( candidate ) )
            {
                return AbsolutePath( candidate );
            }
            if ( directory.filename() == L"bin" )
            {
                const std::filesystem::path parentCandidate = directory.parent_path() / executableName;
                if ( IsExecutableFile( parentCandidate ) )
                {
                    return AbsolutePath( parentCandidate );
                }
            }
        }
    }
#else
    const char* pathValue = std::getenv( "PATH" );
    if ( pathValue == nullptr )
    {
        return {};
    }

    const std::string_view pathList{ pathValue };
    size_t start = 0;
    while ( start < pathList.size() )
    {
        const size_t end = pathList.find( ':', start );
        const std::string_view directoryName = pathList.substr( start, end == std::string_view::npos ? std::string_view::npos : end - start );
        start = end == std::string_view::npos ? pathList.size() : end + 1;
        if ( directoryName.empty() )
        {
            continue;
        }

        const std::filesystem::path directory{ directoryName };
        for ( const char* executableName : { "code", "code-insiders" } )
        {
            const std::filesystem::path candidate = directory / executableName;
            if ( IsExecutableFile( candidate ) )
            {
                return AbsolutePath( candidate );
            }
        }
    }
#endif

    return {};
}

struct LaunchedProcess
{
    std::unique_ptr<SDL_Process, decltype( &SDL_DestroyProcess )> _process;
    std::string _name;
    bool _engine;
};

[[nodiscard]] static std::pair<std::string, bool> OpenInVSCode( const std::filesystem::path& executablePath,
                                                                const std::filesystem::path& workspacePath,
                                                                std::vector<LaunchedProcess>& processes )
{
    const std::string executableUtf8 = Divide::StartupLaunch::Utf8Name( executablePath );
    const std::string workspaceUtf8 = Divide::StartupLaunch::Utf8Name( workspacePath );
    const char* argv[] = { executableUtf8.c_str(), "--new-window", workspaceUtf8.c_str(), nullptr };

    const SDL_PropertiesID properties = SDL_CreateProperties();
    SDL_Process* process = nullptr;
    if ( properties != 0 &&
         SDL_SetPointerProperty( properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv ) &&
         SDL_SetStringProperty( properties, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, workspaceUtf8.c_str() ) )
    {
        process = SDL_CreateProcessWithProperties( properties );
    }
    if ( process == nullptr )
    {
        const auto message = fmt::format( ERRORS[12], executableUtf8, SDL_GetError() );
        SDL_DestroyProperties( properties );
        return { message, true };
    }
    SDL_DestroyProperties( properties );
    processes.push_back( { { process, &SDL_DestroyProcess }, "VS Code", false } );

    return { fmt::format( "Opened Visual Studio Code for workspace [ {} ].", workspaceUtf8 ), false };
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
        return { fmt::format( ERRORS[10], SDL_GetError() ), true };
    }

    const std::filesystem::path enginePath = PathFromUtf8( basePath ) / ENGINE_EXECUTABLE_NAME;
    if ( !Divide::fileExists( Divide::ResourcePath{ enginePath } ) )
    {
        return { fmt::format( ERRORS[11], Divide::StartupLaunch::Utf8Name( enginePath ) ), true };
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
        const auto message = fmt::format( ERRORS[12], engineUtf8, SDL_GetError() );
        SDL_DestroyProperties( properties );
        return { message, true };
    }
    SDL_DestroyProperties( properties );

    processes.push_back( { { process, &SDL_DestroyProcess }, ENGINE_EXECUTABLE_NAME, true } );

    return { fmt::format( LAUNCH_ENGINE_MSG, ENGINE_EXECUTABLE_NAME, request._project, request._scene, request._editorMode ? EDITOR_MODE_LABEL : GAME_MODE_LABEL ), false };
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
        SDL_ShowSimpleMessageBox( SDL_MESSAGEBOX_ERROR, WINDOW_TITLE, "Cannot find Projects above the working directory or manager executable.", nullptr );
        return EXIT_FAILURE;
    }
    g_iconsPath = g_projectPath / ASSESTS_FOLDER_NAME / ICONS_FOLDER_NAME;

    // Setup SDL
    SDL_ASSERT(SDL_Init( SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) );

    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "1" );

    // Create window with SDL_Renderer graphics context
    SDL_Window* window = SDL_ASSERT(SDL_CreateWindow( WINDOW_TITLE, 1280, 720, SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIGH_PIXEL_DENSITY));
    SDL_Rect dragArea{ 0, 0, 0, 0 };
    if ( !SDL_SetWindowHitTest( window, []( SDL_Window*, const SDL_Point* point, void* data )
         {
             return SDL_PointInRect( point, static_cast<const SDL_Rect*>( data ) ) ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
         }, &dragArea ) )
    {
        fprintf( stderr, "Cannot enable launcher header dragging: %s\n", SDL_GetError() );
        SDL_ASSERT( SDL_SetWindowBordered( window, true ) );
    }
    SDL_Renderer* renderer = SDL_ASSERT(SDL_CreateRenderer( window, nullptr));

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;     // Enable Keyboard Controls
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;      // Enable Gamepad Controls

    // Setup Dear ImGui style
    ImGui::StyleColorsDark();
    ImGui::ResetStyle( ImGuiStyle_Dracula );
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2( 16.f, 14.f );
    style.FramePadding = ImVec2( 10.f, 7.f );
    style.ItemSpacing = ImVec2( 9.f, 8.f );
    style.ItemInnerSpacing = ImVec2( 8.f, 6.f );
    style.ScrollbarSize = 13.f;
    style.WindowBorderSize = 0.f;
    style.ChildBorderSize = 1.f;
    style.FrameBorderSize = 0.f;
    style.PopupBorderSize = 1.f;
    style.WindowRounding = 0.f;
    style.ChildRounding = 8.f;
    style.FrameRounding = 6.f;
    style.PopupRounding = 8.f;
    style.ScrollbarRounding = 8.f;
    style.GrabRounding = 6.f;

    const ImVec4 brandTeal( 0.30f, 0.78f, 0.73f, 1.f );
    const ImVec4 brandAmber( 0.95f, 0.68f, 0.34f, 1.f );
    style.Colors[ImGuiCol_Text] = ImVec4( 0.91f, 0.93f, 0.95f, 1.f );
    style.Colors[ImGuiCol_TextDisabled] = ImVec4( 0.55f, 0.61f, 0.66f, 1.f );
    style.Colors[ImGuiCol_WindowBg] = ImVec4( 0.055f, 0.067f, 0.080f, 1.f );
    style.Colors[ImGuiCol_ChildBg] = ImVec4( 0.075f, 0.090f, 0.105f, 1.f );
    style.Colors[ImGuiCol_PopupBg] = ImVec4( 0.105f, 0.125f, 0.140f, 1.f );
    style.Colors[ImGuiCol_Border] = ImVec4( 0.190f, 0.235f, 0.255f, 1.f );
    style.Colors[ImGuiCol_BorderShadow] = ImVec4( 0.f, 0.f, 0.f, 0.f );
    style.Colors[ImGuiCol_FrameBg] = ImVec4( 0.110f, 0.140f, 0.155f, 1.f );
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4( 0.145f, 0.200f, 0.205f, 1.f );
    style.Colors[ImGuiCol_FrameBgActive] = ImVec4( 0.165f, 0.235f, 0.235f, 1.f );
    style.Colors[ImGuiCol_TitleBg] = ImVec4( 0.060f, 0.075f, 0.085f, 1.f );
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4( 0.080f, 0.105f, 0.115f, 1.f );
    style.Colors[ImGuiCol_MenuBarBg] = ImVec4( 0.075f, 0.090f, 0.105f, 1.f );
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4( 0.055f, 0.067f, 0.080f, 1.f );
    style.Colors[ImGuiCol_ScrollbarGrab] = ImVec4( 0.230f, 0.285f, 0.305f, 1.f );
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4( 0.320f, 0.405f, 0.415f, 1.f );
    style.Colors[ImGuiCol_ScrollbarGrabActive] = brandTeal;
    style.Colors[ImGuiCol_CheckMark] = brandTeal;
    style.Colors[ImGuiCol_SliderGrab] = brandTeal;
    style.Colors[ImGuiCol_SliderGrabActive] = brandAmber;
    style.Colors[ImGuiCol_Button] = ImVec4( 0.125f, 0.165f, 0.180f, 1.f );
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4( 0.175f, 0.245f, 0.250f, 1.f );
    style.Colors[ImGuiCol_ButtonActive] = ImVec4( 0.205f, 0.305f, 0.300f, 1.f );
    style.Colors[ImGuiCol_Header] = ImVec4( 0.120f, 0.185f, 0.190f, 1.f );
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4( 0.150f, 0.235f, 0.235f, 1.f );
    style.Colors[ImGuiCol_HeaderActive] = ImVec4( 0.145f, 0.275f, 0.270f, 1.f );
    style.Colors[ImGuiCol_Separator] = ImVec4( 0.190f, 0.235f, 0.255f, 1.f );
    style.Colors[ImGuiCol_SeparatorHovered] = brandTeal;
    style.Colors[ImGuiCol_SeparatorActive] = brandAmber;
    ImFontConfig interfaceFont{};
    interfaceFont.Flags |= ImFontFlags_NoLoadError;
    const auto interfaceFontPath = g_projectPath / ASSESTS_FOLDER_NAME / "gui" / "fonts" / "OpenSans.ttf";
    if ( !Divide::fileExists( Divide::ResourcePath{ interfaceFontPath } ) ||
         io.Fonts->AddFontFromFileTTF( Divide::StartupLaunch::Utf8Name( interfaceFontPath ).c_str(), 15.f, &interfaceFont ) == nullptr )
    {
        g_globalMessage = "Cannot load OpenSans.ttf; using the default interface font.";
        io.Fonts->AddFontDefault();
    }
    ImFontConfig fallbackFont{};
    fallbackFont.MergeMode = true;
    fallbackFont.Flags |= ImFontFlags_NoLoadError;
    for ( const char* font : { "DejaVuSans.ttf", "DroidSansJapanese.ttf" } )
    {
        const auto fontPath = g_projectPath / ASSESTS_FOLDER_NAME / "gui" / "fonts" / font;
        if ( !Divide::fileExists( Divide::ResourcePath{ fontPath } ) ||
             io.Fonts->AddFontFromFileTTF( fontPath.string().c_str(), 0.f, &fallbackFont ) == nullptr )
        {
            g_globalMessage = fmt::format( "Cannot load fallback font [ {} ]; some names may have missing glyphs.", font );
        }
    }

    // Setup Platform/Renderer backends
    ImGui_ImplSDL3_InitForSDLRenderer( window, renderer );
    ImGui_ImplSDLRenderer3_Init( renderer );

    constexpr uint8_t iconImageSize = 32u;
    constexpr uint8_t logoImageSize = 116u;
    //constexpr uint8_t projectImageSize = 128u;

    ImageDB imageDB;
    Image* divideLogo = loadImage( g_iconsPath / ICONS[1], renderer, imageDB ).lock().get();
    const auto loadActionIcon = [&]( const char* name ) -> Image*
    {
        for ( const auto& path : { g_iconsPath / ICONS_INV_FOLDER_NAME / name, g_iconsPath / name } )
        {
            try
            {
                return loadImage( path, renderer, imageDB ).lock().get();
            }
            catch ( const std::runtime_error& e )
            {
                std::fprintf( stderr, "Cannot load icon [ %s ]: %s\n", Divide::StartupLaunch::Utf8Name( path ).c_str(), e.what() );
            }
        }
        return nullptr;
    };
    Image* newProjectIcon = loadActionIcon( ICONS[0] );
    Image* launchIcon = loadActionIcon( ICONS[2] );
    const std::filesystem::path vsCodeExecutable = FindVSCodeExecutable();
    Image* sceneIcon = nullptr;
    try
    {
        sceneIcon = loadImage( g_iconsPath / "file_icon.png", renderer, imageDB ).lock().get();
    }
    catch ( const std::runtime_error& e )
    {
        g_globalMessage = fmt::format( "Cannot load scene icon; using the built-in placeholder: {}", e.what() );
        std::fprintf( stderr, "%s\n", g_globalMessage.c_str() );
    }

    ProjectDB projects;
    populateProjects( projects, renderer, imageDB);
    ProjectEntry* defaultProject = getDefaultProject( projects );

    // Selection is stored by name so it survives project-list refreshes that invalidate entry addresses.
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
        auto discovery = Divide::StartupLaunch::DiscoverScenes( project._path / project._name );
        project._scenes = std::move( discovery._scenes );
        project._sceneError = std::move( discovery._error );
    };

    const auto setSelected = [&]( const ProjectEntry* project )
    {
        selectedProjectName = project != nullptr ? project->_name : std::string{};
        selectedSceneName = project != nullptr ? project->defaultSceneName() : std::string{};
    };

    // Keeps the selected project and scene when they still exist and can be launched, otherwise re-chooses the scene.
    const auto reconcileSelection = [&]()
    {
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

    LaunchMode launch_mode = LaunchMode::GAME;

    const auto OnProjectsUpdated = [&]()
    {
        populateProjects( projects, renderer, imageDB);
        defaultProject = getDefaultProject( projects );
        reconcileSelection();
    };

    // Main loop
    std::vector<LaunchedProcess> processes;
    std::string launchResultMessage;
    bool done = false;
    while ( !done )
    {
        std::erase_if( processes, []( LaunchedProcess& process )
        {
            int exitCode = 0;
            if ( !SDL_WaitProcess( process._process.get(), false, &exitCode ) )
            {
                return false;
            }
            if ( exitCode != 0 )
            {
                g_globalMessage = fmt::format( "{} exited with code {}.{}", process._name, exitCode,
                                              process._engine ? " Check Logs/errors.log and Logs/console.log." : "" );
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
                case SDL_EVENT_QUIT: done = true; break;
                case SDL_EVENT_KEY_UP:
                {
                    if ( event.key.key == SDLK_ESCAPE)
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

        // Start the Dear ImGui frame
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        bool p_open = true;
        {
            static char InputBuf[256];
            static size_t InputLen = 0u;

            const auto DuplicateProject = [&projects, setSelected, OnProjectsUpdated]( const ProjectEntry srcProject, const char* targetProjectName )
            {
                const Divide::ResourcePath targetPath{ srcProject._path / PathFromUtf8( targetProjectName ) };

                bool ret = false;
                if ( !Divide::entryExists( targetPath ) )
                {
                    const Divide::FileError copyError = Divide::copyDirectory( Divide::ResourcePath{ srcProject._path / PathFromUtf8( srcProject._name.c_str() ) }, targetPath, true, false );
                    if ( copyError == Divide::FileError::NONE )
                    {
                        OnProjectsUpdated();
                        setSelected( getProjectByName( projects, targetProjectName ) );
                        ret = true;
                    }
                    else
                    {
                        g_globalMessage = fmt::format( ERRORS[6], srcProject._name.c_str(), Divide::Names::fileError[Divide::to_base( copyError )] );
                    }
                }
                else
                {
                    g_globalMessage = fmt::format( DUPLICATE_ENTRY_ERROR, InputBuf );
                }

                memset( InputBuf, 0, sizeof( InputBuf ) );
                InputLen = 0u;
                return ret;
            };


            const auto ShowYesNoModal = []( const char* name, const char* text, bool showNameInput )
            {
                bool confirmed = false;
                if ( ImGui::BeginPopupModal( name, NULL, ImGuiWindowFlags_AlwaysAutoResize ) )
                {

                    ImGui::TextUnformatted( text );
                    ImGui::Separator();

                    if ( showNameInput )
                    {
                        ImGui::Text( TARGET_PROJECT_NAME ); ImGui::SameLine();
                        if ( ImGui::InputText( "##targetName", InputBuf, IM_ARRAYSIZE( InputBuf ) ) )
                        {
                            InputLen = strlen( InputBuf );
                        }
                    }

                    ImGui::Separator();

                    if ( ImGui::Button( MODEL_NO_BUTTON_LABEL, ImVec2( 120, 0 ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::SameLine();
                    if ( showNameInput && InputLen == 0 )
                    {
                        ImGui::BeginDisabled();
                    }
                    if ( ImGui::Button( MODEL_YES_BUTTON_LABEL, ImVec2( 120, 0 ) ) )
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

            static bool use_work_area = true;
            static ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;

            // We demonstrate using the full viewport area or the work area (without menu-bars, task-bars etc.)
            // Based on your use case you may want one or the other.
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos( use_work_area ? viewport->WorkPos : viewport->Pos );
            ImGui::SetNextWindowSize( use_work_area ? viewport->WorkSize : viewport->Size );

            if ( ImGui::Begin( "##projectManager", &p_open, flags ) )
            {
                const ImVec2 windowPos = ImGui::GetWindowPos();
                const ImVec2 windowSize = ImGui::GetWindowSize();
                ImGui::GetWindowDrawList()->AddRectFilledMultiColor(
                    windowPos,
                    ImVec2( windowPos.x + windowSize.x, windowPos.y + 3.f ),
                    ImGui::GetColorU32( brandAmber ),
                    ImGui::GetColorU32( brandTeal ),
                    ImGui::GetColorU32( brandTeal ),
                    ImGui::GetColorU32( brandAmber ) );

                const ImVec2 logoSize = ImVec2( logoImageSize, logoImageSize / divideLogo->_aspectRatio );
                ImGui::Image( (ImTextureID)(intptr_t)divideLogo->_texture, logoSize );
                SetTooltip( COPYRIGHT_NOTICE );
                ImGui::SameLine();
                ImGui::SetCursorPosY( ImGui::GetCursorPosY() + ( logoSize.y - ImGui::GetFrameHeight() ) * 0.5f );

                const ImVec2 iconSize( iconImageSize, iconImageSize );
                const ImVec2 vsCodeButtonSize( 148.f, iconSize.y + 8.f );
                const float closeButtonOffset = ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - iconImageSize - 15.f;
                const float vsCodeButtonOffset = closeButtonOffset - vsCodeButtonSize.x - ImGui::GetStyle().ItemSpacing.x;
                ImGui::SetCursorPosX( vsCodeButtonOffset );
                const bool vsCodeUnavailable = vsCodeExecutable.empty();
                if ( vsCodeUnavailable )
                {
                    ImGui::BeginDisabled();
                }
                const bool openVSCodePressed = ImGui::Button( "##openVSCode", vsCodeButtonSize );
                const ImVec2 vsCodeButtonMin = ImGui::GetItemRectMin();
                const ImVec2 vsCodeButtonMax = ImGui::GetItemRectMax();
                const ImVec2 vsCodeIconMin( vsCodeButtonMin.x + 10.f, vsCodeButtonMin.y + ( vsCodeButtonMax.y - vsCodeButtonMin.y - 20.f ) * 0.5f );
                const ImVec2 vsCodeIconMax( vsCodeIconMin.x + 20.f, vsCodeIconMin.y + 20.f );
                const ImU32 vsCodeIconColor = vsCodeUnavailable
                    ? ImGui::GetColorU32( ImGuiCol_TextDisabled )
                    : ImGui::GetColorU32( ImVec4( 0.20f, 0.49f, 0.68f, 1.f ) );
                ImGui::GetWindowDrawList()->AddRectFilled( vsCodeIconMin, vsCodeIconMax, vsCodeIconColor, 4.f );
                const ImVec2 vsCodeLabelSize = ImGui::CalcTextSize( "VS" );
                ImGui::GetWindowDrawList()->AddText( ImVec2( vsCodeIconMin.x + ( 20.f - vsCodeLabelSize.x ) * 0.5f,
                                                              vsCodeIconMin.y + ( 20.f - vsCodeLabelSize.y ) * 0.5f ),
                                                     ImGui::GetColorU32( ImGuiCol_Text ),
                                                     "VS" );
                ImGui::GetWindowDrawList()->AddText( ImVec2( vsCodeButtonMin.x + 38.f,
                                                              vsCodeButtonMin.y + ( vsCodeButtonMax.y - vsCodeButtonMin.y - ImGui::GetTextLineHeight() ) * 0.5f ),
                                                     ImGui::GetColorU32( vsCodeUnavailable ? ImGuiCol_TextDisabled : ImGuiCol_Text ),
                                                     "Open VS Code" );
                if ( vsCodeUnavailable )
                {
                    ImGui::EndDisabled();
                }
                if ( vsCodeUnavailable &&
                     ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) &&
                     ImGui::BeginItemTooltip() )
                {
                    ImGui::TextUnformatted( "Visual Studio Code was not detected. Install it or add its executable to PATH." );
                    ImGui::EndTooltip();
                }
                else
                {
                    SetTooltip( TOOLTIPS[11] );
                }
                if ( openVSCodePressed )
                {
                    g_globalMessage = OpenInVSCode( vsCodeExecutable, g_projectPath, processes ).first;
                }

                ImGui::SameLine( closeButtonOffset );
                ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.f, 0.f, 0.f, 0.f ) );
                if ( ImGui::Button( "##cancel", ImVec2( 40.f, 40.f ) ) )
                {
                    p_open = false;
                }
                const ImVec2 closeMin = ImGui::GetItemRectMin();
                const ImVec2 closeMax = ImGui::GetItemRectMax();
                const ImVec2 closeCentre( ( closeMin.x + closeMax.x ) * 0.5f, ( closeMin.y + closeMax.y ) * 0.5f );
                ImGui::GetWindowDrawList()->AddLine( ImVec2( closeCentre.x - 6.f, closeCentre.y - 6.f ),
                                                     ImVec2( closeCentre.x + 6.f, closeCentre.y + 6.f ),
                                                     ImGui::GetColorU32( ImGuiCol_Text ), 2.f );
                ImGui::GetWindowDrawList()->AddLine( ImVec2( closeCentre.x - 6.f, closeCentre.y + 6.f ),
                                                     ImVec2( closeCentre.x + 6.f, closeCentre.y - 6.f ),
                                                     ImGui::GetColorU32( ImGuiCol_Text ), 2.f );
                ImGui::PopStyleColor();
                SetTooltip( "Close Project Manager" );

                int windowWidth = 0, windowHeight = 0;
                SDL_GetWindowSize( window, &windowWidth, &windowHeight );
                dragArea = {};
                if ( io.DisplaySize.x > 0.f && io.DisplaySize.y > 0.f )
                {
                    dragArea.w = Divide::to_I32( vsCodeButtonOffset * windowWidth / io.DisplaySize.x );
                    dragArea.h = Divide::to_I32( ( ImGui::GetCursorPosY() - style.ItemSpacing.y ) * windowHeight / io.DisplaySize.y );
                }

                const ImVec2 browserSize( 0.f, ImGui::GetContentRegionAvail().y * 0.86f );
                float projectPaneLeft = ImGui::GetCursorScreenPos().x;
                if ( ImGui::BeginChild( "##browser", browserSize, ImGuiChildFlags_Borders, ImGuiWindowFlags_None ) )
                {
                    projectPaneLeft = ImGui::GetCursorScreenPos().x;
                    const float projectPaneWidth = std::clamp( ImGui::GetContentRegionAvail().x * 0.26f, 220.f, 340.f );
                    if ( ImGui::BeginChild( "##projectList", ImVec2( projectPaneWidth, 0.f ), ImGuiChildFlags_Borders, ImGuiWindowFlags_None ) )
                    {
                        if ( defaultProject == nullptr )
                        {
                            ImGui::BeginDisabled();
                        }
                        if ( ImGui::Button( "##newProject", ImVec2( -1.f, 38.f ) ) )
                        {
                            setSelected( nullptr );
                            ImGui::OpenPopup( CREATE_MODAL_NAME );
                        }
                        const ImVec2 newProjectMin = ImGui::GetItemRectMin();
                        const ImVec2 newProjectMax = ImGui::GetItemRectMax();
                        const ImVec2 newProjectIconMin( newProjectMin.x + 10.f, newProjectMin.y + 9.f );
                        const ImVec2 newProjectIconMax( newProjectIconMin.x + 20.f, newProjectIconMin.y + 20.f );
                        if ( newProjectIcon != nullptr )
                        {
                            ImGui::GetWindowDrawList()->AddImage( (ImTextureID)(intptr_t)newProjectIcon->_texture, newProjectIconMin, newProjectIconMax );
                        }
                        ImGui::GetWindowDrawList()->AddText( ImVec2( newProjectMin.x + 40.f, newProjectMin.y + ( newProjectMax.y - newProjectMin.y - ImGui::GetTextLineHeight() ) * 0.5f ),
                                                             ImGui::GetColorU32( ImGuiCol_Text ),
                                                             NEW_PROJECT_LABEL );
                        if ( defaultProject == nullptr )
                        {
                            ImGui::EndDisabled();
                            if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && ImGui::BeginTooltip() )
                            {
                                ImGui::TextUnformatted( "Restore Projects/Default to create a new project." );
                                ImGui::EndTooltip();
                            }
                        }
                        else
                        {
                            SetTooltip( TOOLTIPS[5] );
                        }
                        if ( ShowYesNoModal( CREATE_MODAL_NAME, CREATE_DESCRIPTION, true ) &&
                             defaultProject != nullptr && !DuplicateProject( *defaultProject, InputBuf ) )
                        {
                            ImGui::OpenPopup( CREATE_MODAL_NAME );
                        }

                        ImGui::Separator();
                        const float projectActionsHeight = 34.f + style.ItemSpacing.y * 2.f + 1.f;
                        ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 4.f, 4.f ) );
                        if ( ImGui::BeginChild( "##projectEntries", ImVec2( 0.f, -projectActionsHeight ), ImGuiChildFlags_AlwaysUseWindowPadding ) )
                        {
                            for ( ProjectEntry& project : projects )
                            {
                                ImGui::PushID( &project );
                                const bool isSelected = project._name == selectedProjectName;
                                if ( isSelected )
                                {
                                    ImGui::PushStyleColor( ImGuiCol_Header, ImVec4( 0.13f, 0.25f, 0.25f, 1.f ) );
                                }
                                const bool clicked = ImGui::Selectable( "##project", isSelected, 0, ImVec2( 0.f, 64.f ) );
                                if ( isSelected )
                                {
                                    ImGui::PopStyleColor();
                                }
                                const ImVec2 itemMin = ImGui::GetItemRectMin();
                                const ImVec2 itemMax = ImGui::GetItemRectMax();
                                const Image_ptr projectLogo = project._logo.lock();
                                if ( projectLogo != nullptr )
                                {
                                    const ImVec2 imageMin( itemMin.x + 8.f, itemMin.y + 8.f );
                                    const ImVec2 imageMax( imageMin.x + 48.f, imageMin.y + 48.f );
                                    ImGui::GetWindowDrawList()->AddImage( (ImTextureID)(intptr_t)projectLogo->_texture, imageMin, imageMax );
                                }
                                else
                                {
                                    ImGui::GetWindowDrawList()->AddRect( ImVec2( itemMin.x + 8.f, itemMin.y + 8.f ),
                                                                         ImVec2( itemMin.x + 56.f, itemMin.y + 56.f ),
                                                                         ImGui::GetColorU32( ImGuiCol_TextDisabled ), 4.f );
                                }
                                const ImVec2 textPos( itemMin.x + 64.f, itemMin.y + 13.f );
                                ImGui::GetWindowDrawList()->PushClipRect( itemMin, itemMax, true );
                                ImGui::GetWindowDrawList()->AddText( textPos, ImGui::GetColorU32( ImGuiCol_Text ), project._name.c_str() );
                                const size_t launchableSceneCount = std::ranges::count_if( project._scenes, []( const Divide::StartupLaunch::SceneCandidate& scene ) noexcept { return scene._launchable; } );
                                const std::string sceneSummary = launchableSceneCount == 0u
                                    ? std::string{ "No launchable scenes" }
                                    : fmt::format( "{} scene{}", launchableSceneCount, launchableSceneCount == 1u ? "" : "s" );
                                ImGui::GetWindowDrawList()->AddText( ImVec2( textPos.x, textPos.y + ImGui::GetTextLineHeight() + 3.f ),
                                                                     ImGui::GetColorU32( ImGuiCol_TextDisabled ),
                                                                     sceneSummary.c_str() );
                                ImGui::GetWindowDrawList()->PopClipRect();
                                if ( isSelected )
                                {
                                    ImDrawList* drawList = ImGui::GetWindowDrawList();
                                    drawList->AddRect( itemMin, itemMax, ImGui::GetColorU32( brandTeal ), style.FrameRounding, 1.5f, 0 );
                                    drawList->AddRectFilled( ImVec2( itemMin.x + 1.f, itemMin.y + 8.f ),
                                                             ImVec2( itemMin.x + 4.f, itemMax.y - 8.f ),
                                                             ImGui::GetColorU32( brandTeal ),
                                                             2.f );
                                }

                                if ( clicked )
                                {
                                    refreshScenes( project );
                                    setSelected( &project );
                                }
                                if ( ImGui::IsItemHovered() && ImGui::BeginItemTooltip() )
                                {
                                    if ( project._scenes.empty() )
                                    {
                                        ImGui::TextUnformatted( fmt::format( TOOLTIPS[7], project._name ).c_str() );
                                    }
                                    else
                                    {
                                        ImGui::TextUnformatted( fmt::format( TOOLTIPS[6], project._name, TOOLTIPS[14] ).c_str() );
                                        for ( const Divide::StartupLaunch::SceneCandidate& scene : project._scenes )
                                        {
                                            ImGui::Bullet();
                                            ImGui::TextUnformatted( scene._launchable ? scene._name.c_str() : fmt::format( TOOLTIPS[15], scene._name, scene._issue ).c_str() );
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
                        ImGui::PopStyleVar();
                        ImGui::Separator();
                        const float projectActionsWidth = 100.f + 80.f + style.ItemSpacing.x;
                        ImGui::SetCursorPosX( ImGui::GetCursorPosX() + ( ImGui::GetContentRegionAvail().x - projectActionsWidth ) * 0.5f );
                        ImGui::PushStyleVar( ImGuiStyleVar_FrameBorderSize, 1.f );
                        ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.f, 0.f, 0.f, 0.f ) );
                        ImGui::BeginDisabled( currentProject() == nullptr );
                        if ( ImGui::Button( "Duplicate", ImVec2( 100.f, 34.f ) ) )
                        {
                            ImGui::OpenPopup( DUPLICATE_MODAL_NAME );
                        }
                        ImGui::EndDisabled();
                        SetTooltip( TOOLTIPS[10] );
                        ImGui::SameLine();
                        const ProjectEntry* deletionCandidate = currentProject();
                        ImGui::BeginDisabled( deletionCandidate == nullptr || deletionCandidate->_isDefault );
                        if ( ImGui::Button( "Delete", ImVec2( 80.f, 34.f ) ) )
                        {
                            ImGui::OpenPopup( DELETE_MODAL_NAME );
                        }
                        ImGui::EndDisabled();
                        SetTooltip( TOOLTIPS[9] );
                        ImGui::PopStyleColor();
                        ImGui::PopStyleVar();
                        if ( ProjectEntry* source = currentProject();
                             source != nullptr &&
                             ShowYesNoModal( DUPLICATE_MODAL_NAME, fmt::format( DUPLICATE_DESCRIPTION, source->_name.c_str() ).c_str(), true ) &&
                             !DuplicateProject( *source, InputBuf ) )
                        {
                            ImGui::OpenPopup( DUPLICATE_MODAL_NAME );
                        }
                        if ( ProjectEntry* target = currentProject();
                             target != nullptr && !target->_isDefault &&
                             ShowYesNoModal( DELETE_MODAL_NAME, fmt::format( DELETE_DESCRIPTION, target->_name.c_str() ).c_str(), false ) )
                        {
                            const Divide::ResourcePath srcPath{ target->_path };
                            const Divide::ResourcePath deletedProjectPath = srcPath / Divide::Config::DELETED_FOLDER_NAME;
                            const Divide::ResourcePath deletedName{ PathFromUtf8( target->_name.c_str() ) };

                            Divide::FileError deleteError = Divide::createDirectory( deletedProjectPath );
                            if ( deleteError == Divide::FileError::NONE )
                            {
                                deleteError = Divide::movePath( srcPath / deletedName, deletedProjectPath / deletedName );
                            }
                            if ( deleteError != Divide::FileError::NONE )
                            {
                                g_globalMessage = fmt::format( "Failed to move project [ {} ] to [ {} ]: {}", target->_name, Divide::StartupLaunch::Utf8Name( deletedProjectPath.fileSystemPath() ),
                                                               Divide::Names::fileError[Divide::to_base( deleteError )] );
                            }
                            OnProjectsUpdated();
                        }
                    }
                    ImGui::EndChild();

                    ImGui::SameLine();
                    if ( ImGui::BeginChild( "##sceneList", ImVec2( 0.f, 0.f ), ImGuiChildFlags_Borders, ImGuiWindowFlags_None ) )
                    {
                        const ProjectEntry* project = currentProject();
                        if ( project == nullptr )
                        {
                            ImGui::TextDisabled( "Select a project to browse its scenes." );
                        }
                        else
                        {
                            ImGui::Text( "%s", project->_name.c_str() );
                            ImGui::Separator();
                            if ( !project->_sceneError.empty() )
                            {
                                ImGui::TextWrapped( "%s", project->_sceneError.c_str() );
                            }
                            if ( project->_scenes.empty() )
                            {
                                ImGui::TextDisabled( "No scenes found in this project." );
                            }
                            else
                            {
                                const float tileSpacing = ImGui::GetStyle().ItemSpacing.x;
                                const float tileMinWidth = 170.f;
                                const int columns = std::clamp( static_cast<int>( ( ImGui::GetContentRegionAvail().x + tileSpacing ) / ( tileMinWidth + tileSpacing ) ), 1, 5 );
                                ImGui::PushStyleVar( ImGuiStyleVar_CellPadding, ImVec2( 6.f, 6.f ) );
                                if ( ImGui::BeginTable( "##sceneTiles", columns, ImGuiTableFlags_SizingStretchSame ) )
                                {
                                    for ( size_t i = 0u; i < project->_scenes.size(); ++i )
                                    {
                                        const Divide::StartupLaunch::SceneCandidate& scene = project->_scenes[i];
                                        ImGui::TableNextColumn();
                                        ImGui::PushID( static_cast<int>( i ) );
                                        if ( !scene._launchable )
                                        {
                                            ImGui::BeginDisabled();
                                        }
                                        const bool selected = scene._name == selectedSceneName;
                                        if ( selected )
                                        {
                                            ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.11f, 0.21f, 0.22f, 1.f ) );
                                            ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.14f, 0.27f, 0.27f, 1.f ) );
                                            ImGui::PushStyleColor( ImGuiCol_ButtonActive, ImVec4( 0.16f, 0.31f, 0.29f, 1.f ) );
                                        }
                                        ImGui::PushStyleVar( ImGuiStyleVar_FrameRounding, 6.f );
                                        const float tileWidth = ImGui::GetContentRegionAvail().x;
                                        const bool clicked = ImGui::Button( "##sceneTile", ImVec2( tileWidth, 116.f ) );
                                        const ImVec2 tileMin = ImGui::GetItemRectMin();
                                        const ImVec2 tileMax = ImGui::GetItemRectMax();
                                        ImGui::GetWindowDrawList()->PushClipRect( tileMin, tileMax, true );
                                        const ImVec2 sceneIconMin( tileMin.x + 12.f, tileMin.y + 12.f );
                                        const ImVec2 sceneIconMax( sceneIconMin.x + 30.f, sceneIconMin.y + 30.f );
                                        if ( sceneIcon != nullptr )
                                        {
                                            ImGui::GetWindowDrawList()->AddImage( (ImTextureID)(intptr_t)sceneIcon->_texture, sceneIconMin, sceneIconMax );
                                        }
                                        else
                                        {
                                            ImDrawList* drawList = ImGui::GetWindowDrawList();
                                            const ImU32 placeholderColor = ImGui::GetColorU32( ImGuiCol_TextDisabled );
                                            drawList->AddRect( sceneIconMin, sceneIconMax, placeholderColor, 3.f, 1.5f, ImDrawFlags_None );
                                            drawList->AddLine( ImVec2( sceneIconMin.x + 7.f, sceneIconMin.y + 10.f ),
                                                               ImVec2( sceneIconMax.x - 6.f, sceneIconMin.y + 10.f ), placeholderColor, 1.5f );
                                            drawList->AddLine( ImVec2( sceneIconMin.x + 7.f, sceneIconMin.y + 17.f ),
                                                               ImVec2( sceneIconMax.x - 6.f, sceneIconMin.y + 17.f ), placeholderColor, 1.5f );
                                        }
                                        const ImVec2 titlePos( tileMin.x + 12.f, tileMin.y + 53.f );
                                        const ImVec2 statePos( titlePos.x + 8.f, tileMax.y - ImGui::GetTextLineHeightWithSpacing() );
                                        ImGui::GetWindowDrawList()->PushClipRect( titlePos, ImVec2( tileMax.x, statePos.y ), true );
                                        ImGui::GetWindowDrawList()->AddText( ImGui::GetFont(), ImGui::GetFontSize(), titlePos,
                                                                             ImGui::GetColorU32( ImGuiCol_Text ),
                                                                             scene._name.c_str(), nullptr, tileMax.x - tileMin.x - 24.f );
                                        ImGui::GetWindowDrawList()->PopClipRect();
                                        const char* sceneState = scene._launchable ? "Ready to launch" : "Unavailable";
                                        const ImU32 stateColor = ImGui::GetColorU32( scene._launchable ? brandTeal : brandAmber );
                                        ImGui::GetWindowDrawList()->AddCircleFilled( ImVec2( titlePos.x + 3.f, statePos.y + ImGui::GetTextLineHeight() * 0.5f ), 3.f, stateColor );
                                        ImGui::GetWindowDrawList()->AddText( statePos, ImGui::GetColorU32( ImGuiCol_TextDisabled ), sceneState );
                                        if ( selected )
                                        {
                                            ImGui::GetWindowDrawList()->AddRect( tileMin, tileMax, ImGui::GetColorU32( brandTeal ), style.FrameRounding, 1.5f, 0 );
                                            constexpr std::string_view selectedLabel = "SELECTED";
                                            const ImVec2 labelSize = ImGui::CalcTextSize( selectedLabel.data(), selectedLabel.data() + selectedLabel.size() );
                                            const ImVec2 badgePadding( 5.f, 3.f );
                                            const ImVec2 badgeMax( tileMax.x - 10.f, tileMin.y + 12.f + labelSize.y + badgePadding.y * 2.f );
                                            const ImVec2 badgeMin( badgeMax.x - labelSize.x - badgePadding.x * 2.f, tileMin.y + 12.f );
                                            ImGui::GetWindowDrawList()->AddRectFilled( badgeMin, badgeMax, ImGui::GetColorU32( brandTeal ), 4.f );
                                            ImGui::GetWindowDrawList()->AddText( ImVec2( badgeMin.x + badgePadding.x, badgeMin.y + badgePadding.y ),
                                                                                 ImGui::GetColorU32( ImVec4( 0.045f, 0.090f, 0.090f, 1.f ) ),
                                                                                 selectedLabel.data(),
                                                                                 selectedLabel.data() + selectedLabel.size() );
                                        }
                                        ImGui::GetWindowDrawList()->PopClipRect();
                                        ImGui::PopStyleVar();
                                        if ( selected )
                                        {
                                            ImGui::PopStyleColor( 3 );
                                        }
                                        if ( !scene._launchable )
                                        {
                                            ImGui::EndDisabled();
                                        }
                                        if ( clicked && scene._launchable )
                                        {
                                            selectedSceneName = scene._name;
                                        }
                                        if ( ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) &&
                                             ImGui::BeginItemTooltip() )
                                        {
                                            if ( scene._launchable )
                                            {
                                                ImGui::TextUnformatted( scene._name.c_str() );
                                            }
                                            else
                                            {
                                                ImGui::TextUnformatted( fmt::format( TOOLTIPS[18], scene._name, scene._issue ).c_str() );
                                            }
                                            ImGui::EndTooltip();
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
                ImGui::EndChild();

                bool showLaunchResult = false;
                if ( ImGui::BeginChild( "##controls", ImVec2( ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y * 0.975f ), ImGuiChildFlags_None, ImGuiWindowFlags_None ) )
                {
                    ProjectEntry* launchProject = currentProject();
                    const auto* launchScene = launchProject == nullptr ? nullptr : launchProject->findScene( selectedSceneName );
                    const bool sceneLaunchable = launchScene != nullptr && launchScene->_launchable;
                    const bool launchBlocked = !sceneLaunchable;
                    const ImVec2 launchButtonSize( 176.f, iconSize.y + style.FramePadding.y * 2.f );
                    const float controlsRowY = ImGui::GetCursorPosY() + std::max( 0.f, ( ImGui::GetContentRegionAvail().y - launchButtonSize.y ) * 0.5f );
                    ImGui::SetCursorPosY( controlsRowY );
                    ImGui::SetCursorPosX( projectPaneLeft - ImGui::GetWindowPos().x );

                    ImGui::PushStyleVar( ImGuiStyleVar_WindowPadding, ImVec2( 4.f, 4.f ) );
                    if ( ImGui::BeginChild( "##launchModes", ImVec2( 244.f, launchButtonSize.y ), ImGuiChildFlags_Borders,
                                            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse ) )
                    {
                        for ( const LaunchMode mode : { LaunchMode::EDITOR, LaunchMode::GAME } )
                        {
                            if ( mode == LaunchMode::GAME )
                            {
                                ImGui::SameLine( 0.f, 4.f );
                            }
                            const bool selected = launch_mode == mode;
                            ImGui::PushStyleColor( ImGuiCol_Button, selected ? ImVec4( 0.18f, 0.36f, 0.34f, 1.f ) : style.Colors[ImGuiCol_ChildBg] );
                            if ( ImGui::Button( OPERATION_MODES[mode], ImVec2( 114.f, launchButtonSize.y - 8.f ) ) )
                            {
                                launch_mode = mode;
                            }
                            ImGui::PopStyleColor();
                            if ( selected )
                            {
                                ImGui::GetWindowDrawList()->AddRect( ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                                                     ImGui::GetColorU32( brandTeal ), style.FrameRounding, 1.f, 0 );
                            }
                        }
                    }
                    ImGui::EndChild();
                    ImGui::PopStyleVar();
                    const char* launchLabel = launch_mode == LaunchMode::EDITOR ? "Launch Editor" : "Launch Game";

                    const float launchButtonOffset = ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x - launchButtonSize.x;
                    if ( !g_globalMessage.empty() )
                    {
                        ImGui::SameLine();
                        const float statusWidth = launchButtonOffset - ImGui::GetCursorPosX() - ImGui::GetStyle().ItemSpacing.x;
                        if ( statusWidth >= 100.f )
                        {
                            if ( ImGui::BeginChild( "##status", ImVec2( statusWidth, launchButtonSize.y ), ImGuiChildFlags_Borders, ImGuiWindowFlags_None ) )
                            {
                                ImGui::TextWrapped( "%s", g_globalMessage.c_str() );
                            }
                            ImGui::EndChild();
                            SetTooltip( g_globalMessage.c_str() );
                        }
                    }

                    ImGui::SameLine( launchButtonOffset );
                    ImGui::SetCursorPosY( controlsRowY );
                    if ( launchBlocked )
                    {
                        ImGui::BeginDisabled();
                    }
                    ImGui::PushStyleColor( ImGuiCol_Button, ImVec4( 0.30f, 0.78f, 0.73f, 1.f ) );
                    ImGui::PushStyleColor( ImGuiCol_ButtonHovered, ImVec4( 0.38f, 0.86f, 0.80f, 1.f ) );
                    ImGui::PushStyleColor( ImGuiCol_ButtonActive, ImVec4( 0.24f, 0.66f, 0.62f, 1.f ) );
                    const bool launchPressed = ImGui::Button( "##launch", launchButtonSize );
                    const ImVec2 launchMin = ImGui::GetItemRectMin();
                    const ImVec2 launchMax = ImGui::GetItemRectMax();
                    const ImVec2 launchIconMin( launchMin.x + 12.f, launchMin.y + ( launchMax.y - launchMin.y - 20.f ) * 0.5f );
                    const ImVec2 launchIconMax( launchIconMin.x + 20.f, launchIconMin.y + 20.f );
                    if ( launchIcon != nullptr )
                    {
                        ImGui::GetWindowDrawList()->AddImage( (ImTextureID)(intptr_t)launchIcon->_texture, launchIconMin, launchIconMax );
                    }
                    const ImU32 launchTextColor = launchBlocked ? ImGui::GetColorU32( ImGuiCol_TextDisabled ) : ImGui::GetColorU32( ImVec4( 0.045f, 0.090f, 0.090f, 1.f ) );
                    ImGui::GetWindowDrawList()->AddText( ImVec2( launchMin.x + 42.f, launchMin.y + ( launchMax.y - launchMin.y - ImGui::GetTextLineHeight() ) * 0.5f ),
                                                         launchTextColor,
                                                         launchLabel );
                    ImGui::PopStyleColor( 3 );
                    if ( launchBlocked )
                    {
                        ImGui::EndDisabled();
                    }

                    if ( launchPressed )
                    {
                        switch(launch_mode)
                        {
                            case LaunchMode::GAME:
                            case LaunchMode::EDITOR:
                            {
                                if ( !sceneLaunchable )
                                {
                                    g_globalMessage = TOOLTIPS[17];
                                    break;
                                }

                                Divide::StartupLaunch::SceneDiscovery discovery;
                                const bool dispatched = Divide::Launcher::DispatchLaunchIfSceneAvailable(
                                    launchProject->_path / launchProject->_name, selectedSceneName, discovery, [&]()
                                    {
                                        const Divide::StartupLaunch::LaunchRequest request{ launchProject->_name, selectedSceneName, launch_mode == LaunchMode::EDITOR };
                                        const auto [msg, error] = LaunchEngine( request, g_projectPath, processes );
                                        g_globalMessage = msg;
                                        launchResultMessage = msg;
                                        showLaunchResult = !error;
                                    } );
                                launchProject->_scenes = std::move( discovery._scenes );
                                launchProject->_sceneError = std::move( discovery._error );
                                if ( !dispatched )
                                {
                                    g_globalMessage = "The selected scene is no longer launchable. Reselect the project to refresh its scenes.";
                                }
                            } break;
                            default: break;
                        }
                    }
                    if ( launchBlocked && ImGui::IsItemHovered( ImGuiHoveredFlags_AllowWhenDisabled ) && ImGui::BeginTooltip() )
                    {
                        ImGui::TextUnformatted( TOOLTIPS[17] );
                        ImGui::EndTooltip();
                    }
                    else if ( launch_mode == LaunchMode::EDITOR )
                    {
                        SetTooltip( TOOLTIPS[12] );
                    }
                    else
                    {
                        SetTooltip( TOOLTIPS[13] );
                    }
                    if ( !g_globalMessage.empty() )
                    {
                        SetTooltip( g_globalMessage.c_str() );
                    }
                }
                ImGui::EndChild();

                if ( showLaunchResult )
                {
                    ImGui::OpenPopup( "##launchResult" );
                }
                if ( ImGui::BeginPopupModal( "##launchResult", nullptr, ImGuiWindowFlags_AlwaysAutoResize ) )
                {
                    ImGui::TextWrapped( "%s", launchResultMessage.c_str() );
                    ImGui::Separator();
                    if ( ImGui::Button( "Continue", ImVec2( 120.f, 0.f ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                    }
                    ImGui::SameLine();
                    if ( ImGui::Button( "Close Project Manager", ImVec2( 180.f, 0.f ) ) )
                    {
                        ImGui::CloseCurrentPopup();
                        p_open = false;
                    }
                    ImGui::SetItemDefaultFocus();
                    ImGui::EndPopup();
                }

                ImGui::End();
            }
        }

        if ( !p_open )
        {
            done = true;
        }

        const ImVec4 clear_color( 0.45f, 0.55f, 0.60f, 1.00f );
        // Rendering
        ImGui::Render();
        SDL_SetRenderScale( renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y );
        SDL_SetRenderDrawColor( renderer, (Uint8)(clear_color.x * 255), (Uint8)(clear_color.y * 255), (Uint8)(clear_color.z * 255), (Uint8)(clear_color.w * 255) );
        SDL_RenderClear( renderer );
        ImGui_ImplSDLRenderer3_RenderDrawData( ImGui::GetDrawData(), renderer );
        SDL_ASSERT(SDL_RenderPresent( renderer ));
    }

    // Cleanup
    processes.clear();
    imageDB.clear();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();

    SDL_DestroyRenderer( renderer );
    SDL_DestroyWindow( window );
    SDL_Quit();

	return 0;
}
