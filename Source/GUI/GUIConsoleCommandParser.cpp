

#include "Headers/GUIConsoleCommandParser.h"

#include "Headers/GUI.h"

#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/StringHelper.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Managers/Headers/ProjectManager.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "Graphs/Headers/SceneGraph.h"
#include "AI/Headers/AIManager.h"

#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide {

GUIConsoleCommandParser::GUIConsoleCommandParser(PlatformContext& context)
    : PlatformContextComponent(context)
{
    _commands[_ID("say")] = [this](const string& args) { handleSayCommand(args); };
    _commands[_ID("quit")] = [this](const string& args) { handleQuitCommand(args); };
    _commands[_ID("help")] = [this](const string& args) { handleHelpCommand(args); };
    _commands[_ID("playsound")] = [this](const string& args) { handlePlaySoundCommand(args); };
    _commands[_ID("createnavmesh")] = [this](const string& args) { handleNavMeshCommand(args); };
    _commands[_ID("setfov")] = [this](const string& args) { handleFOVCommand(args); };
    _commands[_ID("invalidcommand")] = [this](const string& args) { handleInvalidCommand(args); };
    _commands[_ID("recompileshader")] = [this](const string& args) { handleShaderRecompileCommand(args); };

    _commandHelp[_ID("say")] = LOCALE_STR("CONSOLE_SAY_COMMAND_HELP");
    _commandHelp[_ID("quit")] = LOCALE_STR("CONSOLE_QUIT_COMMAND_HELP");
    _commandHelp[_ID("help")] = LOCALE_STR("CONSOLE_HELP_COMMAND_HELP");
    _commandHelp[_ID("playsound")] = LOCALE_STR("CONSOLE_PLAYSOUND_COMMAND_HELP");
    _commandHelp[_ID("createnavmesh")] = LOCALE_STR("CONSOLE_NAVMESH_COMMAND_HELP");
    _commandHelp[_ID("recompileshader")] = LOCALE_STR("CONSOLE_SHADER_RECOMPILE_COMMAND_HELP");
    _commandHelp[_ID("setfov")] = LOCALE_STR("CONSOLE_CHANGE_FOV_COMMAND_HELP");
    _commandHelp[_ID("addObject")] = LOCALE_STR("CONSOLE_ADD_OBJECT_COMMAND_HELP");
    _commandHelp[_ID("invalidhelp")] = LOCALE_STR("CONSOLE_INVALID_HELP_ARGUMENT");
}

GUIConsoleCommandParser::~GUIConsoleCommandParser()
{
    if ( _music != INVALID_HANDLE<AudioDescriptor> )
    {
        _context.sfx().removeMusic( _music );
        DestroyResource( _music );
    }
    if ( _sound != INVALID_HANDLE<AudioDescriptor> )
    {
        DestroyResource( _sound );
    }
}

bool GUIConsoleCommandParser::processCommand(const string& commandString) {
    if (commandString.length() >= 1) {
        if (commandString.at(0) == '/') {
            const string::size_type commandEnd = commandString.find(' ', 1);
            string command = commandString.substr(1, commandEnd - 1);
            const string commandArgs = commandEnd == string::npos ? string{} : commandString.substr( commandEnd + 1u );
            for (auto& it : command) {
                it = static_cast<char>(tolower(it));
            }
            if (_commands.find(_ID(command.c_str())) != std::end(_commands)) {
                _commands[_ID(command.c_str())](commandArgs);
            } else {
                _commands[_ID("invalidcommand")](command);
            }
        } else {
            // no commands, just output what was typed
            Console::printfn({}, commandString .c_str());  
        }
    }
    return true;
}

void GUIConsoleCommandParser::handleSayCommand(const string& args) {
    Console::printfn(LOCALE_STR("CONSOLE_SAY_NAME_TAG"), args.c_str());
}

void GUIConsoleCommandParser::handleQuitCommand(const string& args) {
    if (!args.empty()) {
        // quit command can take an extra argument. A reason, for example
        Console::printfn(LOCALE_STR("CONSOLE_QUIT_COMMAND_ARGUMENT"),
                         args.c_str());
    }
    _context.app().RequestShutdown(false);
}

void GUIConsoleCommandParser::handleHelpCommand(const string& args) {
    if (args.empty()) {
        Console::printfn(LOCALE_STR("HELP_CONSOLE_COMMAND"));
        for (const CommandMap::value_type& it : _commands) {
            if (it.first != _ID("invalidhelp") &&
                it.first != _ID("invalidcommand")) {
                Console::printfn("{}", _commandHelp[it.first]);
            }
        }
    } else {
        if (_commandHelp.find(_ID(args.c_str())) != std::end(_commandHelp)) {
            Console::printfn("{}", _commandHelp[_ID(args.c_str())]);
        } else {
            Console::printfn("{}", _commandHelp[_ID("invalidhelp")]);
        }
    }
}

