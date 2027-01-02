#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"

#include "Scripting/Headers/Script.h"
#include "Scripting/Headers/SceneScript.h"
#include "Scripting/Headers/SceneScriptBindings.h"
#include "Scenes/Headers/SceneState.h"
#include "Platform/File/Headers/FileUpdateMonitor.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{

namespace
{
    struct PlatformInitScope
    {
        PlatformInitScope()
        {
            platformInitRunListener::PlatformInit();
        }
    };

    struct ScriptTestScope
    {
        PlatformInitScope _platform{};
        platformInitRunListener::LocalizationScope _localization{};
    };

    void WriteTextFile( const std::filesystem::path& path, const char* text )
    {
        std::ofstream file( path, std::ios::binary | std::ios::trunc );
        file << text;
    }

    [[nodiscard]] std::filesystem::path MakeFixtureDirectory( const char* tag )
    {
        static U32 s_counter = 0u;
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                                ("divide-script-" + std::string( tag ) + "-" + std::to_string( suffix ) + "-" + std::to_string( s_counter++ ));
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        return directory;
    }

    [[nodiscard]] D64 DoubleValue( const D64 value ) noexcept
    {
        return value * 2.0;
    }

    struct ThrowingCopy
    {
        ThrowingCopy() = default;
        ThrowingCopy( const ThrowingCopy& )
        {
            if ( UnitTests::ThrowingDoublesEnabled() )
            {
                throw std::runtime_error( "copy failed" );
            }
        }
        ThrowingCopy( ThrowingCopy&& ) noexcept = default;

        void operator()() const noexcept
        {
        }
    };

    /// Two players in the game, without a scene
    struct PlayerEffectsFixture
    {
        ScriptTestScope _scope{};
        std::array<SceneStatePerPlayer, 2u> _players;
        size_t _playerCount = _players.size();
        SceneScriptBindings _bindings
        {
            nullptr,
            [this]( const PlayerIndex idx ) { return idx < _playerCount ? &_players[idx].viewEffects() : nullptr; }
        };

        [[nodiscard]] ViewEffects& effects( const PlayerIndex idx ) { return _players[idx].viewEffects(); }
    };

    constexpr const char* g_setEveryEffect = R"(
        function setAll(player)
            assert(setPlayerDepthOfField(player, 0.5, 20, vector.create(1, 2, 0.03), vector.create(3, 4, 0.02)))
            assert(setPlayerMotionBlur(player, 0.125))
            assert(setPlayerNoise(player, 0.25))
            assert(setPlayerVignette(player, 0.375, vector.create(1, 0, 0)))
            assert(setPlayerUnderwater(player, 0.625))
            assert(setPlayerFade(player, 0.75, vector.create(0, 0, 1)))
        end
        local names = {"DepthOfField", "MotionBlur", "Noise", "Vignette", "Underwater", "Fade"}
        function clearOne(player, index) assert(clearPlayerEffect(player, names[index])) end
        function clearAll(player) assert(clearPlayerEffects(player)) end
        function trySetNoise(player) setPlayerNoise(player, 0.25) end
        function fail(player) setAll(player) error("broken") end
    )";

    void NotifyModified( const std::filesystem::path& file )
    {
        Script::onScriptModify( file.parent_path().string(), file.filename().string(), FileUpdateEvent::MODIFIED );
        Script::idle();
    }
}

