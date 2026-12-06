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

#ifndef DVD_SCRIPTING_SCRIPT_INL_
#define DVD_SCRIPTING_SCRIPT_INL_

namespace Divide {

template<typename T>
void Script::addGlobal(const T& var, const std::string& name, const bool asConst, const bool overwrite) {
    if (overwrite) {
        _script->set_global(chaiscript::var(var), name); // verwrites existing object
    } else {
        // Global scope, so functions defined by the script can see the value when called later
        if (asConst) {
            _script->add_global_const(chaiscript::const_var(var), name); // copied in and made const
        } else {
            _script->add_global(chaiscript::var(var), name); // copied in
        }
    }
}

template <typename T>
void Script::registerType(const std::string& typeName) {
    _script->add(chaiscript::user_type<T>(), typeName);
}

template <typename Func >
void Script::registerFunction(const Func& function, const std::string& functionName) {
    _script->add(chaiscript::fun(function), functionName);
}

template<typename T>
T Script::eval() {
    DIVIDE_ASSERT(!_scriptSource.empty());
    try {
        return _script->eval<T>(_scriptSource);
    } catch (const chaiscript::exception::eval_error &e) {
        caughtException(e.pretty_print().c_str(), true);
    }

    return {};
}

template<>
inline void Script::eval() {
    DIVIDE_ASSERT(!_scriptSource.empty());
    try {
        _script->eval(_scriptSource);
    } catch (const chaiscript::exception::eval_error &e) {
        caughtException(e.pretty_print().c_str(), true);
    }
}

template<typename T>
T Script::evalCode(const std::string& code) {
    DIVIDE_ASSERT(!code.empty());
    try {
        return _script->eval<T>(code);
    } catch (const chaiscript::exception::eval_error &e) {
        caughtException(e.pretty_print().c_str(), true);
    } catch (const std::exception &e) {
        // bad_boxed_cast and friends. Content-driven code paths log and
        // return an empty value instead of crashing the application.
        caughtException(e.what(), true);
    }

    return {};
}

template<>
inline void Script::evalCode(const std::string& code) {
    DIVIDE_ASSERT(!code.empty());
    try {
        _script->eval(code);
    } catch (const chaiscript::exception::eval_error &e) {
        caughtException(e.pretty_print().c_str(), true);
    }
}

} //namespace Divide

#endif //DVD_SCRIPTING_SCRIPT_INL_
