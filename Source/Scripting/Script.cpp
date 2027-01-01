#include "Headers/Script.h"

#include "Core/Headers/StringHelper.h"
#include "Core/Memory/Headers/AllocationTracker.h"
#include "Utility/Headers/Localization.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/File/Headers/FileUpdateMonitor.h"
#include "Platform/File/Headers/FileWatcherManager.h"

#include <luau/luacode.h>

namespace Divide
{

namespace
{
    constexpr std::string_view SCRIPT_EXTENSION = ".luau";

    struct PendingWatch
    {
        ResourcePath _directory;
        std::chrono::steady_clock::time_point _nextAttempt;
        bool _deferred{ false };
    };

    struct ScriptRegistry
    {
        moodycamel::ConcurrentQueue<ResourcePath> _directoriesToWatch;
        moodycamel::ConcurrentQueue<ResourcePath> _modifiedFiles;
        Mutex _lock;
        vector<Script*> _scripts;
        vector<ResourcePath> _watchedDirectories;
        // Directories that do not exist yet, checked again every WATCH_RETRY_INTERVAL_MS
        vector<PendingWatch> _pendingWatches;
        FileWatcher* _watcher{ nullptr };
    };

    NO_DESTROY ScriptRegistry g_registry;

    [[nodiscard]] bool HasScriptExtension( const std::string_view path ) noexcept
    {
        return path.size() >= SCRIPT_EXTENSION.size() &&
               Util::CompareIgnoreCase( path.substr( path.size() - SCRIPT_EXTENSION.size() ), SCRIPT_EXTENSION );
    }

    UpdateListener g_fileWatcherListener( []( const std::string_view dir, const std::string_view file, const FileUpdateEvent evt )
    {
        Script::onScriptModify( dir, file, evt );
    });

    [[nodiscard]] I64 WriteTimeOf( const ResourcePath& file )
    {
        I64 ret = Script::UNKNOWN_WRITE_TIME;
        return pathLastWriteTimeMicroseconds( file, ret ) == FileError::NONE ? ret : Script::UNKNOWN_WRITE_TIME;
    }

