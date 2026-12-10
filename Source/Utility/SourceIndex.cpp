// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/SourceIndex.h"

#include "Platform/File/Headers/FileManagement.h"
#include "Platform/File/Headers/ResourcePath.h"

namespace Divide::SourceIndex
{

namespace
{
    constexpr U32 MAGIC = 0x58445653u; // "SVDX"

    struct Entry
    {
        string _path;
        U64 _size{ 0u };
        I64 _modificationTime{ 0 };
        U64 _hash{ 0u };
    };

    Mutex s_indexLock;
    hashMap<U64, Entry> s_entries;
    bool s_loaded = false;
    U32 s_unsavedEntries = 0u;

    [[nodiscard]] ResourcePath IndexFilePath()
    {
        return Paths::g_cacheLocation / Util::StringFormat( "SourceIndex_v{}.bin", Config::SourceIndex::VERSION );
    }

    // Editors, project managers and tests can write the index at the same time; each writes its own temporary file
    [[nodiscard]] U64 ProcessToken()
    {
        static const U64 token = []()
        {
            const U64 time = to_U64( std::chrono::steady_clock::now().time_since_epoch().count() );
            const int local = 0;
            const U64 address = to_U64( reinterpret_cast<std::uintptr_t>( &local ) );
            return _ID( Util::StringFormat( "{}|{}|{}", time, address, std::hash<std::thread::id>{}( std::this_thread::get_id() ) ).c_str() );
        }();
        return token;
    }

    [[nodiscard]] string IndexKey( const ResourcePath& file )
    {
        const ResourcePath working = getWorkingDirectory();
        std::filesystem::path path = file.fileSystemPath().lexically_normal();
        if ( !working.empty() && path.is_absolute() )
        {
            const std::filesystem::path relative = path.lexically_relative( working.fileSystemPath() );
            if ( !relative.empty() && *relative.begin() != ".." )
            {
                path = relative;
            }
        }
        return string{ path.generic_string().c_str() };
    }

    template<typename T>
    void Append( std::vector<char>& out, const T value )
    {
        const char* bytes = reinterpret_cast<const char*>(&value);
        out.insert( out.end(), bytes, bytes + sizeof( T ) );
    }

    template<typename T>
    [[nodiscard]] bool Consume( const std::vector<char>& in, size_t& offset, T& value )
    {
        if ( offset + sizeof( T ) > in.size() )
        {
            return false;
        }
        std::memcpy( &value, in.data() + offset, sizeof( T ) );
        offset += sizeof( T );
        return true;
    }

    void LoadLocked()
    {
        if ( s_loaded )
        {
            return;
        }
        s_loaded = true;

        std::ifstream stream( IndexFilePath().fileSystemPath(), std::ios::binary | std::ios::ate );
        if ( !stream )
        {
            return;
        }

        const std::streamoff fileSize = stream.tellg();
        if ( fileSize <= 0 )
        {
            return;
        }
        std::vector<char> bytes( to_size( fileSize ) );
        stream.seekg( 0 );
        if ( bytes.empty() || !stream.read( bytes.data(), to_I64( bytes.size() ) ) )
        {
            return;
        }

        size_t offset = 0u;
        U32 magic = 0u, count = 0u;
        if ( !Consume( bytes, offset, magic ) || magic != MAGIC || !Consume( bytes, offset, count ) )
        {
            return;
        }

        hashMap<U64, Entry> loaded;
        for ( U32 i = 0u; i < count; ++i )
        {
            U16 pathLength = 0u;
            Entry entry;
            if ( !Consume( bytes, offset, pathLength ) || offset + pathLength > bytes.size() )
            {
                return;
            }
            entry._path.assign( bytes.data() + offset, pathLength );
            offset += pathLength;
            if ( !Consume( bytes, offset, entry._size ) || !Consume( bytes, offset, entry._modificationTime ) || !Consume( bytes, offset, entry._hash ) )
            {
                return;
            }
            const U64 key = _ID( entry._path.c_str() );
            loaded.emplace( key, MOV( entry ) );
        }
        s_entries = MOV( loaded );
    }