TEST_CASE( "Scene scripts require an exact project opt-in", "[scripting][scene-script]" )
{
    const ScriptTestScope scope{};
    XML::Document project{ XML::KeyCase::INSENSITIVE };
    REQUIRE( project.parse( R"(
        <config>
            <startupScene>Plain</startupScene>
            <sceneScripts>
                <scene>First</scene>
                <scene>Second Scene</scene>
                <asset>Plain</asset>
                <scene>../Imported</scene>
            </sceneScripts>
        </config>
    )", XML::Whitespace::TRIM, "config.xml" ) );

    const XML::Node config = project.root().child( "config" );
    CHECK( SceneScript::EnabledFor( config, "First" ) );
    CHECK( SceneScript::EnabledFor( config, "Second Scene" ) );
    CHECK_FALSE( SceneScript::EnabledFor( config, "first" ) );
    CHECK_FALSE( SceneScript::EnabledFor( config, "Plain" ) );
    CHECK_FALSE( SceneScript::EnabledFor( config, "Imported" ) );
    CHECK_FALSE( SceneScript::EnabledFor( {}, "First" ) );
}

TEST_CASE( "Scene script uses fixed seconds and refreshes its callback on reload", "[scripting][scene-script]" )
{
    const ScriptTestScope scope{};
    const ResourcePath scene{ MakeFixtureDirectory( "scene" ) };
    SCOPE_EXIT
    {
        DIVIDE_UNUSED( removeDirectory( scene ) );
    };
    const ResourcePath scripts = scene / "scripts";
    REQUIRE( createDirectory( scripts ) == FileError::NONE );
    const auto writeScript = [&scripts]( const std::string_view source )
    {
        REQUIRE( writeFile( scripts, "scene.luau", source.data(), source.size(), FileType::TEXT ) == FileError::NONE );
    };
    const auto reload = [&]()
    {
        NotifyModified( scripts.fileSystemPath() / "scene.luau" );
    };

    writeScript( R"(
        assert(type(findNode) == "function" and type(setPosition) == "function")
        assert(io == nil and loadfile == nil)
        local calls = 0
        function updateScene(dt)
            calls += 1
            assert(dt == calls * 0.125)
        end
    )" );
    SceneScript script( scene, nullptr );
    REQUIRE( script.update( 125000u ) );
    CHECK( script.update( 0u ) );
    CHECK( script.update( 250000u ) );

    writeScript( "error('bad edit')" );
    reload();
    CHECK( script.update( 375000u ) );

    writeScript( "function unrelated() end" );
    reload();
    CHECK_FALSE( script.update( 500000u ) );

    writeScript( "function updateScene(dt) assert(dt == 0.25) end" );
    reload();
    CHECK_FALSE( script.update( 125000u ) );
    CHECK( script.update( 250000u ) );
}

TEST_CASE( "Script evaluates an inline expression", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( "return 5.3 + 2.1" );
    D64 result = 0.0;
    CHECK_TRUE( input.eval( result ) );
    CHECK_COMPARE( result, 7.4 );
}

TEST_CASE( "Script calls a bound C++ function", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( R"(
        local function addTwo(x)
            return x + 2
        end
        return applyToVariable(addTwo(0))
    )" );

    I32 variable = 0;
    CHECK_TRUE( input.registerFunction( "applyToVariable", [&variable]( const I32 value )
    {
        variable += value;
        return true;
    }) );

    bool result = false;
    CHECK_TRUE( input.eval( result ) );
    CHECK_TRUE( result );
    CHECK_EQUAL( variable, 2 );
}

TEST_CASE( "Script globals, vectors and function handles", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( R"(
        function scale(v, factor)
            store(v * factor + offset)
        end
    )" );

    vec3<F32> stored{};
    CHECK_TRUE( input.setGlobal( "offset", vec3<F32>{ 1.f, 2.f, 3.f } ) );
    CHECK_TRUE( input.registerFunction( "store", [&stored]( const vec3<F32> value ) { stored = value; } ) );
    CHECK_TRUE( input.eval() );

    const Script::FunctionHandle scale = input.findFunction( "scale" );
    REQUIRE( scale.valid() );
    CHECK_TRUE( input.call( scale, vec3<F32>{ 1.f, 1.f, 1.f }, 2.0 ) );
    CHECK_EQUAL( stored, (vec3<F32>{ 3.f, 4.f, 5.f }) );

    CHECK_FALSE( input.findFunction( "missing" ).valid() );
}

TEST_CASE( "Script binder converts strings and number edges", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( R"(
        function text() receiveText('hello') end
        function i64Max() receiveI64(9223372036854775808) end
        function i64Min() receiveI64(-9223372036854775808) end
        function u64Max() receiveU64(18446744073709551616) end
        function u64Large() receiveU64(9007199254740992) end
        function f32Huge() receiveF32(1e300) end
        function f32Inf() receiveF32(math.huge) end
    )" );

    std::string text;
    I64 i64 = 0;
    U64 u64 = 0u;
    F32 f32 = 0.f;
    CHECK_TRUE( input.registerFunction( "receiveText", [&text]( const std::string_view value ) { text = value; } ) );
    CHECK_TRUE( input.registerFunction( "receiveI64", [&i64]( const I64 value ) { i64 = value; } ) );
    CHECK_TRUE( input.registerFunction( "receiveU64", [&u64]( const U64 value ) { u64 = value; } ) );
    CHECK_TRUE( input.registerFunction( "receiveF32", [&f32]( const F32 value ) { f32 = value; } ) );
    CHECK_TRUE( input.eval() );

    CHECK_TRUE( input.call( input.findFunction( "text" ) ) );
    CHECK_EQUAL( text, std::string( "hello" ) );

    CHECK_FALSE( input.call( input.findFunction( "i64Max" ) ) );
    CHECK_EQUAL( i64, 0 );
    CHECK_TRUE( input.call( input.findFunction( "i64Min" ) ) );
    CHECK_EQUAL( i64, std::numeric_limits<I64>::lowest() );

    CHECK_FALSE( input.call( input.findFunction( "u64Max" ) ) );
    CHECK_EQUAL( u64, 0u );
    CHECK_TRUE( input.call( input.findFunction( "u64Large" ) ) );
    CHECK_EQUAL( u64, 9007199254740992u );

    CHECK_FALSE( input.call( input.findFunction( "f32Huge" ) ) );
    CHECK_TRUE( input.call( input.findFunction( "f32Inf" ) ) );
    CHECK_TRUE( std::isinf( f32 ) );
}

TEST_CASE( "Script handles follow the body that created them", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( "function f() end print('script', 1, true)" );
    CHECK_TRUE( input.eval() );

    const Script::FunctionHandle first = input.findFunction( "f" );
    REQUIRE( first.valid() );

    const U64 allocationsBefore = input.allocationCount();
    const Script::FunctionHandle cached = input.findFunction( "f" );
    CHECK_EQUAL( cached._ref, first._ref );
    CHECK_EQUAL( input.allocationCount(), allocationsBefore );

    CHECK_TRUE( input.eval() );
    CHECK_FALSE( input.call( first ) );
    CHECK_TRUE( input.call( input.findFunction( "f" ) ) );

    CHECK_FALSE( input.findFunction( "missing" ).valid() );
    const U64 errorsAfterMiss = input.errorCount();
    const U64 allocationsAfterMiss = input.allocationCount();
    CHECK_FALSE( input.findFunction( "missing" ).valid() );
    CHECK_EQUAL( input.errorCount(), errorsAfterMiss );
    CHECK_EQUAL( input.allocationCount(), allocationsAfterMiss );
}

TEST_CASE( "Script registration accepts noexcept functions and survives throwing copies", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( "return doubleValue(2.5)" );
    CHECK_TRUE( input.registerFunction( "doubleValue", &DoubleValue ) );

    const ThrowingCopy throwingCopy{};
    CHECK_THROWS( input.registerFunction( "throwingCopy", throwingCopy ) );

    D64 result = 0.0;
    CHECK_TRUE( input.eval( result ) );
    CHECK_COMPARE( result, 5.0 );
}

TEST_CASE( "Script calls through a handle allocate nothing", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( R"(
        local total = 0
        function step(dt, index, flag)
            local a = math.sin(dt) * index
            if flag then
                total += a
            end
            accumulate(total, vector.create(a, dt, index))
        end
    )" );

    D64 sum = 0.0;
    CHECK_TRUE( input.registerFunction( "accumulate", [&sum]( const D64 total, const vec3<F32> v ) { sum = total + v.x; } ) );
    CHECK_TRUE( input.eval() );

    const Script::FunctionHandle step = input.findFunction( "step" );
    REQUIRE( step.valid() );
    CHECK_TRUE( input.call( step, 0.016, 1, true ) );

    const U64 allocationsBefore = input.allocationCount();
    const size_t bytesBefore = input.memoryBytes();
    for ( I32 i = 0; i < 1000; ++i )
    {
        CHECK_TRUE( input.call( step, 0.016, i, (i & 1) == 0 ) );
    }
    CHECK_EQUAL( input.allocationCount(), allocationsBefore );
    CHECK_EQUAL( input.memoryBytes(), bytesBefore );
    CHECK_NOT_EQUAL( sum, 0.0 );
}

TEST_CASE( "Script errors are reported, not thrown", "[scripting]" )
{
    const ScriptTestScope scope{};

    SECTION( "Compile error" )
    {
        Script input( "return 1 +" );
        CHECK_FALSE( input.eval() );
    }

    SECTION( "Runtime error in the body" )
    {
        Script input( "error('broken')" );
        CHECK_FALSE( input.eval() );
    }

    SECTION( "Runtime error in a called function keeps the script usable" )
    {
        Script input( R"(
            function fails() error('broken') end
            function works() mark() end
        )" );
        I32 marks = 0;
        CHECK_TRUE( input.registerFunction( "mark", [&marks]() { ++marks; } ) );
        CHECK_TRUE( input.eval() );

        CHECK_FALSE( input.call( input.findFunction( "fails" ) ) );
        CHECK_TRUE( input.call( input.findFunction( "works" ) ) );
        CHECK_EQUAL( marks, 1 );
    }

    SECTION( "Bad argument to a bound function" )
    {
        Script input( R"(
            function wrongType() takesInteger('text') end
            function fraction() takesInteger(1.5) end
            function outOfRange() takesInteger(-1) end
        )" );
        U32 received = 0u;
        CHECK_TRUE( input.registerFunction( "takesInteger", [&received]( const U32 value ) { received = value; } ) );
        CHECK_TRUE( input.eval() );

        CHECK_FALSE( input.call( input.findFunction( "wrongType" ) ) );
        CHECK_FALSE( input.call( input.findFunction( "fraction" ) ) );
        CHECK_FALSE( input.call( input.findFunction( "outOfRange" ) ) );
        CHECK_EQUAL( received, 0u );
    }

    SECTION( "C++ exception from a bound function" )
    {
        Script input( "function throws() fail() end" );
        CHECK_TRUE( input.registerFunction( "fail", []() { if ( UnitTests::ThrowingDoublesEnabled() ) { throw std::runtime_error( "bound failure" ); } } ) );
        CHECK_TRUE( input.eval() );
        CHECK_FALSE( input.call( input.findFunction( "throws" ) ) );
    }

    SECTION( "Non-standard C++ exception from a bound function" )
    {
        Script input( R"(
            function throws() fail() end
            function works() end
        )" );
        CHECK_TRUE( input.registerFunction( "fail", []() { if ( UnitTests::ThrowingDoublesEnabled() ) { throw 42; } } ) );
        CHECK_TRUE( input.eval() );
        CHECK_FALSE( input.call( input.findFunction( "throws" ) ) );
        CHECK_TRUE( input.call( input.findFunction( "works" ) ) );
    }

    SECTION( "Each distinct message is logged once" )
    {
        Script input( R"(
            function a() error('a') end
            function b() error('b') end
            function numbered(i) error('error ' .. i) end
        )" );
        CHECK_TRUE( input.eval() );

        const Script::FunctionHandle a = input.findFunction( "a" );
        const Script::FunctionHandle b = input.findFunction( "b" );
        for ( I32 i = 0; i < 10; ++i )
        {
            CHECK_FALSE( input.call( a ) );
            CHECK_FALSE( input.call( b ) );
        }
        CHECK_EQUAL( input.errorCount(), 20u );
        CHECK_EQUAL( input.loggedErrorCount(), 2u );

        const Script::FunctionHandle numbered = input.findFunction( "numbered" );
        for ( I32 i = 0; i < 100; ++i )
        {
            CHECK_FALSE( input.call( numbered, i ) );
        }
        CHECK_EQUAL( input.loggedErrorCount(), Config::Scripting::MAX_LOGGED_ERRORS );

        CHECK_TRUE( input.eval() );
        CHECK_EQUAL( input.loggedErrorCount(), 0u );
    }

    SECTION( "Wrong result type" )
    {
        Script input( "return 'text'" );
        D64 result = 0.0;
        CHECK_FALSE( input.eval( result ) );
    }

    SECTION( "Calling an invalid handle" )
    {
        Script input( "function f() end" );
        CHECK_FALSE( input.call( Script::FunctionHandle{} ) );
        CHECK_TRUE( input.eval() );
        CHECK_FALSE( input.call( Script::FunctionHandle{} ) );
    }
}

TEST_CASE( "Script sandbox protects built-ins and bindings", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script input( R"(
        function overwriteBuiltin() math.sin = nil end
        function writeGlobal() scriptValue = 3 end
        function readGlobal() report(scriptValue) end
    )" );

    D64 reported = 0.0;
    CHECK_TRUE( input.setGlobal( "engineValue", 1.0 ) );
    CHECK_TRUE( input.registerFunction( "report", [&reported]( const D64 value ) { reported = value; } ) );
    CHECK_TRUE( input.eval() );

    CHECK_FALSE( input.call( input.findFunction( "overwriteBuiltin" ) ) );
    CHECK_TRUE( input.call( input.findFunction( "writeGlobal" ) ) );
    CHECK_TRUE( input.call( input.findFunction( "readGlobal" ) ) );
    CHECK_COMPARE( reported, 3.0 );

    CHECK_FALSE( input.setGlobal( "late", 1.0 ) );
    CHECK_FALSE( input.registerFunction( "lateFunction", []() {} ) );
}

TEST_CASE( "Script hot reload swaps the body and invalidates handles", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directory = MakeFixtureDirectory( "reload" );
    REQUIRE( pathExists( ResourcePath{ directory } ) );
    const std::filesystem::path scriptPath = directory / "reloadTest.luau";
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };

    WriteTextFile( scriptPath, "function value() report(1) end" );

    Script input( scriptPath.string() );
    D64 reported = 0.0;
    I32 reloads = 0;
    Script::FunctionHandle value{};
    CHECK_TRUE( input.registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );
    input.onReload( [&reloads, &value]( Script& script )
    {
        ++reloads;
        value = script.findFunction( "value" );
    });
    CHECK_TRUE( input.eval() );

    value = input.findFunction( "value" );
    const Script::FunctionHandle first = value;
    CHECK_TRUE( input.call( value ) );
    CHECK_COMPARE( reported, 1.0 );

    SECTION( "A valid edit reloads and the callback resolves handles again" )
    {
        WriteTextFile( scriptPath, "function value() report(2) end" );
        NotifyModified( scriptPath );

        CHECK_EQUAL( reloads, 1 );
        CHECK_FALSE( input.call( first ) );
        CHECK_TRUE( input.call( value ) );
        CHECK_COMPARE( reported, 2.0 );
    }

    SECTION( "An edit that fails to compile keeps the previous version" )
    {
        WriteTextFile( scriptPath, "function value( report(3) end" );
        NotifyModified( scriptPath );

        CHECK_EQUAL( reloads, 0 );
        reported = 0.0;
        CHECK_TRUE( input.call( first ) );
        CHECK_COMPARE( reported, 1.0 );
    }

    SECTION( "A failed reload is logged even after the error cap was reached" )
    {
        for ( size_t i = 0u; i < Config::Scripting::MAX_LOGGED_ERRORS; ++i )
        {
            CHECK_FALSE( input.call( input.findFunction( Util::StringFormat( "missing{}", i ).c_str() ) ) );
        }
        CHECK_EQUAL( input.loggedErrorCount(), Config::Scripting::MAX_LOGGED_ERRORS );

        WriteTextFile( scriptPath, "function value( report(5) end" );
        NotifyModified( scriptPath );

        CHECK_EQUAL( reloads, 0 );
        CHECK_EQUAL( input.loggedErrorCount(), 1u );
    }

    SECTION( "An edit whose body fails keeps the previous version" )
    {
        WriteTextFile( scriptPath, "function value() report(4) end error('broken body')" );
        NotifyModified( scriptPath );

        CHECK_EQUAL( reloads, 0 );
        reported = 0.0;
        CHECK_TRUE( input.call( first ) );
        CHECK_COMPARE( reported, 1.0 );
    }
}