    // Returns the directories whose watch has just started. Writes made before that raised no
    // change event, so their scripts must be checked against the files on disk.
    [[nodiscard]] vector<ResourcePath> WatchPendingDirectories()
    {
        vector<ResourcePath> newlyWatched;
        const auto now = std::chrono::steady_clock::now();

        ResourcePath directory;
        while ( g_registry._directoriesToWatch.try_dequeue( directory ) )
        {
            const bool watched = eastl::find( g_registry._watchedDirectories.cbegin(), g_registry._watchedDirectories.cend(), directory ) != g_registry._watchedDirectories.cend();
            const bool pending = eastl::find_if( g_registry._pendingWatches.cbegin(), g_registry._pendingWatches.cend(),
                                                 [&directory]( const PendingWatch& entry ) { return entry._directory == directory; } ) != g_registry._pendingWatches.cend();
            if ( !watched && !pending )
            {
                g_registry._pendingWatches.push_back( PendingWatch{ directory, now, false } );
            }
        }

        if ( g_registry._watcher == nullptr )
        {
            return newlyWatched;
        }

        for ( auto it = g_registry._pendingWatches.begin(); it != g_registry._pendingWatches.end(); )
        {
            if ( now < it->_nextAttempt )
            {
                ++it;
                continue;
            }

            // Only a missing directory is retried: a failed watch can leak descriptors on some
            // platforms, so a directory that exists but cannot be watched is reported once and dropped
            if ( !pathExists( it->_directory ) )
            {
                if ( !it->_deferred )
                {
                    Console::warnfn( LOCALE_STR( "SCRIPT_WATCH_DEFERRED" ), it->_directory.string() );
                    it->_deferred = true;
                }
                it->_nextAttempt = now + std::chrono::milliseconds( Config::Scripting::WATCH_RETRY_INTERVAL_MS );
                ++it;
                continue;
            }

            try
            {
                (*g_registry._watcher)().addWatch( it->_directory.string().c_str(), &g_fileWatcherListener );
                g_registry._watchedDirectories.push_back( it->_directory );
                newlyWatched.push_back( it->_directory );
            }
            catch ( const std::exception& e )
            {
                Console::errorfn( LOCALE_STR( "SCRIPT_WATCH_FAILED" ), it->_directory.string(), e.what() );
            }
            it = g_registry._pendingWatches.erase( it );
        }

        return newlyWatched;
    }
} //namespace

Script::Script( const std::string_view scriptPathOrCode )
    : GUIDWrapper()
{
    if ( HasScriptExtension( scriptPathOrCode ) )
    {
        _scriptFile = splitPathToNameAndLocation( ResourcePath{ scriptPathOrCode } );
        if ( _scriptFile._path.empty() )
        {
            _scriptFile._path = ResourcePath{ "." };
        }
        _name = _scriptFile._fileName.c_str();

        if constexpr ( !Config::Build::IS_SHIPPING_BUILD )
        {
            g_registry._directoriesToWatch.enqueue( _scriptFile._path );
        }
    }
    else
    {
        _source = scriptPathOrCode;
        _name = "inline";
    }

    _state = lua_newstate( &Script::Allocate, this );
    if ( _state == nullptr )
    {
        reportError( "the Luau VM could not be created" );
        return;
    }

    luaL_openlibs( _state );
    lua_pushcfunction( _state, &Script::PrintToConsole, "print" );
    lua_setglobal( _state, "print" );

    if ( !compile( _bytecode ) )
    {
        _bytecode.clear();
    }
}

Script::~Script()
{
    if ( _registered )
    {
        LockGuard<Mutex> lock( g_registry._lock );
        g_registry._scripts.erase( eastl::remove( g_registry._scripts.begin(), g_registry._scripts.end(), this ), g_registry._scripts.end() );
    }

    interrupt();

    if ( _state != nullptr )
    {
        lua_close( _state );
    }
}

void Script::idle()
{
    if constexpr ( !Config::Build::IS_SHIPPING_BUILD )
    {
        const vector<ResourcePath> newlyWatched = WatchPendingDirectories();
        if ( !newlyWatched.empty() )
        {
            // Files written before the watch started raised no event, so reload the scripts whose file changed since it was read
            LockGuard<Mutex> lock( g_registry._lock );
            for ( const Script* script : g_registry._scripts )
            {
                if ( eastl::find( newlyWatched.cbegin(), newlyWatched.cend(), script->_scriptFile._path ) != newlyWatched.cend() )
                {
                    const ResourcePath scriptPath = script->_scriptFile._path / script->_scriptFile._fileName;
                    const I64 writeTime = WriteTimeOf( scriptPath );
                    if ( writeTime != Script::UNKNOWN_WRITE_TIME && writeTime != script->_readWriteTime )
                    {
                        g_registry._modifiedFiles.enqueue( scriptPath );
                    }
                }
            }
        }

        vector<ResourcePath> modifiedFiles;
        ResourcePath file;
        while ( g_registry._modifiedFiles.try_dequeue( file ) )
        {
            if ( eastl::find( modifiedFiles.cbegin(), modifiedFiles.cend(), file ) == modifiedFiles.cend() )
            {
                modifiedFiles.push_back( file );
            }
        }

        if ( modifiedFiles.empty() )
        {
            return;
        }

        struct ReloadTarget
        {
            Script* _script{ nullptr };
            I64 _guid{ -1 };
        };

        vector<ReloadTarget> toReload;
        {
            LockGuard<Mutex> lock( g_registry._lock );
            for ( Script* script : g_registry._scripts )
            {
                for ( const ResourcePath& modified : modifiedFiles )
                {
                    if ( script->matchesFile( modified ) )
                    {
                        toReload.push_back( ReloadTarget{ script, script->getGUID() } );
                        break;
                    }
                }
            }
        }

        // Reload callbacks may create or destroy scripts, so the lock is not held while they run.
        // The GUID check rejects a new script that reused a destroyed one's address.
        for ( const ReloadTarget& target : toReload )
        {
            bool stillRegistered = false;
            {
                LockGuard<Mutex> lock( g_registry._lock );
                stillRegistered = eastl::find( g_registry._scripts.cbegin(), g_registry._scripts.cend(), target._script ) != g_registry._scripts.cend() &&
                                  target._script->getGUID() == target._guid;
            }
            if ( stillRegistered )
            {
                target._script->reload();
            }
        }
    }
}

bool Script::OnStartup()
{
    if constexpr ( !Config::Build::IS_SHIPPING_BUILD )
    {
        g_registry._watcher = &FileWatcherManager::allocateWatcher();
        g_fileWatcherListener.addIgnoredEndCharacter( '~' );
        g_fileWatcherListener.addIgnoredExtension( "tmp" );
    }

    return true;
}

bool Script::OnShutdown()
{
    if constexpr ( !Config::Build::IS_SHIPPING_BUILD )
    {
        if ( g_registry._watcher != nullptr )
        {
            FileWatcherManager::deallocateWatcher( *g_registry._watcher );
            g_registry._watcher = nullptr;
        }
        g_registry._watchedDirectories.clear();
        g_registry._pendingWatches.clear();

        ResourcePath directory;
        while ( g_registry._directoriesToWatch.try_dequeue( directory ) )
        {
        }
        ResourcePath file;
        while ( g_registry._modifiedFiles.try_dequeue( file ) )
        {
        }
    }

    return true;
}

void Script::onScriptModify( const std::string_view dir, const std::string_view script, const FileUpdateEvent evt )
{
    if ( evt != FileUpdateEvent::DELETED && HasScriptExtension( script ) )
    {
        g_registry._modifiedFiles.enqueue( ResourcePath{ dir } / script );
    }
}

bool Script::eval()
{
    return runBody( 0 );
}

Script::FunctionHandle Script::findFunction( const char* name )
{
    if ( _thread == nullptr )
    {
        reportError( Util::StringFormat( "function [ {} ] requested before eval()", name ) );
        return {};
    }

    const U64 nameHash = _ID( name );
    for ( const FunctionRef& cached : _functionRefs )
    {
        if ( cached._nameHash == nameHash )
        {
            return FunctionHandle{ getGUID(), cached._ref, _generation };
        }
    }

    lua_getglobal( _thread, name );
    if ( !lua_isfunction( _thread, -1 ) )
    {
        lua_pop( _thread, 1 );
        _functionRefs.push_back( FunctionRef{ nameHash, -1 } );
        reportError( Util::StringFormat( "function [ {} ] not found", name ) );
        return {};
    }

    const I32 ref = lua_ref( _thread, -1 );
    lua_pop( _thread, 1 );
    _functionRefs.push_back( FunctionRef{ nameHash, ref } );
    return FunctionHandle{ getGUID(), ref, _generation };
}

Script::NamedFunction Script::followFunction( const char* name )
{
    const FunctionHandle handle = _thread != nullptr ? findFunction( name ) : FunctionHandle{};
    _followedFunctions.push_back( FollowedFunction{ name, handle } );
    return NamedFunction{ getGUID(), _followedFunctions.size() - 1u };
}

void Script::onReload( ReloadCallback&& callback )
{
    _reloadCallbacks.push_back( MOV( callback ) );
}

void Script::onReloadFailed( ReloadCallback&& callback )
{
    _reloadFailedCallbacks.push_back( MOV( callback ) );
}

void Script::onInterrupted( InterruptCallback&& callback )
{
    _interruptCallbacks.push_back( MOV( callback ) );
}

void Script::interrupt()
{
    for ( const InterruptCallback& callback : _interruptCallbacks )
    {
        callback();
    }
}

bool Script::compile( string& bytecodeOut )
{
    string fileSource;
    const string* source = &_source;
    if ( !_scriptFile._fileName.empty() )
    {
        // Taken before the read, so a write that lands during the read still counts as a change
        _readWriteTime = WriteTimeOf( _scriptFile._path / _scriptFile._fileName );
        if ( readFile( _scriptFile._path, _scriptFile._fileName.c_str(), FileType::TEXT, fileSource ) != FileError::NONE )
        {
            _readWriteTime = UNKNOWN_WRITE_TIME;
            reportError( "unable to read the script file" );
            return false;
        }
        source = &fileSource;
    }

    if ( source->empty() )
    {
        reportError( "the script is empty" );
        return false;
    }

    lua_CompileOptions options{};
    options.optimizationLevel = 1;
    options.debugLevel = 1;

    size_t bytecodeSize = 0u;
    char* bytecode = luau_compile( source->data(), source->size(), &options, &bytecodeSize );
    if ( bytecode == nullptr )
    {
        reportError( "the compiler returned no bytecode" );
        return false;
    }

    // A failed compilation returns a zero version byte followed by the error message.
    const bool compiled = bytecodeSize > 0u && bytecode[0] != 0;
    if ( compiled )
    {
        bytecodeOut.assign( bytecode, bytecodeSize );
    }
    else
    {
        reportError( bytecodeSize > 1u ? std::string_view{ bytecode + 1, bytecodeSize - 1u } : std::string_view{ "compilation failed" } );
    }

    std::free( bytecode );
    return compiled;
}

bool Script::runBody( const I32 resultCount )
{
    if ( _state == nullptr )
    {
        reportError( "the script has no Luau VM" );
        return false;
    }

    // Registered on the first attempt, so a script that fails to load can still be fixed by hot reload
    if ( !_registered && !_scriptFile._fileName.empty() )
    {
        LockGuard<Mutex> lock( g_registry._lock );
        g_registry._scripts.push_back( this );
        _registered = true;
    }

    if ( _activeCalls > 0u )
    {
        reportError( "a script cannot run its body again from inside one of its own calls" );
        return false;
    }

    if ( _bytecode.empty() )
    {
        reportError( "the script has no compiled code" );
        return false;
    }

    if ( !_sandboxed )
    {
        luaL_sandbox( _state );
        _sandboxed = true;
    }

    lua_State* thread = lua_newthread( _state );
    luaL_sandboxthread( thread );

    const string chunkName = "=" + _name;
    bool succeeded = luau_load( thread, chunkName.c_str(), _bytecode.data(), _bytecode.size(), 0 ) == 0;
    if ( succeeded )
    {
        ++_activeCalls;
        _runningBody = true;
        succeeded = lua_pcall( thread, 0, resultCount, 0 ) == LUA_OK;
        _runningBody = false;
        --_activeCalls;
    }
    if ( !succeeded )
    {
        reportError( thread );
        lua_pop( _state, 1 );
        return false;
    }

    releaseFunctionRefs();
    if ( _threadRef >= 0 )
    {
        lua_unref( _state, _threadRef );
    }
    _threadRef = lua_ref( _state, -1 );
    lua_pop( _state, 1 );

    _thread = thread;
    ++_generation;
    _loggedErrors.clear();
    interrupt();
    for ( FollowedFunction& function : _followedFunctions )
    {
        function._handle = findFunction( function._name.c_str() );
    }

    return true;
}

bool Script::canModifyGlobals( const char* name )
{
    if ( _state == nullptr )
    {
        reportError( "the script has no Luau VM" );
        return false;
    }

    if ( _sandboxed )
    {
        reportError( Util::StringFormat( "global [ {} ] must be added before the first eval()", name ) );
        return false;
    }

    return true;
}

bool Script::isCallable( const FunctionHandle handle ) const noexcept
{
    return _thread != nullptr && handle.valid() && handle._scriptGUID == getGUID() && handle._generation == _generation;
}

bool Script::finishCall( const I32 argCount )
{
    lua_State* thread = _thread;
    ++_activeCalls;
    const I32 status = lua_pcall( thread, argCount, 0, 0 );
    --_activeCalls;
    if ( status == LUA_OK )
    {
        return true;
    }

    reportError( thread );
    interrupt();
    return false;
}

bool Script::matchesFile( const ResourcePath& filePath ) const
{
    if ( _scriptFile._fileName.empty() )
    {
        return false;
    }

    return pathsAreEquivalent( _scriptFile._path / _scriptFile._fileName, filePath );
}

void Script::reload()
{
    _loggedErrors.clear();

    string bytecode;
    if ( !compile( bytecode ) )
    {
        runReloadCallbacks( _reloadFailedCallbacks );
        return;
    }

    _bytecode.swap( bytecode );
    if ( !runBody( 0 ) )
    {
        _bytecode.swap( bytecode );
        runReloadCallbacks( _reloadFailedCallbacks );
        return;
    }

    Console::printfn( LOCALE_STR( "SCRIPT_RELOADED" ), _name );
    runReloadCallbacks( _reloadCallbacks );
}

void Script::runReloadCallbacks( const vector<ReloadCallback>& callbacks )
{
    // A callback may register more callbacks; those run from the next reload, and copies keep
    // the running callback valid if the vector grows
    const size_t callbackCount = callbacks.size();
    for ( size_t i = 0u; i < callbackCount; ++i )
    {
        const ReloadCallback callback = callbacks[i];
        callback( *this );
    }
}

void Script::releaseFunctionRefs()
{
    for ( const FunctionRef& cached : _functionRefs )
    {
        if ( cached._ref >= 0 )
        {
            lua_unref( _state, cached._ref );
        }
    }
    _functionRefs.clear();
}

void Script::reportError( lua_State* thread )
{
    const char* message = lua_tostring( thread, -1 );
    reportError( message != nullptr ? std::string_view{ message } : std::string_view{ "unknown error" } );
    lua_pop( thread, 1 );
}

void Script::reportError( const std::string_view message )
{
    ++_errorCount;

    const U64 hash = _ID( message );
    if ( _loggedErrors.size() >= Config::Scripting::MAX_LOGGED_ERRORS ||
         eastl::find( _loggedErrors.cbegin(), _loggedErrors.cend(), hash ) != _loggedErrors.cend() )
    {
        return;
    }

    _loggedErrors.push_back( hash );
    Console::errorfn( LOCALE_STR( "SCRIPT_ERROR" ), _name, message );
    if ( _loggedErrors.size() == Config::Scripting::MAX_LOGGED_ERRORS )
    {
        Console::errorfn( LOCALE_STR( "SCRIPT_ERRORS_SUPPRESSED" ), _name );
    }
}

void* Script::Allocate( void* userData, void* ptr, const size_t oldSize, const size_t newSize )
{
    Script* script = static_cast<Script*>(userData);
    // Luau passes the object type in oldSize when ptr is null.
    const size_t previousSize = ptr != nullptr ? oldSize : 0u;

    if ( newSize == 0u )
    {
#if defined(ENABLE_MIMALLOC)
        mi_free( ptr );
#else
        std::free( ptr );
#endif
        script->_memoryBytes -= previousSize;
        return nullptr;
    }

    void* ret = nullptr;
    {
        Memory::ScopedHeapSeam seam( Memory::AllocationOrigin::SCRIPT_VM, newSize );
#if defined(ENABLE_MIMALLOC)
        ret = mi_realloc( ptr, newSize );
#else
        ret = std::realloc( ptr, newSize );
#endif
    }

    if ( ret != nullptr )
    {
        script->_memoryBytes = script->_memoryBytes - previousSize + newSize;
        ++script->_allocationCount;
    }
    return ret;
}

int Script::PrintToConsole( lua_State* state )
{
    const I32 argCount = lua_gettop( state );

    luaL_Strbuf buffer;
    luaL_buffinit( state, &buffer );
    for ( I32 i = 1; i <= argCount; ++i )
    {
        if ( i > 1 )
        {
            luaL_addchar( &buffer, '\t' );
        }
        luaL_tolstring( state, i, nullptr );
        luaL_addvalue( &buffer );
    }
    luaL_pushresult( &buffer );

    Console::printfn( LOCALE_STR( "SCRIPT_CONSOLE_OUTPUT" ), lua_tostring( state, -1 ) );
    return 0;
}

} //namespace Divide
