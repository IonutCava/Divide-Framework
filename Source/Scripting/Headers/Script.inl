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

namespace Divide
{

namespace ScriptDetail
{
    template<typename T>
    concept ScriptNumber = (std::is_integral_v<T> && !std::is_same_v<T, bool>) || std::is_same_v<T, F32> || std::is_same_v<T, D64>;

    template<typename T>
    concept ScriptValue = ScriptNumber<T> || std::is_same_v<T, bool> || std::is_same_v<T, vec3<F32>>;

    template<typename T>
    concept ScriptArgument = ScriptValue<T> || std::is_same_v<T, std::string_view>;

    template<typename T>
    concept ScriptStringReturn = std::is_same_v<T, string> ||
                                 std::is_same_v<T, std::string> ||
                                 std::is_same_v<T, std::string_view> ||
                                 std::is_same_v<T, std::optional<string>>;

    template<typename T>
    struct CallableTraits : CallableTraits<decltype(&T::operator())>
    {
    };

    template<typename R, typename... A>
    struct CallableTraits<R( * )(A...)>
    {
        using Return = R;
        static constexpr size_t ARG_COUNT = sizeof...(A);
        template<size_t I>
        using Arg = std::decay_t<std::tuple_element_t<I, std::tuple<A...>>>;
    };

    template<typename R, typename... A>
    struct CallableTraits<R( * )(A...) noexcept> : CallableTraits<R( * )(A...)>
    {
    };

    template<typename C, typename R, typename... A>
    struct CallableTraits<R( C::* )(A...)> : CallableTraits<R( * )(A...)>
    {
    };

    template<typename C, typename R, typename... A>
    struct CallableTraits<R( C::* )(A...) const> : CallableTraits<R( * )(A...)>
    {
    };

    template<typename C, typename R, typename... A>
    struct CallableTraits<R( C::* )(A...) noexcept> : CallableTraits<R( * )(A...)>
    {
    };

    template<typename C, typename R, typename... A>
    struct CallableTraits<R( C::* )(A...) const noexcept> : CallableTraits<R( * )(A...)>
    {
    };

    // Script numbers are doubles, which hold every integer up to 2^53 in magnitude exactly
    template<typename T> requires ScriptValue<T>
    [[nodiscard]] constexpr bool ExactAsNumber( const T value ) noexcept
    {
        if constexpr ( std::is_integral_v<T> && !std::is_same_v<T, bool> && std::numeric_limits<T>::digits > std::numeric_limits<D64>::digits )
        {
            constexpr T limit = T{ 1 } << std::numeric_limits<D64>::digits;
            if constexpr ( std::is_signed_v<T> )
            {
                return value >= -limit && value <= limit;
            }
            else
            {
                return value <= limit;
            }
        }
        else
        {
            return true;
        }
    }

    template<typename T> requires ScriptValue<T>
    void Push( lua_State* state, const T value )
    {
        if constexpr ( std::is_same_v<T, bool> )
        {
            lua_pushboolean( state, value ? 1 : 0 );
        }
        else if constexpr ( std::is_same_v<T, vec3<F32>> )
        {
            lua_pushvector( state, value.x, value.y, value.z );
        }
        else if constexpr ( std::is_floating_point_v<T> )
        {
            lua_pushnumber( state, static_cast<D64>(value) );
        }
        else
        {
            lua_pushnumber( state, to_D64( value ) );
        }
    }

    // Script numbers are doubles. Out-of-range values and, for integral targets, fractions are rejected instead of converted.
    // The integral upper bound is exclusive: max() of a 64-bit type rounds up to 2^digits as a double.
    template<typename T> requires ScriptNumber<T>
    [[nodiscard]] bool NumberTo( const D64 value, T& out ) noexcept
    {
        if constexpr ( std::is_floating_point_v<T> )
        {
            if ( std::isfinite( value ) && std::abs( value ) > static_cast<D64>(std::numeric_limits<T>::max()) )
            {
                return false;
            }
            out = static_cast<T>(value);
            return true;
        }
        else
        {
            constexpr D64 lowest = static_cast<D64>(std::numeric_limits<T>::lowest());
            const D64 upperExclusive = std::ldexp( 1.0, std::numeric_limits<T>::digits );
            if ( !(value >= lowest && value < upperExclusive) || std::trunc( value ) != value )
            {
                return false;
            }
            out = static_cast<T>(value);
            return true;
        }
    }