TEST_CASE( "Script hot reload recovers a script whose first eval failed", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directory = MakeFixtureDirectory( "recover" );
    REQUIRE( pathExists( ResourcePath{ directory } ) );
    const std::filesystem::path scriptPath = directory / "recoverTest.luau";
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };

    D64 reported = 0.0;
    I32 reloads = 0;
    Script::FunctionHandle value{};

    SECTION( "A compile error at load" )
    {
        WriteTextFile( scriptPath, "function value( report(1) end" );
    }
    SECTION( "A body that fails at load" )
    {
        WriteTextFile( scriptPath, "function value() report(1) end error('broken body')" );
    }

    Script input( scriptPath.string() );
    CHECK_TRUE( input.registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );
    input.onReload( [&reloads, &value]( Script& script )
    {
        ++reloads;
        value = script.findFunction( "value" );
    });
    CHECK_FALSE( input.eval() );
    CHECK_FALSE( input.call( input.findFunction( "value" ) ) );

    WriteTextFile( scriptPath, "function value() report(2) end" );
    NotifyModified( scriptPath );

    CHECK_EQUAL( reloads, 1 );
    CHECK_TRUE( input.call( value ) );
    CHECK_COMPARE( reported, 2.0 );
}

TEST_CASE( "Script reports a failed hot reload apart from a successful one", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directory = MakeFixtureDirectory( "reload-failed" );
    const std::filesystem::path scriptPath = directory / "failed.luau";
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };
    WriteTextFile( scriptPath, "function value() report(1) end" );

    D64 reported = 0.0;
    I32 reloads = 0;
    I32 failures = 0;
    bool calledFromNotice = false;
    Script input( scriptPath.string() );
    REQUIRE( input.registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );
    const Script::NamedFunction value = input.followFunction( "value" );
    input.onReload( [&reloads]( Script& ) { ++reloads; } );
    input.onReloadFailed( [&failures, &calledFromNotice, value]( Script& script )
    {
        ++failures;
        calledFromNotice = script.call( value );
    } );
    REQUIRE( input.eval() );
    CHECK_EQUAL( failures, 0 );

    SECTION( "The body fails" )
    {
        WriteTextFile( scriptPath, "function value() report(2) end error('broken body')" );
    }
    SECTION( "The edit does not compile" )
    {
        WriteTextFile( scriptPath, "function value( report(2) end" );
    }
    NotifyModified( scriptPath );

    CHECK_EQUAL( failures, 1 );
    CHECK_EQUAL( reloads, 0 );
    CHECK_TRUE( calledFromNotice );
    CHECK_COMPARE( reported, 1.0 );

    WriteTextFile( scriptPath, "function value() report(3) end" );
    NotifyModified( scriptPath );

    CHECK_EQUAL( failures, 1 );
    CHECK_EQUAL( reloads, 1 );
    CHECK_TRUE( input.call( value ) );
    CHECK_COMPARE( reported, 3.0 );
}

