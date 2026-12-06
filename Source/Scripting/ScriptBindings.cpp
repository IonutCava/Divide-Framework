

#include "Headers/ScriptBindings.h"

namespace Divide {

    chaiscript::ModulePtr create_chaiscript_stl_extra()
    {
        auto module = std::make_shared<chaiscript::Module>();
        chaiscript::bootstrap::standard_library::list_type<std::list<chaiscript::Boxed_Value> >("List", *module);
        chaiscript::bootstrap::standard_library::vector_type<vector<U16> >("u16vector", *module);
        chaiscript::bootstrap::standard_library::vector_type<std::vector<D64> >("f64vector", *module);
        module->add(chaiscript::vector_conversion<vector<U16>>());
        return module;
    }

    chaiscript::ModulePtr create_chaiscript_stdlib() {
        return chaiscript::Std_Lib::library();
    }

    chaiscript::ModulePtr create_chaiscript_bindings() {
        auto module = std::make_shared<chaiscript::Module>();

        // The vendored ChaiScript ships without a math suite, so the common
        // animation helpers are registered here for every script.
        module->add(chaiscript::fun([](const D64 value) -> D64 { return std::sin(value); }), "sin");
        module->add(chaiscript::fun([](const D64 value) -> D64 { return std::cos(value); }), "cos");
        module->add(chaiscript::fun([](const D64 value) -> D64 { return std::tan(value); }), "tan");
        module->add(chaiscript::fun([](const D64 value) -> D64 { return std::fabs(value); }), "abs");
        module->add(chaiscript::fun([](const D64 value) -> D64 { return std::floor(value); }), "floor");
        module->add(chaiscript::fun([](const D64 value) -> D64 { return std::ceil(value); }), "ceil");
        module->add(chaiscript::fun([](const D64 value) -> D64 { return std::sqrt(value); }), "sqrt");
        module->add(chaiscript::fun([](const D64 lhs, const D64 rhs) -> D64 { return std::pow(lhs, rhs); }), "pow");
        module->add(chaiscript::fun([](const D64 lhs, const D64 rhs) -> D64 { return std::fmod(lhs, rhs); }), "fmod");
        module->add(chaiscript::fun([](const D64 lhs, const D64 rhs) -> D64 { return std::min(lhs, rhs); }), "min");
        module->add(chaiscript::fun([](const D64 lhs, const D64 rhs) -> D64 { return std::max(lhs, rhs); }), "max");
        module->add(chaiscript::fun([](const I32 lhs, const I32 rhs) -> I32 { return std::min(lhs, rhs); }), "min");
        module->add(chaiscript::fun([](const I32 lhs, const I32 rhs) -> I32 { return std::max(lhs, rhs); }), "max");

        return module;
    }
} //namespace Divide
