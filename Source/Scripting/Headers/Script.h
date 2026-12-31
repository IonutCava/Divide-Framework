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
#ifndef DVD_SCRIPTING_SCRIPT_H_
#define DVD_SCRIPTING_SCRIPT_H_

#include <luau/lua.h>
#include <luau/lualib.h>

namespace Divide
{

enum class FileUpdateEvent : U8;

// One sandboxed Luau VM. See Docs/Decisions/0006-luau-scripting-runtime.md.
class Script : public GUIDWrapper
{
public:
    static constexpr I64 UNKNOWN_WRITE_TIME = std::numeric_limits<I64>::min();

    struct FunctionHandle
    {
        // Registry references and generations repeat across scripts, so a handle also names the script that issued it
        I64 _scriptGUID{ -1 };
        I32 _ref{ -1 };
        U32 _generation{ 0u };

        [[nodiscard]] bool valid() const noexcept { return _ref >= 0; }
    };

    // Names a function of whichever body the script runs now
    struct NamedFunction
    {
        I64 _scriptGUID{ -1 };
        size_t _index{ 0u };
    };

    using ReloadCallback = DELEGATE<void, Script&>;
    using InterruptCallback = DELEGATE<void>;

    // A string ending in ".luau" (any letter case) is loaded from that file; anything else is Luau source code.
    explicit Script( std::string_view scriptPathOrCode );
    ~Script() override;

    Script( const Script& ) = delete;
    Script& operator=( const Script& ) = delete;
    Script( Script&& ) = delete;
    Script& operator=( Script&& ) = delete;

    static void idle();
    static bool OnStartup();
    static bool OnShutdown();
    static void onScriptModify( std::string_view dir, std::string_view script, FileUpdateEvent evt );

    // Globals and functions must be added before the first eval(); the sandbox then makes them read-only.
    template<typename T>
    bool setGlobal( const char* name, T value );

    template<typename Func>
    bool registerFunction( const char* name, Func&& function );

    // Runs the script body on a fresh sandboxed thread.
    bool eval();
    template<typename T>
    bool eval( T& resultOut );

    // Resolving the same name again returns the cached handle without allocating.
    [[nodiscard]] FunctionHandle findFunction( const char* name );
    // Finds the function again whenever a new body takes over. May be used before eval(). Calls fail if it is missing.
    [[nodiscard]] NamedFunction followFunction( const char* name );

    // Allocation-free when the arguments are numbers, booleans or vec3<F32> and the script function allocates nothing.
    template<typename... Args>
    bool call( FunctionHandle handle, Args... args );
    template<typename... Args>
    bool call( NamedFunction function, Args... args );

    void onReload( ReloadCallback&& callback );
    // Runs after a hot reload that could not compile or whose body failed. The previous body's functions stay callable.
    void onReloadFailed( ReloadCallback&& callback );
    // For state the script holds in the engine, which must not outlive the code that set it. Runs after a call that
    // failed, when a new body takes over (before the reload callbacks) and when the script is destroyed.
    void onInterrupted( InterruptCallback&& callback );

    [[nodiscard]] size_t memoryBytes() const noexcept { return _memoryBytes; }
    [[nodiscard]] U64 allocationCount() const noexcept { return _allocationCount; }
    [[nodiscard]] U64 errorCount() const noexcept { return _errorCount; }
    [[nodiscard]] size_t loggedErrorCount() const noexcept { return _loggedErrors.size(); }
    [[nodiscard]] U32 generation() const noexcept { return _generation; }
    // True while eval() or a hot reload runs the script body, including any calls the body makes
    [[nodiscard]] bool runningBody() const noexcept { return _runningBody; }
    [[nodiscard]] const string& name() const noexcept { return _name; }

protected:
    [[nodiscard]] bool compile( string& bytecodeOut );
    [[nodiscard]] bool runBody( I32 resultCount );
    [[nodiscard]] bool canModifyGlobals( const char* name );
    [[nodiscard]] bool isCallable( FunctionHandle handle ) const noexcept;
    [[nodiscard]] bool matchesFile( const ResourcePath& filePath ) const;
    bool finishCall( I32 argCount );
    void reload();
    void runReloadCallbacks( const vector<ReloadCallback>& callbacks );
    void releaseFunctionRefs();
    void interrupt();
    void reportError( lua_State* thread );
    void reportError( std::string_view message );

    static void* Allocate( void* userData, void* ptr, size_t oldSize, size_t newSize );
    static int PrintToConsole( lua_State* state );

protected:
    struct FunctionRef
    {
        U64 _nameHash{ 0u };
        I32 _ref{ -1 };
    };

    struct FollowedFunction
    {
        string _name;
        FunctionHandle _handle{};
    };

    vector<ReloadCallback> _reloadCallbacks;
    vector<ReloadCallback> _reloadFailedCallbacks;
    vector<InterruptCallback> _interruptCallbacks;
    vector<FunctionRef> _functionRefs;
    vector<FollowedFunction> _followedFunctions;
    vector<U64> _loggedErrors;
    FileNameAndPath _scriptFile;
    string _source;
    string _bytecode;
    string _name;
    // The script file's write time in microseconds when it was last read; UNKNOWN_WRITE_TIME if it could not be read
    I64 _readWriteTime{ UNKNOWN_WRITE_TIME };
    size_t _memoryBytes{ 0u };
    U64 _allocationCount{ 0u };
    U64 _errorCount{ 0u };
    lua_State* _state{ nullptr };
    lua_State* _thread{ nullptr };
    I32 _threadRef{ -1 };
    U32 _generation{ 0u };
    // Calls and bodies currently running; a body may not be replaced while one is on the stack
    U32 _activeCalls{ 0u };
    bool _sandboxed{ false };
    bool _registered{ false };
    bool _runningBody{ false };
};

} //namespace Divide

#endif //DVD_SCRIPTING_SCRIPT_H_

#include "Script.inl"