TEST_CASE( "Script finds a followed function again after each reload", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directory = MakeFixtureDirectory( "follow" );
    const std::filesystem::path scriptPath = directory / "follow.luau";
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };
    WriteTextFile( scriptPath, "function value() report(1) end" );

    D64 reported = 0.0;
    auto input = std::make_unique<Script>( scriptPath.string() );
    REQUIRE( input->registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );

    SECTION( "The function is removed and added again" )
    {
        const Script::NamedFunction value = input->followFunction( "value" );
        CHECK_FALSE( input->call( value ) );
        CHECK_EQUAL( input->errorCount(), 0u );

        bool readyInCallback = false;
        input->onReload( [&readyInCallback, value]( Script& script ) { readyInCallback = script.call( value ); } );
        REQUIRE( input->eval() );
        CHECK_TRUE( input->call( value ) );
        CHECK_COMPARE( reported, 1.0 );

        WriteTextFile( scriptPath, "function other() report(2) end" );
        NotifyModified( scriptPath );
        CHECK_FALSE( readyInCallback );
        CHECK_FALSE( input->call( value ) );
        CHECK_COMPARE( reported, 1.0 );
        CHECK_EQUAL( input->errorCount(), 1u );

        WriteTextFile( scriptPath, "function value() report(3) end" );
        NotifyModified( scriptPath );
        CHECK_TRUE( readyInCallback );
        CHECK_COMPARE( reported, 3.0 );
    }

    SECTION( "The owner is destroyed before the script" )
    {
        REQUIRE( input->eval() );
        auto owner = std::make_unique<Script::NamedFunction>( input->followFunction( "value" ) );
        CHECK_TRUE( input->call( *owner ) );
        owner.reset();

        WriteTextFile( scriptPath, "function value() report(2) end" );
        NotifyModified( scriptPath );
        CHECK_EQUAL( input->generation(), 2u );
        CHECK_TRUE( input->call( input->followFunction( "value" ) ) );
        CHECK_COMPARE( reported, 2.0 );
    }

    SECTION( "The script is destroyed before the owner" )
    {
        REQUIRE( input->eval() );
        const Script::NamedFunction value = input->followFunction( "value" );
        input.reset();

        Script next( scriptPath.string() );
        REQUIRE( next.registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );
        REQUIRE( next.eval() );
        const Script::NamedFunction nextValue = next.followFunction( "value" );
        CHECK_FALSE( next.call( value ) );
        CHECK_COMPARE( reported, 0.0 );
        CHECK_TRUE( next.call( nextValue ) );
        CHECK_COMPARE( reported, 1.0 );
    }
}

TEST_CASE( "Script hot reload only touches the edited file", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directoryA = MakeFixtureDirectory( "a" );
    const std::filesystem::path directoryB = MakeFixtureDirectory( "b" );
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directoryA } );
        const FileError removeErrorB = removeDirectory( ResourcePath{ directoryB } );
        DIVIDE_UNUSED( removeError );
        DIVIDE_UNUSED( removeErrorB );
    };

    const std::filesystem::path pathA = directoryA / "update.luau";
    const std::filesystem::path pathB = directoryB / "update.luau";
    WriteTextFile( pathA, "function f() end" );
    WriteTextFile( pathB, "function f() end" );

    Script scriptA( pathA.string() );
    Script scriptB( pathB.string() );
    I32 reloadsA = 0;
    I32 reloadsB = 0;
    scriptA.onReload( [&reloadsA]( Script& ) { ++reloadsA; } );
    scriptB.onReload( [&reloadsB]( Script& ) { ++reloadsB; } );
    CHECK_TRUE( scriptA.eval() );
    CHECK_TRUE( scriptB.eval() );

    WriteTextFile( pathA, "function f() return 1 end" );
    NotifyModified( pathA );

    CHECK_EQUAL( reloadsA, 1 );
    CHECK_EQUAL( reloadsB, 0 );
}

TEST_CASE( "Script reload callbacks may create and destroy other scripts", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directory = MakeFixtureDirectory( "callbacks" );
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };

    const std::filesystem::path sharedPath = directory / "shared.luau";
    const std::filesystem::path otherPath = directory / "other.luau";
    WriteTextFile( sharedPath, "function f() end" );
    WriteTextFile( otherPath, "function g() end" );

    Script first( sharedPath.string() );
    auto second = std::make_unique<Script>( sharedPath.string() );
    I32 firstReloads = 0;
    I32 secondReloads = 0;
    bool otherEvaluated = false;
    first.onReload( [&]( Script& )
    {
        ++firstReloads;
        second.reset();
        Script other( otherPath.string() );
        otherEvaluated = other.eval();
    });
    second->onReload( [&secondReloads]( Script& ) { ++secondReloads; } );
    CHECK_TRUE( first.eval() );
    CHECK_TRUE( second->eval() );

    WriteTextFile( sharedPath, "function f() return 1 end" );
    NotifyModified( sharedPath );

    CHECK_EQUAL( firstReloads, 1 );
    CHECK_EQUAL( secondReloads, 0 );
    CHECK_TRUE( otherEvaluated );
    CHECK_TRUE( second == nullptr );
}

TEST_CASE( "Scene script bindings register exactly their listed calls", "[scripting]" )
{
    const ScriptTestScope scope{};

    constexpr const char* countGlobalFunctions = R"(
        local count = 0
        for _, value in getmetatable(getfenv()).__index do
            if type(value) == "function" then
                count += 1
            end
        end
        return count
    )";

    Script withoutBindings( countGlobalFunctions );
    D64 functionsBefore = 0.0;
    REQUIRE( withoutBindings.eval( functionsBefore ) );

    SceneScriptBindings bindings( nullptr );
    Script withBindings( countGlobalFunctions );
    CHECK_TRUE( bindings.registerWith( withBindings ) );
    D64 functionsAfter = 0.0;
    REQUIRE( withBindings.eval( functionsAfter ) );

    CHECK_EQUAL( to_size( functionsAfter - functionsBefore ), SceneScriptBindings::CallNames().size() );

    for ( const char* name : SceneScriptBindings::CallNames() )
    {
        INFO( name );
        CHECK_TRUE( withBindings.findFunction( name ).valid() );
    }
}

