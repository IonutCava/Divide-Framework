#include "UnitTests/unitTestCommon.h"

#include "Scripting/Headers/Script.h"
#include "Platform/File/Headers/FileUpdateMonitor.h"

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
        CHECK_TRUE( input.registerFunction( "fail", []() { throw std::runtime_error( "bound failure" ); } ) );
        CHECK_TRUE( input.eval() );
        CHECK_FALSE( input.call( input.findFunction( "throws" ) ) );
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

    const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory = std::filesystem::temp_directory_path() / ("divide-script-fixture-" + std::to_string( suffix ));
    REQUIRE( std::filesystem::create_directories( directory ) );
    const std::string fileName = "reloadTest-" + std::to_string( suffix ) + ".luau";
    const std::filesystem::path scriptPath = directory / fileName;
    SCOPE_EXIT
    {
        std::error_code error;
        std::filesystem::remove_all( directory, error );
    };

    WriteTextFile( scriptPath, "function value() report(1) end" );

    Script input( scriptPath.string() );
    D64 reported = 0.0;
    I32 reloads = 0;
    CHECK_TRUE( input.registerFunction( "report", [&reported]( const D64 value ) { reported = value; } ) );
    input.onReload( [&reloads]( Script& ) { ++reloads; } );
    CHECK_TRUE( input.eval() );

    const Script::FunctionHandle first = input.findFunction( "value" );
    CHECK_TRUE( input.call( first ) );
    CHECK_COMPARE( reported, 1.0 );

    SECTION( "A valid edit reloads" )
    {
        WriteTextFile( scriptPath, "function value() report(2) end" );
        Script::onScriptModify( directory.string(), fileName, FileUpdateEvent::MODIFIED );
        Script::idle();

        CHECK_EQUAL( reloads, 1 );
        CHECK_FALSE( input.call( first ) );
        CHECK_TRUE( input.call( input.findFunction( "value" ) ) );
        CHECK_COMPARE( reported, 2.0 );
    }

    SECTION( "A broken edit keeps the previous version" )
    {
        WriteTextFile( scriptPath, "function value( report(3) end" );
        Script::onScriptModify( directory.string(), fileName, FileUpdateEvent::MODIFIED );
        Script::idle();

        CHECK_EQUAL( reloads, 0 );
        reported = 0.0;
        CHECK_TRUE( input.call( first ) );
        CHECK_COMPARE( reported, 1.0 );
    }
}

} //namespace Divide