void GUIConsoleCommandParser::handlePlaySoundCommand(const string& args) {
    if (_context.sfx().simulationPaused())
    {
        return;
    }

    const auto         relative = ResourcePath{ args }.fileSystemPath().lexically_normal();
    const auto         folder   = Paths::g_musicLocation.fileSystemPath().filename();
    const bool         music    = !relative.empty() && Util::CompareIgnoreCase( relative.begin()->string(), folder.string() );
    const ResourcePath filename = music
                                    ? Paths::g_musicLocation / ResourcePath{ relative.lexically_relative( *relative.begin() ) }
                                    : Paths::g_assetsLocation / args;

    if ( fileExists( filename ) )
    {
        // Check extensions (not really, musicwav.abc would still be valid, but
        // still ...)
        if (!hasExtension(filename, "wav") &&
            !hasExtension(filename, "mp3") &&
            !hasExtension(filename, "ogg")) {
            Console::errorfn(LOCALE_STR("CONSOLE_PLAY_SOUND_INVALID_FORMAT"));
            return;
        }

        // The mixer caches tracks by handle. Reuse one for each playback type across file changes.
        Handle<AudioDescriptor>& clip = music ? _music : _sound;
        if ( clip == INVALID_HANDLE<AudioDescriptor> )
        {
            ResourceDescriptor<AudioDescriptor> descriptor{ music ? "consoleMusicPlayback" : "consoleFilePlayback" };
            descriptor.waitForReady( true );
            clip = CreateResource( descriptor );
            if ( clip == INVALID_HANDLE<AudioDescriptor> )
            {
                return;
            }
        }

        Get( clip )->setAudioFile( filename );
        if ( music )
        {
            _context.sfx().playMusic( _music );
        }
        else
        {
            // play sound but stop music first if it's playing
            _context.sfx().stopMusic();
            _context.sfx().playSound(_sound);
        }
    } else {
        Console::errorfn(LOCALE_STR("CONSOLE_PLAY_SOUND_INVALID_FILE"), filename.string());
    }
}

void GUIConsoleCommandParser::handleNavMeshCommand(const string& args) {
    ProjectManager* sMgr = _context.kernel().projectManager().get();
    auto& sceneGraph = sMgr->activeProject()->getActiveScene()->sceneGraph();
    SceneGraphNode* targetNode = sceneGraph->getRoot();
    if (!args.empty()) {
        targetNode = sceneGraph->findNode(args.c_str());
        if (targetNode == nullptr) {
            Console::errorfn(LOCALE_STR("CONSOLE_NAVMESH_NO_NODE"), args.c_str());
            return;
        }
    }
    auto& aiManager = sceneGraph->parentScene().aiManager();
    const AI::AIEntity::PresetAgentRadius radius = AI::AIEntity::PresetAgentRadius::AGENT_RADIUS_SMALL;
    AI::Navigation::NavigationMesh* temp = aiManager->getNavMesh(radius);
    if (temp != nullptr && temp->isBuilding())
    {
        Console::errorfn("Cannot replace a navigation mesh while it is building.");
        return;
    }

    // Build the candidate asynchronously off to the side; the current mesh and crowds are only replaced once it is ready
    auto candidate = std::make_unique<AI::Navigation::NavigationMesh>(_context, *sMgr->recast(), sceneGraph->parentScene());
    candidate->setFileName( sMgr->activeProject()->getActiveScene()->resourceName());

    if (!aiManager->replaceNavMeshAsync(radius, MOV(candidate), targetNode, [](const bool replaced)
        {
            if (!replaced)
            {
                Console::errorfn("Failed to create a navigation mesh; the existing one (if any) was kept.");
            }
        }))
    {
        Console::errorfn("Failed to start building a navigation mesh; the existing one (if any) was kept.");
    }
}

void GUIConsoleCommandParser::handleShaderRecompileCommand(const string& args) {
    ShaderProgram::RecompileShaderProgram(args.c_str());
}

void GUIConsoleCommandParser::handleFOVCommand(const string& args) {
    if (!Util::IsNumber(args)) {
        Console::errorfn(LOCALE_STR("CONSOLE_INVALID_NUMBER"));
        return;
    }

    const I32 FoV = CLAMPED<I32>(atoi(args.c_str()), 40, 140);

    Camera* camera = Attorney::ProjectManagerCameraAccessor::DisplayCamera( _context.kernel().projectManager().get() );
    if ( camera != nullptr )
    {
        camera->setHorizontalFoV( Angle::DEGREES_F( FoV ) );
    }
}

void GUIConsoleCommandParser::handleInvalidCommand(const string& args) {
    Console::errorfn(LOCALE_STR("CONSOLE_INVALID_COMMAND"), args.c_str());
}
} //namespace Divide