TEST_CASE( "Scene script bindings ignore invalid handles without allocating", "[scripting]" )
{
    const ScriptTestScope scope{};

    SceneScriptBindings bindings( nullptr );
    Script input( R"(
        missing = findNode("does-not-exist")
        function touch(handle)
            local position = getPosition(handle)
            setPosition(handle, position + vector.create(1, 2, 3))
            setRotation(handle, 90, 45, 10)
            setScale(handle, vector.create(2, 2, 2))
            snapTransform(handle)
            setEmissive(handle, vector.create(-1, 2, 3))
            setLightColour(handle, vector.create(1, 0, 0))
            setLightIntensity(handle, 3)
            setLightRange(handle, 25)
            setRectangleRadiance(handle, -1)
            setHeatHazeStrength(handle, 0.1)
            setHeatHazeEnabled(handle, false)
            assert(getHeatHazeStrength(handle) == 0)
            assert(getRectangleRadiance(handle) == 0)
            assert(not playSound("none.ogg", 1) and not playSoundAt("none.ogg", position, 1))
            loopSound("none.ogg", 1)
            stopLoop("none.ogg")
            assert(getCameraPosition() == vector.zero)
            assert( playAnimation( handle, "walk" ) == false )
            setAnimationPlaying( handle, false )
            setAnimationSpeed( handle, 2 )
            setAnimationReverse( handle, true )
            setAnimationTimeOffset( handle, 1.5 )
            setAnimationSpeed( handle, -1 )
            setAnimationTimeOffset( handle, 0 / 0 )
            setAnimationSpeed( handle, -1e300 )
            setAnimationTimeOffset( handle, -1e300 )
            setAnimationSpeed( handle, -1e-100 )
            setAnimationTimeOffset( handle, 1e300 )
            assert( crossfadeAnimation( handle, "walk", 0.5 ) == false )
            assert( crossfadeAnimation( handle, "walk", -1 ) == false )
            assert( playAnimationLayer( handle, 1, "wave", "spine", 0.25, false ) == false )
            assert( playAnimationLayer( handle, 9, "wave", "", 0 / 0, true ) == false )
            stopAnimationLayer( handle, 1, 0.25 )
            stopAnimationLayer( handle, 0, -1 )
            assert(emitParticleBurst(handle, 3) == false)
            assert(emitParticleBurst(handle, 1.5) == false)
            assert(emitParticleBurst(handle, -1) == false)
            assert(emitParticleBurst(handle, 4294967296) == false)
            assert(emitParticleBurst(handle, math.huge) == false)
            assert(emitParticleBurst(0/0, 1) == false)
            report(position, getEmissive(handle), getLightIntensity(handle))
        end
    )" );

    vec3<F32> reported{ -1.f };
    vec3<F32> emission{ -1.f };
    F32 intensity = -1.f;
    CHECK_TRUE( bindings.registerWith( input ) );
    CHECK_TRUE( input.registerFunction( "report", [&]( const vec3<F32> position, const vec3<F32> colour, const F32 lightIntensity )
    {
        reported = position;
        emission = colour;
        intensity = lightIntensity;
    } ) );
    CHECK_TRUE( input.eval() );

    const Script::FunctionHandle touch = input.findFunction( "touch" );
    REQUIRE( touch.valid() );
    CHECK_TRUE( input.call( touch, -1 ) );
    CHECK_EQUAL( reported, VECTOR3_ZERO );
    CHECK_EQUAL( emission, VECTOR3_ZERO );
    CHECK_EQUAL( intensity, 0.f );

    const U64 allocationsBefore = input.allocationCount();
    for ( I32 handle = -1; handle < 100; ++handle )
    {
        CHECK_TRUE( input.call( touch, handle ) );
    }
    CHECK_EQUAL( input.allocationCount(), allocationsBefore );
    CHECK_EQUAL( input.errorCount(), 0u );
}

TEST_CASE( "Scene fades reject invalid seconds and report an unavailable scene", "[scripting]" )
{
    const ScriptTestScope scope{};
    SceneScriptBindings bindings( nullptr );
    Script input( R"(
        local function checkFade(fade)
            for _, seconds in {0, -1, 0/0, math.huge, -math.huge, 1e308, "1"} do
                assert(not pcall(fade, seconds))
            end
            assert(fade(0.25) == false)
        end
        checkFade(fadeToBlack)
        checkFade(fadeFromBlack)
    )" );
    REQUIRE( bindings.registerWith( input ) );
    CHECK_TRUE( input.eval() );
}

TEST_CASE( "Scripts can set and clear every effect of one player's view", "[scripting][view-effects]" )
{
    PlayerEffectsFixture fixture{};
    Script input( g_setEveryEffect );
    REQUIRE( fixture._bindings.registerWith( input ) );
    REQUIRE( input.eval() );
    REQUIRE( input.call( input.findFunction( "setAll" ), 1 ) );

    const ViewEffects unset{};
    const ViewEffects& effects = fixture.effects( 1u );
    VisitViewEffects( [&]( const std::string_view name, const auto... members )
    {
        INFO( "effect without a working script call: " << name );
        const string call = "setPlayer" + string{ name.data(), name.size() };
        const auto calls = SceneScriptBindings::CallNames();
        CHECK( std::ranges::find( calls, std::string_view{ call.c_str() }, []( const char* entry ) { return std::string_view{ entry }; } ) != calls.end() );
        CHECK( ((effects.*members != unset.*members) && ...) );
    } );

    const ViewDepthOfField expected
    {
        ._strength   = 0.5f,
        ._focalDepth = 20.f,
        ._nearStart  = 1.f,
        ._nearRange  = 2.f,
        ._farStart   = 3.f,
        ._farRange   = 4.f,
        ._nearRadius = 0.03f,
        ._farRadius  = 0.02f
    };
    REQUIRE( effects._depthOfField.has_value() );
    CHECK( *effects._depthOfField == expected );
    CHECK( effects._motionBlur == 0.125f );
    CHECK( effects._noise == 0.25f );
    CHECK( effects._vignette == 0.375f );
    CHECK( effects._vignetteColour == FColour3{ 1.f, 0.f, 0.f } );
    CHECK( effects._underwater == 0.625f );
    CHECK( effects._fadeStrength == 0.75f );
    CHECK( effects._fadeColour == FColour3{ 0.f, 0.f, 1.f } );
    CHECK( fixture.effects( 0u ) == unset );

    REQUIRE( input.call( input.findFunction( "setAll" ), 0 ) );
    REQUIRE( input.call( input.findFunction( "clearOne" ), 1, 3 ) );
    CHECK_FALSE( effects._noise.has_value() );
    CHECK( effects._vignette == 0.375f );
    CHECK( fixture.effects( 0u )._noise == 0.25f );

    REQUIRE( input.call( input.findFunction( "clearAll" ), 1 ) );
    CHECK( effects == unset );
    CHECK_FALSE( fixture.effects( 0u ) == unset );
}

TEST_CASE( "Clearing a player effect by name unsets that effect alone", "[scripting][view-effects]" )
{
    PlayerEffectsFixture fixture{};
    Script input( g_setEveryEffect );
    REQUIRE( fixture._bindings.registerWith( input ) );
    REQUIRE( input.eval() );

    // In the order of the script's names. Several effects have the same type, so a mix-up between them compiles.
    const std::pair<const char*, DELEGATE<void, ViewEffects&>> clearedByName[]
    {
        { "DepthOfField", []( ViewEffects& effects ) { effects._depthOfField.reset(); } },
        { "MotionBlur", []( ViewEffects& effects ) { effects._motionBlur.reset(); } },
        { "Noise", []( ViewEffects& effects ) { effects._noise.reset(); } },
        { "Vignette", []( ViewEffects& effects ) { effects._vignette.reset(); effects._vignetteColour = VECTOR3_ZERO; } },
        { "Underwater", []( ViewEffects& effects ) { effects._underwater.reset(); } },
        { "Fade", []( ViewEffects& effects ) { effects._fadeStrength = 0.f; effects._fadeColour = VECTOR3_ZERO; } }
    };

    size_t effectCount = 0u;
    VisitViewEffects( [&]( const std::string_view, const auto... ) { ++effectCount; } );
    CHECK_EQUAL( std::size( clearedByName ), effectCount );

    I32 scriptIndex = 0;
    for ( const auto& [name, clear] : clearedByName )
    {
        INFO( name );
        REQUIRE( input.call( input.findFunction( "setAll" ), 0 ) );
        ViewEffects expected = fixture.effects( 0u );
        clear( expected );
        REQUIRE( input.call( input.findFunction( "clearOne" ), 0, ++scriptIndex ) );
        CHECK( fixture.effects( 0u ) == expected );
    }
}

