#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Divide
{
    struct Configuration;
    namespace XML
    {
        class Node;
    }
}

namespace Divide::StartupLaunch
{
    constexpr std::string_view PROJECT_ARGUMENT = "--project=";
    constexpr std::string_view SCENE_ARGUMENT = "--scene=";
    constexpr std::string_view ENABLE_EDITOR_ARGUMENT = "--enableEditor";
    constexpr std::string_view DISABLE_EDITOR_ARGUMENT = "--disableEditor";

    // Project and scene names are stored in Str<256> by the engine, so longer names cannot be launched.
    constexpr size_t MAX_NAME_BYTES = 255u;

    enum class EditorOverride : uint8_t
    {
        UNSPECIFIED,
        ENABLE,
        DISABLE
    };

    enum class EditorStartup : uint8_t
    {
        OPEN,
        CLOSED,
        UNAVAILABLE
    };

    struct Options
    {
        std::optional<std::string> _project;
        std::optional<std::string> _scene;
        EditorOverride _editor{ EditorOverride::UNSPECIFIED };

        [[nodiscard]] bool operator==( const Options& ) const noexcept = default;
    };

    // Each argument is one argv element, so names may contain spaces, punctuation and non-ASCII text.
    // Arguments that are not startup-selection flags are ignored.
    [[nodiscard]] bool ParseOptions( std::span<const std::string_view> arguments, Options& optionsOut, std::string& errorOut );
    [[nodiscard]] bool ParseOptions( int argc, char** argv, Options& optionsOut, std::string& errorOut );

    // Smoke runs keep their own project precedence: --smokeProject wins over --project and --smokeScene is the scene
    // override. A --scene that disagrees with the smoke selection is an error rather than being silently dropped.
    [[nodiscard]] bool ApplySmokeSelection( Options& options, std::string_view smokeProject, std::string_view smokeScene,
                                            std::string& warningOut, std::string& errorOut );

    // No flag keeps the legacy behaviour: the editor opens only in editor builds.
    [[nodiscard]] constexpr EditorStartup ResolveEditorStartup( const EditorOverride editorOverride, const bool isEditorBuild, const bool editorAvailable ) noexcept
    {
        switch ( editorOverride )
        {
            case EditorOverride::ENABLE:  return editorAvailable ? EditorStartup::OPEN : EditorStartup::UNAVAILABLE;
            case EditorOverride::DISABLE: return EditorStartup::CLOSED;
            case EditorOverride::UNSPECIFIED:
            default: break;
        }
        return isEditorBuild ? EditorStartup::OPEN : EditorStartup::CLOSED;
    }

    struct TargetChoice
    {
        std::optional<size_t> _index;
        std::string _error;
    };

    // An explicit request never falls back; without one the configured project, then the first project, is used.
    [[nodiscard]] TargetChoice ChooseProject( const std::optional<std::string>& requested, std::span<const std::string_view> available, Configuration& config );

    // An explicit request never falls back; without one the configured scene, then defaultScene, then the first scene is used.
    [[nodiscard]] TargetChoice ChooseScene( const std::optional<std::string>& requested, std::span<const std::string_view> available,
                                           std::string_view configured, std::string_view defaultScene );

    struct LaunchRequest
    {
        std::string _project;
        std::string _scene;
        bool _editorMode{ false };
    };

    [[nodiscard]] std::vector<std::string> BuildArguments( const LaunchRequest& request );

    // Paths are relative to the project or scene folder, like the rest of its assets.
    [[nodiscard]] std::string ReadIconPath( XML::Node config );
    void WriteIconPath( XML::Node config, std::string_view path );

    struct SceneCandidate
    {
        std::string _name;
        // A scene folder plus its sibling XML. This does not prove that the scene's assets load.
        bool _launchable{ false };
        std::string _issue;
    };

    struct SceneDiscovery
    {
        std::vector<SceneCandidate> _scenes;
        std::string _error;
    };

    // Lists the scene folders of a project using the engine's rules: the Deleted folder is skipped and a scene needs both
    // Scenes/<name> and a Scenes/<name>.xml with content. Incomplete or unrepresentable entries are reported, not dropped.
    [[nodiscard]] SceneDiscovery DiscoverScenes( const std::filesystem::path& projectRoot );

    [[nodiscard]] std::string Utf8Name( const std::filesystem::path& path );

    // Enumerate project or scene directories in filesystem order (the engine's legacy fallback order).
    [[nodiscard]] std::vector<std::string> ListFolderNames( const std::filesystem::path& root, std::string& errorOut );
}
