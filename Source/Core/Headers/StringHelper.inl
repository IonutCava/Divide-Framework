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
#ifndef DVD_CORE_STRING_HELPER_INL_
#define DVD_CORE_STRING_HELPER_INL_

#include "Platform/File/Headers/ResourcePath.h"

namespace Divide
{
    namespace Util
    {
        template<typename T_vec, typename T_str> requires is_vector<T_vec, T_str> && is_string<T_str>
        void Split( const char* input, const char delimiter, T_vec& elems )
        {
            DIVIDE_ASSERT( input != nullptr );

            if ( input[0] != '\0' )
            {
                const std::less<const char*> less;
                for ( const T_str& element : elems )
                {
                    const char* begin = element.c_str();
                    if ( !less( input, begin ) && less( input, begin + element.size() ) )
                    {
                        const T_str snapshot( input );
                        Split<T_vec, T_str>( snapshot.c_str(), delimiter, elems );
                        return;
                    }
                }
                // Count the pieces, then write each one into the string that slot already holds.
                // Building a temporary string per piece allocates on every split.
                size_t parts = 1u;
                for ( const char* cursor = input; *cursor != '\0'; ++cursor )
                {
                    if ( *cursor == delimiter )
                    {
                        ++parts;
                    }
                }
                elems.resize( parts );

                size_t idx = 0u;
                const char* start = input;
                for ( const char* cursor = input; ; ++cursor )
                {
                    if ( *cursor == delimiter || *cursor == '\0' )
                    {
                        elems[idx++].assign( start, to_size( cursor - start ) );
                        if ( *cursor == '\0' )
                        {
                            break;
                        }
                        start = cursor + 1;
                    }
                }
            }
            else
            {
                elems.clear();
            }
        }

        template<typename T_vec, typename T_str> requires is_vector<T_vec, T_str> && is_string<T_str>
        T_vec Split( const char* input, const char delimiter )
        {
            T_vec elems;
            Split<T_vec, T_str>( input, delimiter, elems );
            return elems;
        }

        template<typename T_str> requires is_string<T_str>
        bool IsNumber( const T_str& s )
        {
            return IsNumber( s.c_str() );
        }

        template<typename T_str> requires valid_replace_string<T_str>
        void GetPermutations( std::string_view subject, vector<T_str>& permutationContainer )
        {
            permutationContainer.clear();
            T_str tempCpy( subject );
            std::sort( std::begin( tempCpy ), std::end( tempCpy ) );
            do
            {
                permutationContainer.push_back( tempCpy );
            }
            while ( std::next_permutation( std::begin( tempCpy ), std::end( tempCpy ) ) );
        }

        template<typename T_str> requires valid_replace_string<T_str>
        bool ReplaceStringInPlace( T_str& subject, const std::span<const std::string_view> search, std::string_view replace, bool recursive )
        {
            bool ret = true;
            bool changed = true;
            while ( changed )
            {
                changed = false;
                for ( const std::string_view s : search )
                {
                    changed = ReplaceStringInPlace( subject, s, replace, recursive );
                    ret = changed || ret;

                }
            }

            return ret;
        }

        template<typename T_str> requires valid_replace_string<T_str>
        T_str ReplaceString( std::string_view subject, const std::span<const std::string_view> search, std::string_view replace, bool recursive )
        {
            T_str ret{ subject };
            bool changed = true;
            while ( changed )
            {
                changed = false;
                for ( const std::string_view s : search )
                {
                    changed = ReplaceStringInPlace( ret, s, replace, recursive ) || changed;
                }
            }

            return ret;
        }

        template<typename T_str> requires valid_replace_string<T_str>
        bool ReplaceStringInPlace( T_str& subject,
                                   const std::string_view search,
                                   const std::string_view replace,
                                   const bool recursive )
        {
            bool ret = false;
            bool changed = true;
            while ( changed )
            {
                changed = false;

                size_t pos = 0;
                while ( (pos = subject.find( search.data(), pos )) != T_str::npos )
                {
                    subject.replace( pos, search.length(), replace.data() );
                    pos += replace.length();
                    changed = true;
                    ret = true;
                }

                if ( !recursive )
                {
                    break;
                }
            }

            return ret;
        }

        template<>
        inline bool ReplaceStringInPlace( ResourcePath& subject,
                                          const std::string_view search,
                                          const std::string_view replace,
                                          const bool recursive )
        {
            string temp = subject.string();
            const bool ret = ReplaceStringInPlace( temp, search, replace, recursive );
            subject = ResourcePath{ temp };
            return ret;
        }

        template<typename T_str> requires valid_replace_string<T_str>
        T_str ReplaceString( std::string_view subject,
                             std::string_view search,
                             std::string_view replace,
                             bool recursive )
        {
            T_str ret{ subject };
            ReplaceStringInPlace( ret, search, replace, recursive );
            return ret;
        }

        inline string MakeXMLSafe( const std::string_view subject )
        {
            constexpr std::string_view InvalidXMLStrings[12] =
            {
                " ", "[", "]", "...", "..", ".", "/", "'\'", "<", ">", "(", ")"
            };

            string ret = ReplaceString( subject, InvalidXMLStrings, "__" );
            if ( !ret.empty() && ret.front() >= '0' && ret.front() <= '9' )
            {
                ret.insert( ret.begin(), '_' );
            }
            return ret;
        }

        FORCE_INLINE ResourcePath MakeXMLSafe( const ResourcePath& subject )
        {
            return ResourcePath{ MakeXMLSafe( subject.string() ) };
        }