TEST_CASE( "A script's player effects end with the code that set them", "[scripting][view-effects]" )
{
    PlayerEffectsFixture fixture{};
    const ViewEffects unset{};

    SECTION( "A failed call" )
    {
        Script input( g_setEveryEffect );
        REQUIRE( fixture._bindings.registerWith( input ) );
        REQUIRE( input.eval() );
        REQUIRE( input.call( input.findFunction( "setAll" ), 0 ) );
        CHECK_FALSE( input.call( input.findFunction( "fail" ), 1 ) );
        CHECK( fixture.effects( 0u ) == unset );
        CHECK( fixture.effects( 1u ) == unset );
    }

    SECTION( "Destruction" )
    {
        {
            Script input( g_setEveryEffect );
            REQUIRE( fixture._bindings.registerWith( input ) );
            REQUIRE( input.eval() );
            REQUIRE( input.call( input.findFunction( "setAll" ), 0 ) );
            CHECK_FALSE( fixture.effects( 0u ) == unset );
        }
        CHECK( fixture.effects( 0u ) == unset );
    }

    SECTION( "A reload" )
    {
        const std::filesystem::path directory = MakeFixtureDirectory( "view-effects" );
        SCOPE_EXIT
        {
            const FileError ret = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( ret );
        };
        const std::filesystem::path scriptPath = directory / "effects.luau";
        WriteTextFile( scriptPath, g_setEveryEffect );
        Script input( scriptPath.string() );
        REQUIRE( fixture._bindings.registerWith( input ) );
        REQUIRE( input.eval() );
        REQUIRE( input.call( input.findFunction( "setAll" ), 0 ) );

        // The old code keeps running after a rejected edit, and so do its values
        WriteTextFile( scriptPath, "function broken(" );
        NotifyModified( scriptPath );
        CHECK_FALSE( fixture.effects( 0u ) == unset );

        // Values set while a body runs would be dropped with the old ones, so the body cannot set any
        WriteTextFile( scriptPath, "assert(setPlayerNoise(0, 1) == false)" );
        NotifyModified( scriptPath );
        CHECK_EQUAL( input.generation(), 2u );
        CHECK( fixture.effects( 0u ) == unset );
    }

    SECTION( "The player leaves and another joins" )
    {
        Script input( g_setEveryEffect );
        REQUIRE( fixture._bindings.registerWith( input ) );
        REQUIRE( input.eval() );
        REQUIRE( input.call( input.findFunction( "setAll" ), 0 ) );
        fixture._players[0].resetAll();
        CHECK( fixture.effects( 0u ) == unset );
    }

    SECTION( "A new player keeps values that match those set for the previous one" )
    {
        ViewEffects sameNoise{};
        sameNoise._noise = 0.25f;
        {
            Script input( g_setEveryEffect );
            REQUIRE( fixture._bindings.registerWith( input ) );
            REQUIRE( input.eval() );
            REQUIRE( input.call( input.findFunction( "setAll" ), 1 ) );

            fixture._playerCount = 1u;
            fixture._players[1].resetAll();
            REQUIRE( input.call( input.findFunction( "trySetNoise" ), 1 ) );

            fixture._playerCount = 2u;
            fixture.effects( 1u ) = sameNoise;
        }
        CHECK( fixture.effects( 1u ) == sameNoise );
    }
}

TEST_CASE( "The last write of a player effect wins and ending a script keeps newer values of others", "[scripting][view-effects]" )
{
    PlayerEffectsFixture fixture{};
    Script input( g_setEveryEffect );
    REQUIRE( fixture._bindings.registerWith( input ) );
    REQUIRE( input.eval() );

    fixture.effects( 0u )._noise = 1.f;
    REQUIRE( input.call( input.findFunction( "setAll" ), 0 ) );
    CHECK( fixture.effects( 0u )._noise == 0.25f );

    fixture.effects( 0u )._vignette = 1.f;
    CHECK_FALSE( input.call( input.findFunction( "fail" ), 1 ) );
    ViewEffects expected{};
    expected._vignette       = 1.f;
    expected._vignetteColour = { 1.f, 0.f, 0.f };
    CHECK( fixture.effects( 0u ) == expected );
}

TEST_CASE( "A script gives its own depth of field the look of a lens", "[scripting][view-effects][bokeh]" )
{
    PlayerEffectsFixture fixture{};
    Script input( string{ g_setEveryEffect } + R"(
        function setBokeh(player, blades) assert(setPlayerBokeh(player, 0.75, 0.5, 0.25, blades)) end
        function refuseBokeh(player) assert(setPlayerBokeh(player, 0.75, 0.5, 0.25, 6) == false) end
    )" );
    REQUIRE( fixture._bindings.registerWith( input ) );
    REQUIRE( input.eval() );
    const Script::FunctionHandle setAll   = input.findFunction( "setAll" );
    const Script::FunctionHandle setBokeh = input.findFunction( "setBokeh" );

    // Depth of field that somebody else set is not the script's to change
    fixture.effects( 1u )._depthOfField = ViewDepthOfField{};
    CHECK( input.call( input.findFunction( "refuseBokeh" ), 1 ) );
    CHECK( *fixture.effects( 1u )._depthOfField == ViewDepthOfField{} );

    REQUIRE( input.call( setAll, 0 ) );
    ViewDepthOfField expected = *fixture.effects( 0u )._depthOfField;
    expected._blur = { ._highlights = 0.75f, ._rim = 0.5f, ._catEye = 0.25f, ._blades = 6u, ._type = DepthOfFieldBlurType::BOKEH };
    REQUIRE( input.call( setBokeh, 0, 6 ) );
    CHECK( *fixture.effects( 0u )._depthOfField == expected );

    REQUIRE( input.call( setBokeh, 0, 300 ) );
    CHECK( fixture.effects( 0u )._depthOfField->_blur._blades == DepthOfFieldBlur::MAX_BLADES );

    REQUIRE( input.call( setAll, 0 ) );
    CHECK( fixture.effects( 0u )._depthOfField->_blur == DepthOfFieldBlur{} );

    REQUIRE( input.call( setBokeh, 0, 6 ) );
    REQUIRE( input.call( input.findFunction( "clearOne" ), 0, 1 ) );
    CHECK_FALSE( fixture.effects( 0u )._depthOfField.has_value() );

    // A simulation reset or a new player takes the script's focus away, and a newer one belongs to its writer
    REQUIRE( input.call( setAll, 0 ) );
    fixture.effects( 0u ) = {};
    CHECK( input.call( input.findFunction( "refuseBokeh" ), 0 ) );
    CHECK( fixture.effects( 0u ) == ViewEffects{} );

    REQUIRE( input.call( setAll, 0 ) );
    fixture.effects( 0u )._depthOfField = ViewDepthOfField{ ._focalDepth = 3.f };
    CHECK( input.call( input.findFunction( "refuseBokeh" ), 0 ) );
    CHECK( *fixture.effects( 0u )._depthOfField == ViewDepthOfField{ ._focalDepth = 3.f } );
}

