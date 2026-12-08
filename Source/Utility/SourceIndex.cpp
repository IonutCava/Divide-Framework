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
    // Concurrent callers asking for the same unknown file hash it once: the later ones find the entry after waiting
    Mutex s_hashLock;
    hashMap<U64, Entry> s_entries;
    bool s_loaded = false;
    U32 s_unsavedEntries = 0u;

    [[nodiscard]] ResourcePath IndexFilePath()
    {
        return Paths::g_cacheLocation / Util::StringFormat( "SourceIndex_v{}.bin", Config::SourceIndex::VERSION );
    }

    [[nodiscard]] string IndexKey( const ResourcePath& file )
    {
        std::error_code error;
        const std::filesystem::path working = std::filesystem::current_path( error );
        std::filesystem::path path = file.fileSystemPath().lexically_normal();
        if ( !error && path.is_absolute() )
        {
            const std::filesystem::path relative = path.lexically_relative( working );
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

        std::vector<char> bytes( to_size( stream.tellg() ) );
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
        const std::string tempName = indexPath.fileSystemPath().filename().string() + ".tmp";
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
    U64 hash = seed;
    size_t offset = 0u;
    for ( ; offset + sizeof( U64 ) <= size; offset += sizeof( U64 ) )
    {
        U64 word = 0u;
        std::memcpy( &word, data + offset, sizeof( U64 ) );
        hash = (hash ^ word) * prime_64_const;
    }
    for ( ; offset < size; ++offset )
    {
        hash = (hash ^ data[offset]) * prime_64_const;
    }
    hash = (hash ^ size) * prime_64_const;
    hash ^= hash >> 32u;
    return hash;
}

bool ContentHash( const ResourcePath& file, U64& hashOut, vector<U8>* bytesOut )
{
    std::error_code error;
    const std::filesystem::path& path = file.fileSystemPath();
    const U64 size = std::filesystem::file_size( path, error );
    if ( error )
    {
        return false;
    }
    const I64 modificationTime = std::filesystem::last_write_time( path, error ).time_since_epoch().count();
    if ( error )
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
        if ( it != s_entries.end() && it->second._size == size && it->second._modificationTime == modificationTime )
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

    LockGuard<Mutex> hashLock( s_hashLock );
    if ( findEntry() )
    {
        return true;
    }

    vector<U8> localBytes;
    vector<U8>& bytes = bytesOut != nullptr ? *bytesOut : localBytes;
    {
        std::ifstream stream( path, std::ios::binary );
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