    // Reads a bound function's argument; raises a Luau error on a type mismatch, so it must only run inside lua_pcall.
    template<typename T> requires ScriptArgument<T>
    [[nodiscard]] T Read( lua_State* state, const I32 index )
    {
        if constexpr ( std::is_same_v<T, bool> )
        {
            return luaL_checkboolean( state, index ) != 0;
        }
        else if constexpr ( std::is_same_v<T, vec3<F32>> )
        {
            const F32* v = luaL_checkvector( state, index );
            return vec3<F32>{ v[0], v[1], v[2] };
        }
        else if constexpr ( std::is_same_v<T, std::string_view> )
        {
            // luaL_checklstring would accept a number and convert it in place
            if ( lua_type( state, index ) != LUA_TSTRING )
            {
                luaL_typeerror( state, index, "string" );
            }
            size_t length = 0u;
            const char* text = lua_tolstring( state, index, &length );
            return std::string_view{ text, length };
        }
        else
        {
            // luaL_checknumber would accept a numeric string such as "7"
            if ( lua_type( state, index ) != LUA_TNUMBER )
            {
                luaL_typeerror( state, index, "number" );
            }
            T ret{};
            if ( !NumberTo( lua_tonumber( state, index ), ret ) )
            {
                luaL_error( state, "argument #%d is out of range for its type", index );
            }
            return ret;
        }
    }

    // Non-raising read for values returned to C++ outside a protected call.
    template<typename T> requires ScriptValue<T>
    [[nodiscard]] bool TryRead( lua_State* state, const I32 index, T& out ) noexcept
    {
        if constexpr ( std::is_same_v<T, bool> )
        {
            if ( !lua_isboolean( state, index ) )
            {
                return false;
            }
            out = lua_toboolean( state, index ) != 0;
            return true;
        }
        else if constexpr ( std::is_same_v<T, vec3<F32>> )
        {
            const F32* v = lua_tovector( state, index );
            if ( v == nullptr )
            {
                return false;
            }
            out = vec3<F32>{ v[0], v[1], v[2] };
            return true;
        }
        else
        {
            if ( lua_type( state, index ) != LUA_TNUMBER )
            {
                return false;
            }
            return NumberTo( lua_tonumber( state, index ), out );
        }
    }

    template<typename Callable, size_t... I>
    I32 Invoke( lua_State* state, Callable& callable, std::index_sequence<I...> )
    {
        using Traits = CallableTraits<Callable>;
        using Return = typename Traits::Return;

        if constexpr ( std::is_void_v<Return> )
        {
            callable( Read<typename Traits::template Arg<I>>( state, to_I32( I ) + 1 )... );
            return 0;
        }
        else if constexpr ( ScriptStringReturn<std::decay_t<Return>> )
        {
            const std::decay_t<Return> result = callable( Read<typename Traits::template Arg<I>>( state, to_I32( I ) + 1 )... );
            if constexpr ( std::is_same_v<std::decay_t<Return>, std::optional<string>> )
            {
                if ( result.has_value() )
                {
                    lua_pushlstring( state, result->data(), result->size() );
                }
                else
                {
                    lua_pushnil( state );
                }
            }
            else
            {
                lua_pushlstring( state, result.data(), result.size() );
            }
            return 1;
        }
        else
        {
            static_assert(ScriptValue<std::decay_t<Return>>, "Bound functions may only return numbers, bool, vec3<F32> or string");
            const std::decay_t<Return> result = callable( Read<typename Traits::template Arg<I>>( state, to_I32( I ) + 1 )... );
            if ( !ExactAsNumber( result ) )
            {
                luaL_error( state, "the returned integer is too large for a script number" );
            }
            Push( state, result );
            return 1;
        }
    }