TEST_CASE( "Player effect calls refuse bad input, log it once and allocate nothing", "[scripting][view-effects]" )
{
    PlayerEffectsFixture fixture{};
    Script input( string{ g_setEveryEffect } + R"(
        local side = vector.create(1, 1, 0.01)
        local black = vector.zero
        function checkBadInput()
            for _, value in {0/0, math.huge, -math.huge} do
                assert(not pcall(setPlayerNoise, 0, value))
                assert(not pcall(setPlayerMotionBlur, 0, value))
                assert(not pcall(setPlayerUnderwater, 0, value))
                assert(not pcall(setPlayerVignette, 0, value, black))
                assert(not pcall(setPlayerFade, 0, 1, vector.create(0, 0, value)))
                assert(not pcall(setPlayerDepthOfField, 0, 1, value, side, side))
                assert(not pcall(setPlayerDepthOfField, 0, 1, 10, side, vector.create(1, value, 0)))
                assert(not pcall(setPlayerBokeh, 0, value, 0, 0, 0))
            end
            assert(not pcall(setPlayerVignette, 0, 1, vector.create(2, 0, 0)))
            for _, player in {-1, 4, 0.5} do
                assert(not pcall(setPlayerNoise, player, 1))
                assert(not pcall(clearPlayerEffects, player))
            end
            assert(not pcall(clearPlayerEffect, 0, "Bloom"))
            assert(not pcall(clearPlayerEffect, 0, ""))
            -- Not in the game
            assert(not pcall(clearPlayerEffect, 3, "Bloom"))
            assert(clearPlayerEffect(3, "Noise") == false)
            assert(setPlayerNoise(3, 1) == false)
            assert(clearPlayerEffects(3) == false)
        end
        function repeatBadInput() setPlayerNoise(0, 0/0) end
    )" );
    REQUIRE( fixture._bindings.registerWith( input ) );
    REQUIRE( input.eval() );
    CHECK_TRUE( input.call( input.findFunction( "checkBadInput" ) ) );
    CHECK( fixture.effects( 0u ) == ViewEffects{} );

    const Script::FunctionHandle repeatBadInput = input.findFunction( "repeatBadInput" );
    for ( U32 i = 0u; i < 50u; ++i )
    {
        CHECK_FALSE( input.call( repeatBadInput ) );
    }
    CHECK_EQUAL( input.errorCount(), 50u );
    CHECK_EQUAL( input.loggedErrorCount(), 1u );

    const Script::FunctionHandle setAll = input.findFunction( "setAll" );
    REQUIRE( input.call( setAll, 0 ) );
    const U64 allocationsBefore = input.allocationCount();
    for ( I32 i = 0; i < 100; ++i )
    {
        CHECK_TRUE( input.call( setAll, i % 2 ) );
    }
    CHECK_EQUAL( input.allocationCount(), allocationsBefore );
}

// Scene fades refuse calls made while the body runs, so a rejected hot reload cannot leave one behind
TEST_CASE( "Script reports whether its body is running", "[scripting]" )
{
    const ScriptTestScope scope{};
    Script input( "observe() function tick() observe() end" );
    Script broken( "observe() error('broken body')" );
    U32 observations = 0u;
    bool duringBody = false;
    bool duringCall = true;
    bool duringBrokenBody = false;
    CHECK_TRUE( input.registerFunction( "observe", [&input, &observations, &duringBody, &duringCall]()
    {
        (observations++ == 0u ? duringBody : duringCall) = input.runningBody();
    }) );
    CHECK_TRUE( broken.registerFunction( "observe", [&broken, &duringBrokenBody]() { duringBrokenBody = broken.runningBody(); } ) );

    CHECK_TRUE( input.eval() );
    CHECK_TRUE( input.call( input.findFunction( "tick" ) ) );
    CHECK_EQUAL( observations, 2u );
    CHECK_TRUE( duringBody );
    CHECK_FALSE( duringCall );
    CHECK_FALSE( input.runningBody() );

    CHECK_FALSE( broken.eval() );
    CHECK_TRUE( duringBrokenBody );
    CHECK_FALSE( broken.runningBody() );
}

TEST_CASE( "Scene script light colours are not checked without a live light", "[scripting]" )
{
    const ScriptTestScope scope{};

    // Without a scene graph no handle has a light. The out-of-range rejection for a live light
    // is covered by the LightEngine smoke self-check (bindingSelfCheck.luau).
    SceneScriptBindings bindings( nullptr );
    Script input( R"(
        function colour(handle, r, g, b) setLightColour(handle, vector.create(r, g, b)) end
        function notANumber(handle) setLightColour(handle, vector.create(0/0, 0, 0)) end
    )" );
    CHECK_TRUE( bindings.registerWith( input ) );
    CHECK_TRUE( input.eval() );

    const Script::FunctionHandle colour = input.findFunction( "colour" );
    const Script::FunctionHandle notANumber = input.findFunction( "notANumber" );
    for ( const I32 handle : { -1, 0, 7 } )
    {
        CHECK_TRUE( input.call( colour, handle, 0.0, 0.5, 1.0 ) );
        CHECK_TRUE( input.call( colour, handle, 2.0, 0.0, 0.0 ) );
        CHECK_TRUE( input.call( colour, handle, 0.0, -0.1, 0.0 ) );
        CHECK_TRUE( input.call( notANumber, handle ) );
    }
    CHECK_EQUAL( input.errorCount(), 0u );
}

TEST_CASE( "Script handles only run on the script that issued them", "[scripting]" )
{
    const ScriptTestScope scope{};

    D64 reported = 0.0;
    Script first( "function value() report(1) end" );
    Script second( "function value() report(2) end" );
    CHECK_TRUE( first.registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );
    CHECK_TRUE( second.registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );
    CHECK_TRUE( first.eval() );
    CHECK_TRUE( second.eval() );

    const Script::FunctionHandle firstValue = first.findFunction( "value" );
    const Script::FunctionHandle secondValue = second.findFunction( "value" );
    REQUIRE( firstValue.valid() );
    REQUIRE( secondValue.valid() );
    // Same generation and, as the first references in fresh VMs, the same registry reference, so
    // only the issuing script's GUID tells the handles apart
    REQUIRE( firstValue._generation == secondValue._generation );
    REQUIRE( firstValue._ref == secondValue._ref );

    CHECK_FALSE( second.call( firstValue ) );
    CHECK_COMPARE( reported, 0.0 );
    CHECK_TRUE( second.call( secondValue ) );
    CHECK_COMPARE( reported, 2.0 );
    CHECK_TRUE( first.call( firstValue ) );
    CHECK_COMPARE( reported, 1.0 );
}

TEST_CASE( "Script bound functions reject strings for numbers and numbers for strings", "[scripting]" )
{
    const ScriptTestScope scope{};

    D64 number = 0.0;
    string text;
    Script input( R"(
        function numberFromString() takeNumber("7") end
        function textFromNumber() takeText(7) end
        function numberFromNumber() takeNumber(7) end
        function textFromText() takeText("seven") end
    )" );
    CHECK_TRUE( input.registerFunction( "takeNumber", [&number]( const D64 v ) { number = v; } ) );
    CHECK_TRUE( input.registerFunction( "takeText", [&text]( const std::string_view v ) { text.assign( v.data(), v.size() ); } ) );
    CHECK_TRUE( input.eval() );

    CHECK_FALSE( input.call( input.findFunction( "numberFromString" ) ) );
    CHECK_FALSE( input.call( input.findFunction( "textFromNumber" ) ) );
    CHECK_EQUAL( input.errorCount(), 2u );
    CHECK_COMPARE( number, 0.0 );
    CHECK_TRUE( text.empty() );

    CHECK_TRUE( input.call( input.findFunction( "numberFromNumber" ) ) );
    CHECK_TRUE( input.call( input.findFunction( "textFromText" ) ) );
    CHECK_COMPARE( number, 7.0 );
    CHECK_TRUE( text == "seven" );
}

TEST_CASE( "Script cannot run its body again from inside one of its own calls", "[scripting]" )
{
    const ScriptTestScope scope{};

    bool nestedEval = true;
    D64 reported = 0.0;
    Script input( "function value() reenter() report(1) end" );
    CHECK_TRUE( input.registerFunction( "reenter", [&input, &nestedEval]() { nestedEval = input.eval(); } ) );
    CHECK_TRUE( input.registerFunction( "report", [&reported]( const D64 v ) { reported = v; } ) );
    CHECK_TRUE( input.eval() );

    const Script::FunctionHandle value = input.findFunction( "value" );
    const U32 generation = input.generation();
    CHECK_TRUE( input.call( value ) );
    CHECK_FALSE( nestedEval );
    CHECK_COMPARE( reported, 1.0 );
    CHECK_EQUAL( input.generation(), generation );
    CHECK_EQUAL( input.errorCount(), 1u );

    // The guard is released after the call, so the body can run again
    CHECK_TRUE( input.eval() );
}