    void FlushLocked()
    {
        if ( s_unsavedEntries == 0u )
        {
            return;
        }

        std::vector<char> bytes;
        Append( bytes, MAGIC );
        Append( bytes, to_U32( s_entries.size() ) );
        for ( const auto& [key, entry] : s_entries )
        {
            Append( bytes, to_U16( entry._path.size() ) );
            bytes.insert( bytes.end(), entry._path.begin(), entry._path.end() );
            Append( bytes, entry._size );
            Append( bytes, entry._modificationTime );
            Append( bytes, entry._hash );
        }

        const ResourcePath indexPath = IndexFilePath();
        const std::string tempName = std::string{ Util::StringFormat( "{}.{:016x}.tmp", indexPath.fileSystemPath().filename().string(), ProcessToken() ).c_str() };
        const ResourcePath directory{ indexPath.fileSystemPath().parent_path().generic_string() };
        if ( createDirectory( directory ) != FileError::NONE )
        {
            return;
        }

        {
            std::ofstream stream( (directory / tempName).fileSystemPath(), std::ios::binary | std::ios::trunc );
            if ( !stream || !stream.write( bytes.data(), to_I64( bytes.size() ) ) )
            {
                return;
            }
        }

        const std::string finalName = indexPath.fileSystemPath().filename().string();
        if ( moveFile( directory, tempName, directory, finalName ) == FileError::NONE )
        {
            s_unsavedEntries = 0u;
        }
    }
}

U64 HashBytes( const U8* data, const size_t size, const U64 seed ) noexcept
{
    // splitmix64 finaliser: every input bit flips about half of the output bits
    constexpr auto mix = []( U64 x ) constexpr noexcept
    {
        x ^= x >> 30u;
        x *= 0xBF58476D1CE4E5B9ull;
        x ^= x >> 27u;
        x *= 0x94D049BB133111EBull;
        x ^= x >> 31u;
        return x;
    };

    U64 hash = mix( seed );
    size_t offset = 0u;
    for ( ; offset + sizeof( U64 ) <= size; offset += sizeof( U64 ) )
    {
        U64 word = 0u;
        std::memcpy( &word, data + offset, sizeof( U64 ) );
        hash = (std::rotl( hash, 27 ) ^ mix( word )) * 0x9E3779B97F4A7C15ull + 0x52DCE729ull;
    }

    U64 tail = 0u;
    for ( U32 shift = 0u; offset < size; ++offset, shift += 8u )
    {
        tail |= to_U64( data[offset] ) << shift;
    }
    hash = (std::rotl( hash, 27 ) ^ mix( tail ^ (to_U64( size ) << 56u) )) * 0x9E3779B97F4A7C15ull + 0x52DCE729ull;
    return mix( hash ^ size );
}

bool ContentHash( const ResourcePath& file, U64& hashOut, vector<U8>* bytesOut )
{
    U64 size = 0u;
    I64 modificationTime = 0;
    if ( fileSize( file, size ) != FileError::NONE || pathLastWriteTimeMicroseconds( file, modificationTime ) != FileError::NONE )
    {
        return false;
    }

    const string indexPath = IndexKey( file );
    const U64 key = _ID( indexPath.c_str() );
    const auto findEntry = [&]()
    {
        LockGuard<Mutex> lock( s_indexLock );
        LoadLocked();
        const auto it = s_entries.find( key );
        if ( it != s_entries.end() && it->second._path == indexPath && it->second._size == size && it->second._modificationTime == modificationTime )
        {
            hashOut = it->second._hash;
            return true;
        }
        return false;
    };

    if ( findEntry() )
    {
        return true;
    }

    vector<U8> localBytes;
    vector<U8>& bytes = bytesOut != nullptr ? *bytesOut : localBytes;
    {
        std::ifstream stream( file.fileSystemPath(), std::ios::binary );
        if ( !stream )
        {
            return false;
        }
        bytes.resize( to_size( size ) );
        if ( size > 0u && !stream.read( reinterpret_cast<char*>( bytes.data() ), to_I64( size ) ) )
        {
            bytes.clear();
            return false;
        }
    }

    hashOut = HashBytes( bytes.data(), bytes.size() );

    constexpr I64 MICROSECONDS_PER_SECOND = 1'000'000;
    if ( fileSystemTimeNow() - modificationTime / MICROSECONDS_PER_SECOND <= Config::SourceIndex::RACY_WINDOW_SECONDS )
    {
        return true;
    }

    LockGuard<Mutex> lock( s_indexLock );
    s_entries[key] = Entry{ indexPath, size, modificationTime, hashOut };
    if ( ++s_unsavedEntries >= Config::SourceIndex::FLUSH_INTERVAL )
    {
        FlushLocked();
    }
    return true;
}

void Flush()
{
    LockGuard<Mutex> lock( s_indexLock );
    FlushLocked();
}

void Reset()
{
    LockGuard<Mutex> lock( s_indexLock );
    s_entries.clear();
    s_loaded = false;
    s_unsavedEntries = 0u;
}

} //namespace Divide::SourceIndex
