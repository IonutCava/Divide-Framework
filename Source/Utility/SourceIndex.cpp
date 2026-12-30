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
    std::condition_variable s_flushCV;
    hashMap<U64, Entry> s_entries;
    bool s_loaded = false;
    bool s_flushRunning = false;
    /// Monotonic generation of recorded entries; a successful flush stores the generation it wrote
    U64 s_entryGeneration = 0u;
    U64 s_flushedGeneration = 0u;
    std::atomic_uint64_t s_writeSerial{ 0u };

    [[nodiscard]] ResourcePath IndexFilePath()
    {
        return Paths::g_cacheLocation / Util::StringFormat( "SourceIndex_v{}.bin", Config::SourceIndex::VERSION );
    }

    // Editors, project managers and tests can write the index at the same time; each write uses its own temporary file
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
        ResourcePath resolved;
        std::filesystem::path path;
        // Prefer the resolved file so symlink-crossing ".." paths stay distinct. When resolution fails, keep the
        // caller's path without lexically collapsing ".." (that collapse can equate different files on Linux).
        if ( getCanonicalPath( file, resolved ) == FileError::NONE )
        {
            path = resolved.fileSystemPath();
        }
        else
        {
            path = file.fileSystemPath();
        }

        if ( !working.empty() && path.is_absolute() )
        {
            // The working directory can itself be a symlink or junction, so both sides must be resolved to compare them
            const std::filesystem::path relative = ResourcePath{ path }.getRelative( working ).fileSystemPath();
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

    [[nodiscard]] bool ReadIndexBytes( std::vector<char>& bytesOut )
    {
        bytesOut.clear();
        const ResourcePath indexPath = IndexFilePath();
        U64 size = 0u;
        if ( fileSize( indexPath, size ) != FileError::NONE || size == 0u || size > Config::SourceIndex::MAX_INDEX_FILE_BYTES )
        {
            return false;
        }

        bytesOut.resize( to_size( size ) );
        size_t sizeRead = bytesOut.size();
        const ResourcePath directory{ indexPath.fileSystemPath().parent_path().generic_string() };
        const string name{ indexPath.fileSystemPath().filename().string().c_str() };
        if ( readFile( directory, name, FileType::BINARY, reinterpret_cast<Byte*>( bytesOut.data() ), sizeRead ) != FileError::NONE ||
             sizeRead != bytesOut.size() )
        {
            bytesOut.clear();
            return false;
        }
        return true;
    }

    [[nodiscard]] bool ParseIndexBytes( const std::vector<char>& bytes, hashMap<U64, Entry>& loadedOut )
    {
        loadedOut.clear();
        size_t offset = 0u;
        U32 magic = 0u, count = 0u;
        if ( !Consume( bytes, offset, magic ) || magic != MAGIC || !Consume( bytes, offset, count ) )
        {
            return false;
        }

        for ( U32 i = 0u; i < count; ++i )
        {
            U16 pathLength = 0u;
            Entry entry;
            if ( !Consume( bytes, offset, pathLength ) || offset + pathLength > bytes.size() )
            {
                loadedOut.clear();
                return false;
            }
            entry._path.assign( bytes.data() + offset, pathLength );
            offset += pathLength;
            if ( !Consume( bytes, offset, entry._size ) || !Consume( bytes, offset, entry._modificationTime ) || !Consume( bytes, offset, entry._hash ) )
            {
                loadedOut.clear();
                return false;
            }
            const U64 key = _ID( entry._path.c_str() );
            loadedOut.emplace( key, MOV( entry ) );
        }
        return true;
    }

    void EnsureLoaded()
    {
        {
            LockGuard<Mutex> lock( s_indexLock );
            if ( s_loaded )
            {
                return;
            }
        }

        hashMap<U64, Entry> loaded;
        try
        {
            std::vector<char> bytes;
            if ( ReadIndexBytes( bytes ) && !ParseIndexBytes( bytes, loaded ) )
            {
                loaded.clear();
            }
        }
        catch ( ... )
        {
            // The index is only an accelerator: a snapshot that cannot be restored starts an empty one
            loaded.clear();
        }

        LockGuard<Mutex> lock( s_indexLock );
        if ( s_loaded )
        {
            return;
        }
        s_entries = MOV( loaded );
        s_loaded = true;
    }

    [[nodiscard]] bool WriteIndexSnapshot( const hashMap<U64, Entry>& entries )
    {
        std::vector<char> bytes;
        Append( bytes, MAGIC );
        Append( bytes, to_U32( entries.size() ) );
        for ( const auto& [key, entry] : entries )
        {
            Append( bytes, to_U16( entry._path.size() ) );
            bytes.insert( bytes.end(), entry._path.begin(), entry._path.end() );
            Append( bytes, entry._size );
            Append( bytes, entry._modificationTime );
            Append( bytes, entry._hash );
        }

        const ResourcePath indexPath = IndexFilePath();
        const U64 serial = s_writeSerial.fetch_add( 1u, std::memory_order_relaxed );
        const std::string tempName = std::string
        {
            Util::StringFormat( "{}.{:016x}.{:016x}.tmp",
                                indexPath.fileSystemPath().filename().string(),
                                ProcessToken(),
                                serial ).c_str()
        };
        const ResourcePath directory{ indexPath.fileSystemPath().parent_path().generic_string() };
        if ( createDirectory( directory ) != FileError::NONE )
        {
            return false;
        }

        if ( writeFile( directory, tempName, bytes.data(), bytes.size(), FileType::BINARY ) != FileError::NONE )
        {
            const FileError removeError = deleteFile( directory, tempName );
            if ( removeError != FileError::NONE && removeError != FileError::FILE_NOT_FOUND )
            {
                // Best-effort cleanup of a partial temporary; the previous index is untouched
            }
            return false;
        }

        const std::string finalName = indexPath.fileSystemPath().filename().string();
        if ( moveFile( directory, tempName, directory, finalName ) != FileError::NONE )
        {
            const FileError removeError = deleteFile( directory, tempName );
            if ( removeError != FileError::NONE && removeError != FileError::FILE_NOT_FOUND )
            {
                // Best-effort cleanup; leave the previous index in place
            }
            return false;
        }
        return true;
    }

    /// One writer at a time. Lookup lock is not held across disk I/O. Persistence is best-effort: a throw releases the slot.
    void RunFlush( const bool requireInterval )
    {
        hashMap<U64, Entry> snapshot;
        U64 flushGeneration = 0u;
        {
            std::unique_lock<Mutex> lock( s_indexLock );
            if ( requireInterval )
            {
                if ( s_flushRunning ||
                     s_entryGeneration == s_flushedGeneration ||
                     (s_entryGeneration - s_flushedGeneration) < Config::SourceIndex::FLUSH_INTERVAL )
                {
                    return;
                }
            }
            else
            {
                s_flushCV.wait( lock, []() noexcept
                {
                    return !s_flushRunning;
                } );
                if ( s_entryGeneration == s_flushedGeneration )
                {
                    return;
                }
            }

            s_flushRunning = true;
            try
            {
                snapshot = s_entries;
                flushGeneration = s_entryGeneration;
            }
            catch ( ... )
            {
                s_flushRunning = false;
                lock.unlock();
                s_flushCV.notify_all();
                return;
            }
        }

        bool wrote = false;
        try
        {
            wrote = WriteIndexSnapshot( snapshot );
        }
        catch ( ... )
        {
            wrote = false;
        }

        {
            LockGuard<Mutex> lock( s_indexLock );
            s_flushRunning = false;
            if ( wrote )
            {
                s_flushedGeneration = flushGeneration;
            }
        }
        s_flushCV.notify_all();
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
    // Sample, key and read the resolved target so a link retargeted mid-lookup cannot pair one file's bytes with another's metadata
    ResourcePath target;
    if ( getCanonicalPath( file, target ) != FileError::NONE )
    {
        target = file;
    }

    U64 size = 0u;
    I64 modificationTime = 0;
    if ( fileSize( target, size ) != FileError::NONE || pathLastWriteTimeMicroseconds( target, modificationTime ) != FileError::NONE )
    {
        return false;
    }

    const string indexPath = IndexKey( target );
    const U64 key = _ID( indexPath.c_str() );
    EnsureLoaded();
    {
        LockGuard<Mutex> lock( s_indexLock );
        const auto it = s_entries.find( key );
        if ( it != s_entries.end() && it->second._path == indexPath && it->second._size == size && it->second._modificationTime == modificationTime )
        {
            hashOut = it->second._hash;
            return true;
        }
    }

    vector<U8> localBytes;
    vector<U8>& bytes = bytesOut != nullptr ? *bytesOut : localBytes;
    bytes.resize( to_size( size ) );
    if ( size > 0u )
    {
        size_t sizeRead = bytes.size();
        std::filesystem::path parent = target.fileSystemPath().parent_path();
        if ( parent.empty() )
        {
            parent = ".";
        }
        const ResourcePath directory{ parent.generic_string() };
        const string name{ target.fileSystemPath().filename().string().c_str() };
        if ( readFile( directory, name, FileType::BINARY, reinterpret_cast<Byte*>( bytes.data() ), sizeRead ) != FileError::NONE ||
             sizeRead != bytes.size() )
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

    ResourcePath targetAfter;
    U64 sizeAfter = 0u;
    I64 modificationTimeAfter = 0;
    if ( getCanonicalPath( file, targetAfter ) != FileError::NONE )
    {
        targetAfter = file;
    }
    if ( !(targetAfter == target) ||
         fileSize( target, sizeAfter ) != FileError::NONE || sizeAfter != size ||
         pathLastWriteTimeMicroseconds( target, modificationTimeAfter ) != FileError::NONE || modificationTimeAfter != modificationTime )
    {
        return true;
    }

    {
        LockGuard<Mutex> lock( s_indexLock );
        s_entries[key] = Entry{ indexPath, size, modificationTime, hashOut };
        ++s_entryGeneration;
    }

    RunFlush( true );
    return true;
}

void Flush()
{
    RunFlush( false );
}

void Reset()
{
    std::unique_lock<Mutex> lock( s_indexLock );
    s_flushCV.wait( lock, []() noexcept
    {
        return !s_flushRunning;
    } );
    s_entries.clear();
    s_loaded = false;
    s_entryGeneration = 0u;
    s_flushedGeneration = 0u;
}

} //namespace Divide::SourceIndex