TEST_CASE( "Script reload callbacks may register more callbacks", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directory = MakeFixtureDirectory( "nested-callbacks" );
    const std::filesystem::path scriptPath = directory / "nested.luau";
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };
    WriteTextFile( scriptPath, "function f() end" );

    Script input( scriptPath.string() );
    I32 outerCalls = 0;
    I32 innerCalls = 0;
    input.onReload( [&outerCalls, &innerCalls]( Script& script )
    {
        ++outerCalls;
        for ( U8 i = 0u; i < 16u; ++i )
        {
            script.onReload( [&innerCalls]( Script& ) { ++innerCalls; } );
        }
    });
    CHECK_TRUE( input.eval() );

    WriteTextFile( scriptPath, "function f() return 1 end" );
    NotifyModified( scriptPath );
    CHECK_EQUAL( outerCalls, 1 );
    CHECK_EQUAL( innerCalls, 0 );

    WriteTextFile( scriptPath, "function f() return 2 end" );
    NotifyModified( scriptPath );
    CHECK_EQUAL( outerCalls, 2 );
    CHECK_EQUAL( innerCalls, 16 );
}

TEST_CASE( "Script file paths accept any extension case and bare file names", "[scripting]" )
{
    const ScriptTestScope scope{};

    SECTION( "An upper-case extension loads the file and hot-reloads" )
    {
        const std::filesystem::path directory = MakeFixtureDirectory( "upper" );
        const std::filesystem::path scriptPath = directory / "Update.LUAU";
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };
        WriteTextFile( scriptPath, "return 1" );

        Script input( scriptPath.string() );
        I32 reloads = 0;
        input.onReload( [&reloads]( Script& ) { ++reloads; } );
        D64 result = 0.0;
        CHECK_TRUE( input.eval( result ) );
        CHECK_COMPARE( result, 1.0 );

        WriteTextFile( scriptPath, "return 2" );
        NotifyModified( scriptPath );
        CHECK_EQUAL( reloads, 1 );
    }

    SECTION( "A bare file name loads from the working directory" )
    {
        const std::string fileName = "divide-script-bare-" + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) + ".luau";
        const std::filesystem::path scriptPath = getWorkingDirectory().fileSystemPath() / fileName;
        SCOPE_EXIT
        {
            const FileError removeError = deleteFile( ResourcePath{ scriptPath } );
            DIVIDE_UNUSED( removeError );
        };
        WriteTextFile( scriptPath, "return 3" );

        Script input( fileName );
        D64 result = 0.0;
        CHECK_TRUE( input.eval( result ) );
        CHECK_COMPARE( result, 3.0 );
    }
}

TEST_CASE( "Script rejects integers a script number cannot hold exactly", "[scripting]" )
{
    const ScriptTestScope scope{};

    constexpr I64 exactLimit = I64{ 1 } << 53;
    Script input( "function take(v) end function give() return giveTooLarge() end" );
    CHECK_TRUE( input.setGlobal( "atLimit", exactLimit ) );
    CHECK_TRUE( input.setGlobal( "atNegativeLimit", -exactLimit ) );
    CHECK_FALSE( input.setGlobal( "aboveLimit", exactLimit + 1 ) );
    CHECK_FALSE( input.setGlobal( "belowNegativeLimit", -exactLimit - 1 ) );
    CHECK_FALSE( input.setGlobal( "unsignedAboveLimit", (U64{ 1u } << 53) + 1u ) );
    CHECK_TRUE( input.registerFunction( "giveTooLarge", []() { return (U64{ 1u } << 53) + 1u; } ) );
    CHECK_TRUE( input.eval() );

    const U64 errorsBefore = input.errorCount();
    CHECK_TRUE( input.call( input.findFunction( "take" ), exactLimit ) );
    CHECK_FALSE( input.call( input.findFunction( "take" ), exactLimit + 1 ) );
    CHECK_FALSE( input.call( input.findFunction( "give" ) ) );
    CHECK_EQUAL( input.errorCount(), errorsBefore + 2u );
}

TEST_CASE( "Script hot reload picks up writes made before its directory was watched", "[scripting]" )
{
    const ScriptTestScope scope{};

    const std::filesystem::path directory = MakeFixtureDirectory( "watchstart" );
    REQUIRE( pathExists( ResourcePath{ directory } ) );
    const std::filesystem::path changedPath = directory / "changed.luau";
    const std::filesystem::path unchangedPath = directory / "unchanged.luau";
    SCOPE_EXIT
    {
        const FileError removeError = removeDirectory( ResourcePath{ directory } );
        DIVIDE_UNUSED( removeError );
    };
    WriteTextFile( changedPath, "function value() return 1 end" );
    WriteTextFile( unchangedPath, "function value() return 1 end" );

    I32 changedReloads = 0;
    I32 unchangedReloads = 0;
    Script changed( changedPath.string() );
    Script unchanged( unchangedPath.string() );
    changed.onReload( [&changedReloads]( Script& ) { ++changedReloads; } );
    unchanged.onReload( [&unchangedReloads]( Script& ) { ++unchangedReloads; } );
    CHECK_TRUE( changed.eval() );
    CHECK_TRUE( unchanged.eval() );

    WriteTextFile( changedPath, "function value() return 2 end" );
    I64 changedWriteTime = 0;
    REQUIRE( pathLastWriteTime( ResourcePath{ changedPath }, changedWriteTime ) == FileError::NONE );
    REQUIRE( setPathLastWriteTime( ResourcePath{ changedPath }, changedWriteTime + 1 ) == FileError::NONE );

    // The first idle starts the directory watch; neither write raised a change event
    Script::idle();

    CHECK_EQUAL( changedReloads, 1 );
    CHECK_EQUAL( unchangedReloads, 0 );
}

TEST_CASE( "Scene scripts can read engine and project-override locale strings", "[scripting][localization]" )
{
    const ScriptTestScope scope{};
    const ResourcePath overrideDir{ MakeFixtureDirectory( "locale-override" ) };
    SCOPE_EXIT
    {
        Locale::ClearProjectOverridePath();
        DIVIDE_UNUSED( removeDirectory( overrideDir ) );
    };

    const std::string_view projectIni =
        "[GameScript]\n"
        "SCRIPT_TEST_KEY = Hello from project\n"
        "ERROR_UNKNOWN = Overridden by project\n";
    REQUIRE( writeFile( overrideDir, "enGB.ini", projectIni.data(), projectIni.size(), FileType::TEXT ) == FileError::NONE );
    REQUIRE( Locale::SetProjectOverridePath( overrideDir ) == ErrorCode::NO_ERR );

    SceneScriptBindings bindings( nullptr );
    Script input( R"(
        assert(getLocaleString("SCRIPT_TEST_KEY") == "Hello from project")
        assert(getLocaleString("ERROR_UNKNOWN") == "Overridden by project")
        assert(getLocaleString("NON_EXISTENT_SCRIPT_LOCALE_KEY") == nil)
        assert(getLocaleString("") == nil)
        assert(getLocaleString(string.rep("A", 4096)) == nil)
        return 1
    )" );
    REQUIRE( bindings.registerWith( input ) );
    D64 result = 0.0;
    CHECK_TRUE( input.eval( result ) );
    CHECK_COMPARE( result, 1.0 );
}

TEST_CASE( "An empty script VM stays within its memory budget", "[scripting]" )
{
    const ScriptTestScope scope{};

    Script empty( "return 1" );
    CHECK_TRUE( empty.eval() );
    CHECK_TRUE( empty.memoryBytes() <= Config::Scripting::EMPTY_VM_MEMORY_BUDGET_BYTES );
}

} //namespace Divide