        inline string MakeFileNameSafe( const std::string_view subject )
        {
            constexpr std::string_view InvalidFileNameStrings[] =
            {
                " ", "[", "]", "...", "..", ".", "/", "\\", "<", ">", ":", "\"", "|", "?", "*",
                "''" // Only because existing files have it replaced
            };

            return ReplaceString( subject, InvalidFileNameStrings, "__" );
        }

        inline bool BeginsWith( const std::string_view input, const std::string_view compare, bool ignoreWhitespace )
        {
            if ( ignoreWhitespace ) [[likely]]
            {
                const auto itBegin = input.find_first_not_of( " \t\n\r\f\v" );
                if ( itBegin != std::string_view::npos )
                {
                    return input.substr( itBegin ).starts_with( compare );
                }
            }

            return input.starts_with( compare );
        }


        template<typename T_str>  requires is_string<T_str>
        T_str GetTrailingCharacters( const T_str& input, size_t count )
        {
            const size_t inputLength = input.length();
            count = std::min( inputLength, count );
            DIVIDE_ASSERT( count > 0 );
            return input.substr( inputLength - count, inputLength ).data();
        }

        template<typename T_str>  requires is_string<T_str>
        T_str GetStartingCharacters( const T_str& input, size_t count )
        {
            const size_t inputLength = input.length();
            count = std::min( inputLength, count );
            DIVIDE_ASSERT( count > 0 );
            return input.substr( 0, inputLength - count );
        }

        inline bool CompareIgnoreCase( const char* a, const char* b ) noexcept
        {
            if (a == nullptr || b == nullptr)
            {
                return false;
            }

            return strcasecmp( a, b ) == 0;
        }

        inline bool CompareIgnoreCase( const std::string_view a, const std::string_view b ) noexcept
        {
            if (a.size() != b.size())
            {
                return false;
            }

            for ( size_t i = 0; i < a.size(); ++i )
            {
                if ( tolower( static_cast<unsigned char>( a[i] ) ) != tolower( static_cast<unsigned char>( b[i] ) ) )
                {
                    return false;
                }
            }

            return true;
        }

        template<typename T_str> requires is_string<T_str>
        U32 LineCount( const T_str& str )
        {
            return to_U32( std::count( std::cbegin( str ), std::cend( str ), '\n' ) ) + 1;
        }

        /// std::isspace only takes unsigned char values, and its answer for other letters depends on the locale
        template<typename T_char>
        [[nodiscard]] constexpr bool IsSpace( const T_char c ) noexcept
        {
            return c == ' ' || ( c >= '\t' && c <= '\r' );
        }

        /// http://stackoverflow.com/questions/216823/whats-the-best-way-to-trim-stdstring
        template<typename T_str> requires is_string<T_str>
        T_str Ltrim( const T_str& s )
        {
            T_str temp( s );
            return Ltrim( temp );
        }

        template<typename T_str> requires is_string<T_str>
        T_str& Ltrim( T_str& s )
        {
            s.erase( s.begin(), std::find_if( s.begin(), s.end(), []( const T_str::value_type c ) noexcept
                                              {
                                                  return !IsSpace( c );
                                              } ) );
            return s;
        }

        template<typename T_str> requires is_string<T_str>
        T_str Rtrim( const T_str& s )
        {
            T_str temp( s );
            return Rtrim( temp );
        }

        template<typename T_str> requires is_string<T_str>
        T_str& Rtrim( T_str& s )
        {
            s.erase( std::find_if( s.rbegin(), s.rend(), []( const T_str::value_type c ) noexcept
                                   {
                                       return !IsSpace( c );
                                   } ).base(), s.end() );
            return s;
        }

        template<typename T_str> requires is_string<T_str>
        T_str& Trim( T_str& s )
        {
            return Ltrim( Rtrim( s ) );
        }

        template<typename T_str> requires is_string<T_str>
        T_str Trim( const T_str& s )
        {
            T_str temp( s );
            return Trim( temp );
        }
        
        template<typename T_str> requires is_string<T_str>
        bool GetLine( istringstream& input, T_str& line, const char delimiter )
        {
            if (std::getline(input, line, delimiter))
            {
                std::erase(line, '\r');
                std::erase(line, '\n');
                return true;
            }

            return false;
        }

        namespace detail
        {
            extern dvd_allocator<char> s_allocator;

            using custom_memory_buffer = fmt::basic_memory_buffer<char, fmt::inline_buffer_size, dvd_allocator<char>>;

            inline custom_memory_buffer vformat( fmt::string_view format_str, fmt::format_args args )
            {
                custom_memory_buffer buf( s_allocator );
                try
                {
                    fmt::vformat_to( std::back_inserter( buf ), format_str, args );
                }
                catch ( const fmt::format_error& )
                {
                    buf.clear();
                    buf.append( format_str.data(), format_str.data() + format_str.size() );
                }
                return buf;
            }

        } //namespace detail

        template <typename Str, typename... Args> requires (!concept_const_char<Str>)
        inline Str StringFormat( const std::string_view fmt, Args&& ...args )
        {
            const detail::custom_memory_buffer buffer = detail::vformat( fmt, fmt::make_format_args( args... ) );
            return Str( buffer.data(), buffer.size(), detail::s_allocator );
        }

        template <typename Str, typename... Args> requires (!concept_const_char<Str>)
        inline void StringFormatTo( Str& output, const std::string_view fmt, Args&& ...args )
        {
            const detail::custom_memory_buffer buffer = detail::vformat( fmt, fmt::make_format_args( args... ) );
            output.assign(buffer.data(), buffer.size());
        }

        template<typename T>
        FORCE_INLINE string to_string( T value ) { return Util::StringFormat("{}", value ); }

    } //namespace Util
} //namespace Divide

#endif //DVD_CORE_STRING_HELPER_INL_