    // Luau's protected calls catch only std::exception; anything else would unwind through the VM and corrupt the thread.
    template<typename Callable>
    int Trampoline( lua_State* state )
    {
        Callable& callable = *static_cast<Callable*>(lua_touserdata( state, lua_upvalueindex( 1 ) ));
        try
        {
            return Invoke( state, callable, std::make_index_sequence<CallableTraits<Callable>::ARG_COUNT>{} );
        }
        catch ( const std::exception& )
        {
            throw;
        }
        catch ( ... )
        {
            luaL_error( state, "a bound function threw a non-standard exception" );
        }
    }

    template<typename Callable>
    void Destroy( [[maybe_unused]] lua_State* state, void* userData )
    {
        static_cast<Callable*>(userData)->~Callable();
    }
} //namespace ScriptDetail

template<typename T>
bool Script::setGlobal( const char* name, T value )
{
    static_assert(ScriptDetail::ScriptValue<T>, "Script globals may only be numbers, bool or vec3<F32>");

    if ( !canModifyGlobals( name ) )
    {
        return false;
    }

    if ( !ScriptDetail::ExactAsNumber( value ) )
    {
        reportError( "a global integer is too large for a script number" );
        return false;
    }

    ScriptDetail::Push( _state, value );
    lua_setglobal( _state, name );
    return true;
}

template<typename Func>
bool Script::registerFunction( const char* name, Func&& function )
{
    using Callable = std::decay_t<Func>;
    static_assert(alignof(Callable) <= 8u, "Luau userdata is only 8-byte aligned");
    static_assert(std::is_nothrow_move_constructible_v<Callable>, "Bound callables must be nothrow move constructible");

    if ( !canModifyGlobals( name ) )
    {
        return false;
    }

    Callable callable( FWD( function ) );
    void* storage = lua_newuserdatadtor( _state, sizeof( Callable ), &ScriptDetail::Destroy<Callable> );
    new (storage) Callable( MOV( callable ) );
    lua_pushcclosure( _state, &ScriptDetail::Trampoline<Callable>, name, 1 );
    lua_setglobal( _state, name );
    return true;
}

template<typename T>
bool Script::eval( T& resultOut )
{
    static_assert(ScriptDetail::ScriptValue<T>, "Script results may only be numbers, bool or vec3<F32>");

    if ( !runBody( 1 ) )
    {
        return false;
    }

    const bool ret = ScriptDetail::TryRead( _thread, -1, resultOut );
    lua_pop( _thread, 1 );
    if ( !ret )
    {
        reportError( "script returned a value of the wrong type" );
    }
    return ret;
}

template<typename... Args>
bool Script::call( FunctionHandle handle, Args... args )
{
    static_assert((ScriptDetail::ScriptValue<Args> && ...), "Script calls take numbers, bool or vec3<F32>");
    static_assert(sizeof...(Args) < LUA_MINSTACK, "Too many script call arguments");

    if ( !isCallable( handle ) )
    {
        return false;
    }

    if ( !(ScriptDetail::ExactAsNumber( args ) && ...) )
    {
        reportError( "a call argument is an integer too large for a script number" );
        return false;
    }

    lua_getref( _thread, handle._ref );
    (ScriptDetail::Push( _thread, args ), ...);
    return finishCall( to_I32( sizeof...(Args) ) );
}

template<typename... Args>
bool Script::call( NamedFunction function, Args... args )
{
    return function._scriptGUID == getGUID() &&
           function._index < _followedFunctions.size() &&
           call( _followedFunctions[function._index]._handle, args... );
}

} //namespace Divide

#endif //DVD_SCRIPTING_SCRIPT_INL_
