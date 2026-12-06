#include "UnitTests/unitTestCommon.h"

#include "Scripting/Headers/SceneScriptBindings.h"
#include "Scripting/Headers/Script.h"

namespace Divide
{

TEST_CASE("Simple Inline Script Test", "[scripting]")
{
    platformInitRunListener::PlatformInit();

    Script input("5.3 + 2.1");
    constexpr D64 result = 7.4;

    CHECK_COMPARE(input.eval<double>(), result);
}

TEST_CASE( "External Function Script Test", "[scripting]" )
{
#if defined(DIVIDE_UBSAN_REQUESTED)
    STUBBED("ToDo: Fix chaiscript function binding issues with UBSAN - Ionut");
#else
    platformInitRunListener::PlatformInit();

    Script input
    (R"(
        use("utility.chai");
        var my_fun = fun(x)
        {
            return x + 2;
        };

        return external_lambda(my_fun);
    )");

    I32 variable = 0;
    const auto testFunc = [&variable](const DELEGATE_STD<I32, I32>& t_func) {
        variable = t_func(variable);
        return true;
    };

    input.registerFunction(testFunc, "external_lambda");
    CHECK_TRUE(input.eval<bool>());
    CHECK_EQUAL(variable, 2);
#endif

}

TEST_CASE("Script bindings expose the math helpers", "[scripting]")
{
    platformInitRunListener::PlatformInit();

    // floor(2.7) + abs(-0.5) + fmod(5.5, 2.0) -> 2.0 + 0.5 + 1.5
    Script input("floor(2.7) + abs(-0.5) + fmod(5.5, 2.0)");

    CHECK_COMPARE(input.eval<D64>(), 4.0);
}

TEST_CASE("Scripts expose their functions to C++ via evalCode", "[scripting]")
{
#if defined(DIVIDE_UBSAN_REQUESTED)
    STUBBED("ToDo: Fix chaiscript function binding issues with UBSAN - Ionut");
#else
    platformInitRunListener::PlatformInit();

    Script input
    (R"(
        global doubled = fun(x)
        {
            return x * 2.0;
        };
    )");
    input.eval();

    const std::function<D64(D64)> doubled = input.evalCode<std::function<D64(D64)>>("doubled");
    CHECK_TRUE(doubled);
    CHECK_COMPARE(doubled(1.5), 3.0);
#endif
}

TEST_CASE("Globals added from C++ are visible to script functions called later", "[scripting]")
{
#if defined(DIVIDE_UBSAN_REQUESTED)
    STUBBED("ToDo: Fix chaiscript function binding issues with UBSAN - Ionut");
#else
    platformInitRunListener::PlatformInit();

    Script input
    (R"(
        global readGlobals = fun(offset)
        {
            return offset + constValue + mutableValue;
        };
    )");
    input.addGlobal(1.5, "constValue", true, false);
    input.addGlobal(2.0, "mutableValue", false, false);
    input.eval();

    const std::function<D64(D64)> readGlobals = input.evalCode<std::function<D64(D64)>>("readGlobals");
    CHECK_TRUE(readGlobals);
    CHECK_COMPARE(readGlobals(0.5), 4.0);
#endif
}

TEST_CASE("Scene script bindings register every call and ignore invalid handles", "[scripting]")
{
#if defined(DIVIDE_UBSAN_REQUESTED)
    STUBBED("ToDo: Fix chaiscript function binding issues with UBSAN - Ionut");
#else
    platformInitRunListener::PlatformInit();

    SceneScriptBindings bindings(nullptr);
    Script input
    (R"(
        global callInvalidHandles = fun()
        {
            var handle = findNode("NodeThatDoesNotExist");
            var position = getPosition(handle);
            setPosition(handle, 1.0, 2.0, 3.0);
            setRotation(handle, 10.0, 20.0, 30.0);
            setScale(handle, 2.0, 2.0, 2.0);
            setLightColour(handle, 1.0, 0.5, 0.25);
            setLightIntensity(handle, 2.0);
            setLightRange(handle, 10.0);
            setPosition(7, 1.0, 2.0, 3.0);
            return to_string(handle) + ":" + to_string(position.size());
        };
    )");
    const size_t functionsBefore = input.evalCode<size_t>("get_functions().size()");
    bindings.registerWith(input);
    const size_t functionsAfter = input.evalCode<size_t>("get_functions().size()");
    // Fails when registerWith gains a call that CallNames() does not list
    CHECK_EQUAL(functionsAfter - functionsBefore, SceneScriptBindings::CallNames().size());
    input.eval();

    for (const char* name : SceneScriptBindings::CallNames())
    {
        INFO(name);
        CHECK_TRUE(input.evalCode<bool>(std::string("type_name(") + name + ") == \"Function\""));
    }

    const std::function<std::string()> callInvalidHandles = input.evalCode<std::function<std::string()>>("callInvalidHandles");
    CHECK_TRUE(callInvalidHandles);
    CHECK_EQUAL(callInvalidHandles(), std::string("-1:3"));
#endif
}

TEST_CASE("Script eval logs content errors instead of throwing", "[scripting]")
{
    platformInitRunListener::PlatformInit();
    const platformInitRunListener::LocalizationScope localization{};

    Script emptyScript("");
    CHECK_NOTHROW(emptyScript.eval());
    CHECK_COMPARE(emptyScript.eval<D64>(), 0.0);

    Script badCast("\"not a number\"");
    CHECK_COMPARE(badCast.eval<D64>(), 0.0);

    Script badSyntax("var x = ;");
    CHECK_NOTHROW(badSyntax.eval());
    CHECK_COMPARE(badSyntax.eval<D64>(), 0.0);
}

TEST_CASE("Script eval logs values thrown by the script itself", "[scripting]")
{
    platformInitRunListener::PlatformInit();
    const platformInitRunListener::LocalizationScope localization{};

    Script throwsString("throw(\"bad tuning\")");
    CHECK_NOTHROW(throwsString.eval());
    CHECK_COMPARE(throwsString.eval<D64>(), 0.0);

    Script throwsNumber("throw(42)");
    CHECK_NOTHROW(throwsNumber.eval());
    CHECK_COMPARE(throwsNumber.eval<D64>(), 0.0);
}

TEST_CASE("Script eval logs exceptions thrown by bound functions", "[scripting]")
{
#if defined(DIVIDE_UBSAN_REQUESTED)
    STUBBED("ToDo: Fix chaiscript function binding issues with UBSAN - Ionut");
#else
    platformInitRunListener::PlatformInit();
    const platformInitRunListener::LocalizationScope localization{};

    Script input("throwing_function()");
    input.registerFunction([]() -> D64 { throw std::runtime_error("bound function failure"); }, "throwing_function");

    CHECK_NOTHROW(input.eval());
    CHECK_COMPARE(input.eval<D64>(), 0.0);
#endif
}

} //namespace Divide
