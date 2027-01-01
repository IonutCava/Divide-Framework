// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/FileManagement.h"

#include <SDL3/SDL_stdinc.h>

#include <cstdio>
#if defined(IS_WINDOWS_BUILD)
#include <io.h>
#endif //IS_WINDOWS_BUILD

namespace Divide {

namespace
{
    constexpr U8 s_maxIORetries = 3u;

    [[nodiscard]] FileSystemEntryType ToEntryType(const std::filesystem::file_status status) noexcept
    {
        switch (status.type())
        {
            case std::filesystem::file_type::not_found:
            case std::filesystem::file_type::none: return FileSystemEntryType::NONE;
            case std::filesystem::file_type::regular: return FileSystemEntryType::FILE;
            case std::filesystem::file_type::directory: return FileSystemEntryType::DIRECTORY;
            case std::filesystem::file_type::unknown: return FileSystemEntryType::UNKNOWN;
            default: return FileSystemEntryType::OTHER;
        }
    }

    template<typename Duration>
    [[nodiscard]] FileError LastWriteTime(const ResourcePath& path, I64& timeOut)
    {
        std::error_code ec;
        const auto timeStamp = std::filesystem::last_write_time(path.fileSystemPath(), ec).time_since_epoch();
        if (ec)
        {
            return ec == std::errc::no_such_file_or_directory ? FileError::FILE_NOT_FOUND : FileError::FILE_READ_ERROR;
        }

        timeOut = to_I64(std::chrono::duration_cast<Duration>(timeStamp).count());
        return FileError::NONE;
    }

    [[nodiscard]] bool HasExtensionNoDot(const std::filesystem::path& path, const char* extensionNoDot)
    {
        const std::u8string extension = path.extension().u8string();
        const std::string_view extensionText{ reinterpret_cast<const char*>(extension.data()), extension.size() };
        return Util::CompareIgnoreCase(extensionText.empty() ? extensionText : extensionText.substr(1), std::string_view{ extensionNoDot });
    }

    /// Opens a file for writing only when nothing at all exists at the path, checked and created in one step. std::ios::noreplace
    /// is not enough on Windows: it writes through a link whose target is missing.
    [[nodiscard]] std::FILE* OpenNewFile(const std::filesystem::path& path)
    {
#if defined(IS_WINDOWS_BUILD)
        // FILE_FLAG_OPEN_REPARSE_POINT makes a link count as the existing entry it is, instead of following it
        const HANDLE handle = CreateFileW(path.c_str(),                                         //lpFileName
                                          GENERIC_WRITE,                                        //dwDesiredAccess
                                          FILE_SHARE_READ,                                      //dwShareMode
                                          nullptr,                                              //lpSecurityAttributes
                                          CREATE_NEW,                                           //dwCreationDisposition
                                          FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, //dwFlagsAndAttributes
                                          nullptr);                                             //hTemplateFile
        if (handle == INVALID_HANDLE_VALUE)
        {
            return nullptr;
        }

        // Each step takes over the one before it. A failed one must not leave the empty file behind.
        const int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(handle), 0);
        std::FILE* file = descriptor != -1 ? _fdopen(descriptor, "wb") : nullptr;
        if (file == nullptr)
        {
            if (descriptor != -1)
            {
                _close(descriptor);
            }
            else
            {
                CloseHandle(handle);
            }
            DeleteFileW(path.c_str());
        }
        return file;
#else //IS_WINDOWS_BUILD
        // "x" refuses links as well
        return std::fopen(path.c_str(), "wbx");
#endif //IS_WINDOWS_BUILD
    }
}

ResourcePath getWorkingDirectory()
{
    std::error_code ec;
    const std::filesystem::path path = std::filesystem::current_path(ec);
    return ec ? ResourcePath{} : ResourcePath{ path.lexically_normal() };
}

namespace
{
    [[nodiscard]] FileError OpenInputFile( const ResourcePath& path, const FileType fileType, std::ifstream& streamOut )
    {
        if ( !fileExists( path ) )
        {
            return FileError::FILE_NOT_FOUND;
        }
        const auto mode = fileType == FileType::BINARY ? std::ios::in | std::ios::binary : std::ios::in;
        streamOut = std::ifstream( path.fileSystemPath(), mode );
        return streamOut.fail() ? FileError::FILE_READ_ERROR : FileError::NONE;
    }
}

FileError readFile( const ResourcePath& filePath, const std::string_view fileName, const FileType fileType, std::ifstream& streamOut )
{
    if ( filePath.empty() || fileName.empty() )
    {
        return FileError::FILE_NOT_FOUND;
    }
    return OpenInputFile( filePath / fileName, fileType, streamOut );
}

FileError readFile(const ResourcePath& filePath, std::string_view fileName, FileType fileType, string& contentOut)
{
    std::ifstream streamIn;
    const FileError ret = readFile(filePath, fileName, fileType, streamIn);
    if ( ret != FileError::NONE)
    {
       return ret;
    }

    std::stringstream buffer;
    buffer << streamIn.rdbuf();
    contentOut = buffer.str();

    return contentOut.empty() ? FileError::FILE_EMPTY : FileError::NONE;
}

FileError readFile( const ResourcePath& filePath, const std::string_view fileName, const FileType fileType, std::string& contentOut )
{
    if ( filePath.empty() || fileName.empty() )
    {
        return FileError::FILE_NOT_FOUND;
    }
    return readFile( filePath / fileName, fileType, contentOut );
}

FileError readFile( const ResourcePath& path, const FileType fileType, std::string& contentOut )
{
    std::ifstream streamIn;
    const FileError ret = OpenInputFile( path, fileType, streamIn );
    if ( ret != FileError::NONE )
    {
        return ret;
    }

    streamIn.seekg( 0, std::ios::end );
    const std::streamoff length = streamIn.tellg();
    streamIn.seekg( 0 );
    if ( !streamIn || length < 0 || to_size( length ) > contentOut.max_size() )
    {
        return FileError::FILE_READ_ERROR;
    }

    contentOut.resize( to_size( length ) );
    streamIn.read( contentOut.data(), length );
    // Text mode can translate CRLF into a single byte. Binary reads must return the full file.
    if ( streamIn.bad() || ( streamIn.fail() && ( fileType == FileType::BINARY || !streamIn.eof() ) ) )
    {
        contentOut.clear();
        return FileError::FILE_READ_ERROR;
    }
    contentOut.resize( to_size( streamIn.gcount() ) );
    return contentOut.empty() ? FileError::FILE_EMPTY : FileError::NONE;
}

FileError readFile(const ResourcePath& filePath, std::string_view fileName, FileType fileType, Byte* contentOut, size_t& sizeInOut)
{
    if (contentOut == nullptr || sizeInOut == 0u)
    {
        return FileError::FILE_TARGET_BUFFER_ERROR;
    }

    std::ifstream streamIn;
    const FileError ret = readFile(filePath, fileName, fileType, streamIn);
    if ( ret != FileError::NONE)
    {
       return ret;
    }

    streamIn.seekg(0, std::ios::end);
    const size_t fileSize = to_size(streamIn.tellg());
    streamIn.seekg(0);
    if (fileSize == 0u)
    {
        return FileError::FILE_EMPTY;
    }

    std::memset(contentOut, 0, sizeInOut * sizeof(Byte));
    streamIn.read(reinterpret_cast<char*>(contentOut), std::min(sizeInOut, fileSize));
    // A file truncated after it was measured reads short: report the bytes actually read
    sizeInOut = to_size(streamIn.gcount());
    if (streamIn.bad() || sizeInOut == 0u)
    {
        return FileError::FILE_READ_ERROR;
    }

    return FileError::NONE;
}

FileError writeFile(const ResourcePath& filePath, const std::string_view fileName, const char* content, const size_t length, const FileType fileType)
{
    if (!filePath.empty() && content != nullptr && length > 0)
    {
        if (!pathExists(filePath) && createDirectory(filePath) != FileError::NONE)
        {
            return FileError::FILE_NOT_FOUND;
        }

        std::ofstream outputFile((filePath / fileName).fileSystemPath(),
                                 fileType == FileType::BINARY
                                           ? std::ios::out | std::ios::binary
                                           : std::ios::out);

        outputFile.write(content, length);
        outputFile.close();
        if (!outputFile)
        {
            return FileError::FILE_WRITE_ERROR;
        }

        return FileError::NONE;
    }

    return FileError::FILE_NOT_FOUND;
}

FileError writeFileReplacing(const ResourcePath& filePath, const std::string_view fileName, const std::span<const std::span<const Byte>> parts)
{
    size_t totalSize = 0u;
    for (const std::span<const Byte> part : parts)
    {
        totalSize += part.size();
    }

    if (filePath.empty() || fileName.empty() || totalSize == 0u)
    {
        return FileError::FILE_NOT_FOUND;
    }

    if (!pathExists(filePath) && createDirectory(filePath) != FileError::NONE)
    {
        return FileError::FILE_CREATE_ERROR;
    }

    const string temporaryName = string{ fileName.data(), fileName.size() } + ".tmp";
    {
        std::ofstream outputFile((filePath / temporaryName).fileSystemPath(), std::ios::out | std::ios::binary | std::ios::trunc);
        for (const std::span<const Byte> part : parts)
        {
            outputFile.write(reinterpret_cast<const char*>(part.data()), to_I64(part.size()));
        }
        outputFile.close();
        if (!outputFile)
        {
            const FileError removeError = deleteFile(filePath, temporaryName);
            DIVIDE_UNUSED(removeError);
            return FileError::FILE_WRITE_ERROR;
        }
    }

    const FileError moveError = moveFile(filePath, temporaryName, filePath, fileName);
    if (moveError != FileError::NONE)
    {
        const FileError removeError = deleteFile(filePath, temporaryName);
        DIVIDE_UNUSED(removeError);
    }
    return moveError;
}

FileError writeNewFile(const ResourcePath& filePath, const std::string_view fileName, const std::span<const Byte> content)
{
    if (filePath.empty() || fileName.empty() || content.empty() || !pathExists(filePath))
    {
        return FileError::FILE_NOT_FOUND;
    }

    std::FILE* outputFile = OpenNewFile((filePath / fileName).fileSystemPath());
    if (outputFile == nullptr)
    {
        return FileError::FILE_CREATE_ERROR;
    }

    const bool written = std::fwrite(content.data(), sizeof(Byte), content.size(), outputFile) == content.size();
    const bool closed = std::fclose(outputFile) == 0;
    if (!written || !closed)
    {
        const FileError removeError = deleteFile(filePath, fileName);
        DIVIDE_UNUSED(removeError);
        return FileError::FILE_WRITE_ERROR;
    }

    return FileError::NONE;
}

bool isPlainFileName( const std::string_view name ) noexcept
{
    return !name.empty() && name != "." && name != ".." && name.find_first_of( std::string_view{ "/\\:\0", 4u } ) == std::string_view::npos;
}

bool isPlainRelativePath( std::string_view path ) noexcept
{
    for ( size_t separator = path.find_first_of( "/\\" ); separator != std::string_view::npos; separator = path.find_first_of( "/\\" ) )
    {
        if ( !isPlainFileName( path.substr( 0u, separator ) ) )
        {
            return false;
        }
        path.remove_prefix( separator + 1u );
    }
    return isPlainFileName( path );
}

string stripQuotes( const std::string_view input)
{

    if (input.empty())
    {
        return "";
    }

    string ret { input };
    ret.erase(std::remove(std::begin(ret), std::end(ret), '\"'), std::end(ret));
    return ret;
}

FileNameAndPath splitPathToNameAndLocation(const ResourcePath& input)
{
    return FileNameAndPath
    {
        input.fileSystemPath().filename().generic_string().c_str(),
        ResourcePath( input.fileSystemPath().parent_path().generic_string().c_str() )
    };
}

bool pathExists(const ResourcePath& filePath)
{
    std::error_code ec;
    const auto path = filePath.fileSystemPath();
    const bool ret = exists(path, ec) && is_directory(path, ec);
    return ec ? false : ret;
}

FileError createDirectoryInternal(const ResourcePath& path)
{
    NO_DESTROY static Mutex s_DirectoryLock;

    LockGuard<Mutex> w_lock( s_DirectoryLock );

    if (!pathExists(path))
    {
        std::error_code ec;
        const bool ret = create_directories(path.fileSystemPath(), ec);
        if (ec)
        {
            return FileError::FILE_CREATE_ERROR;
        }

        if (!ret)
        {
            return pathExists(path) ? FileError::NONE : FileError::FILE_CREATE_ERROR;
        }
    }

    return FileError::NONE;
}

FileError createDirectory(const ResourcePath& path)
{
    U8 retryCount = 0u;
    FileError ret = FileError::NONE;
    do 
    {
        ret = createDirectoryInternal(path);
    }
    while(ret == FileError::FILE_CREATE_ERROR && ++retryCount < s_maxIORetries);

    return ret;
}

bool createNewDirectory(const ResourcePath& path)
{
    std::error_code ec;
    return std::filesystem::create_directory(path.fileSystemPath(), ec);
}

FileError removeDirectoryInternal( const ResourcePath& path )
{
    if ( pathExists(path) )
    {
        std::error_code ec;
        if (std::filesystem::remove_all(path.fileSystemPath(), ec) == 0)
        {
            NOP();
        }

        if (ec)
        {
            return FileError::FILE_DELETE_ERROR;
        }
    }

    return FileError::NONE;
}

FileError removeDirectory(const ResourcePath& path)
{
    U8 retryCount = 0u;
    FileError ret = FileError::NONE;
    do
    {
        ret = removeDirectoryInternal(path);
    } while (ret == FileError::FILE_DELETE_ERROR && ++retryCount < s_maxIORetries);

    return ret;
}

FileError createSymlink(const ResourcePath& target, const ResourcePath& link)
{
    if (!entryExists(target))
    {
        return FileError::FILE_NOT_FOUND;
    }

    // A link resolves a relative target from its own folder, not from the working directory the check above used
    std::error_code ec;
    const std::filesystem::path absoluteTarget = std::filesystem::absolute(target.fileSystemPath(), ec);
    if (ec)
    {
        return FileError::FILE_CREATE_ERROR;
    }

    if (pathExists(target))
    {
        std::filesystem::create_directory_symlink(absoluteTarget, link.fileSystemPath(), ec);
    }
    else
    {
        std::filesystem::create_symlink(absoluteTarget, link.fileSystemPath(), ec);
    }
    return ec ? FileError::FILE_CREATE_ERROR : FileError::NONE;
}

bool fileExists(const ResourcePath& filePathAndName)
{
    std::error_code ec;
    const auto path = filePathAndName.fileSystemPath();
    const bool result = exists(path, ec) && is_regular_file(path, ec);
    return ec ? false : result;
}

bool fileIsEmpty(const ResourcePath& filePathAndName)
{
    std::error_code ec;
    const auto path = filePathAndName.fileSystemPath();
    const bool result = exists(path, ec) && std::filesystem::is_empty(path, ec);
    return ec ? false : result;
}

bool entryExists(const ResourcePath& path)
{
    FileSystemEntryType type = FileSystemEntryType::NONE;
    return getEntryType(path, type) == FileError::NONE && type != FileSystemEntryType::NONE;
}

FileError getEntryType(const ResourcePath& path, FileSystemEntryType& typeOut)
{
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::status(path.fileSystemPath(), ec);
    if (ec && status.type() != std::filesystem::file_type::not_found)
    {
        typeOut = FileSystemEntryType::UNKNOWN;
        return FileError::FILE_READ_ERROR;
    }

    typeOut = ToEntryType(status);
    return FileError::NONE;
}

bool fileIsExecutable(const ResourcePath& filePathAndName)
{
    std::error_code ec;
    const std::filesystem::file_status status = std::filesystem::status(filePathAndName.fileSystemPath(), ec);
    if (ec || !std::filesystem::is_regular_file(status))
    {
        return false;
    }

#if defined(IS_WINDOWS_BUILD)
    return true;
#else
    constexpr std::filesystem::perms executablePermissions = std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec;
    return (status.permissions() & executablePermissions) != std::filesystem::perms::none;
#endif
}

FileError fileSize(const ResourcePath& filePathAndName, U64& sizeOut)
{
    if (!fileExists(filePathAndName))
    {
        return FileError::FILE_NOT_FOUND;
    }

    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(filePathAndName.fileSystemPath(), ec);
    if (ec)
    {
        return FileError::FILE_READ_ERROR;
    }

    sizeOut = to_U64(size);
    return FileError::NONE;
}

FileError getAbsolutePath(const ResourcePath& path, ResourcePath& absoluteOut)
{
    std::error_code ec;
    std::filesystem::path absolutePath = std::filesystem::absolute(path.fileSystemPath(), ec);
    if (ec)
    {
        return FileError::FILE_READ_ERROR;
    }

    absoluteOut = ResourcePath{ MOV(absolutePath) };
    return FileError::NONE;
}

FileError getCanonicalPath(const ResourcePath& path, ResourcePath& canonicalOut)
{
    std::error_code ec;
    std::filesystem::path canonicalPath = std::filesystem::weakly_canonical(path.fileSystemPath(), ec);
    if (ec)
    {
        return FileError::FILE_READ_ERROR;
    }

    canonicalOut = ResourcePath{ MOV(canonicalPath) };
    return FileError::NONE;
}

bool pathsAreEquivalent(const ResourcePath& lhs, const ResourcePath& rhs)
{
    std::error_code ec;
    const bool ret = std::filesystem::equivalent(lhs.fileSystemPath(), rhs.fileSystemPath(), ec);
    return !ec && ret;
}

U64 filePathKey( const std::string_view filePath ) noexcept
{
#if defined(IS_WINDOWS_BUILD) || defined(IS_MACOS_BUILD)
    U64 key = _ID( std::string_view{} );
    for ( const char character : filePath )
    {
        const char folded = character >= 'A' && character <= 'Z' ? static_cast<char>( character - 'A' + 'a' ) : character;
        key = _ID( std::string_view{ &folded, 1u }, key );
    }
    return key;
#else //IS_WINDOWS_BUILD || IS_MACOS_BUILD
    return _ID( filePath );
#endif //IS_WINDOWS_BUILD || IS_MACOS_BUILD
}

bool FileNameLess::operator()( const string& lhs, const string& rhs ) const noexcept
{
    return SDL_strcasecmp( lhs.c_str(), rhs.c_str() ) < 0;
}

FileError fileLastWriteTime(const ResourcePath& filePathAndName, I64& timeOutSec)
{
    if (filePathAndName.empty() || !fileExists(filePathAndName))
    {
        return FileError::FILE_NOT_FOUND;
    }

    return LastWriteTime<std::chrono::seconds>(filePathAndName, timeOutSec);
}

I64 fileSystemTimeNow() noexcept
{
    return to_I64(std::chrono::duration_cast<std::chrono::seconds>(std::filesystem::file_time_type::clock::now().time_since_epoch()).count());
}

FileError pathLastWriteTime(const ResourcePath& path, I64& timeOutSec)
{
    return LastWriteTime<std::chrono::seconds>(path, timeOutSec);
}

FileError pathLastWriteTimeMicroseconds(const ResourcePath& path, I64& timeOutUs)
{
    return LastWriteTime<std::chrono::microseconds>(path, timeOutUs);
}

FileError setPathLastWriteTime(const ResourcePath& path, const I64 timeSec)
{
    using FileClockDuration = std::filesystem::file_time_type::duration;

    std::error_code ec;
    const std::filesystem::file_time_type timeStamp{ std::chrono::duration_cast<FileClockDuration>(std::chrono::seconds{ timeSec }) };
    std::filesystem::last_write_time(path.fileSystemPath(), timeStamp, ec);
    if (ec)
    {
        return ec == std::errc::no_such_file_or_directory ? FileError::FILE_NOT_FOUND : FileError::FILE_WRITE_ERROR;
    }

    return FileError::NONE;
}

bool getAllDirectoriesInDirectory(const ResourcePath& path, vector<ResourcePath>& namesInOut)
{
    bool ret = false;

    std::error_code ec;
    for (std::filesystem::directory_iterator it(path.fileSystemPath(), ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec))
    {
        std::error_code entryError;
        if (it->is_symlink(entryError) || !it->is_directory(entryError))
        {
            continue;
        }

        namesInOut.emplace_back(it->path().filename().string());
        ret = true;
    }

    return ret;
}

bool getFilesInDirectory(const ResourcePath& path, vector<ResourcePath>& namesInOut)
{
    bool ret = false;

    std::error_code ec;
    for (std::filesystem::directory_iterator it(path.fileSystemPath(), ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec))
    {
        std::error_code entryError;
        if (!it->is_regular_file(entryError))
        {
            continue;
        }

        namesInOut.emplace_back(it->path().filename().string());
        ret = true;
    }

    return ret;
}

ResourcePath getTemporaryDirectory()
{
    std::error_code ec;
    const std::filesystem::path path = std::filesystem::temp_directory_path(ec);
    return ec ? ResourcePath{} : ResourcePath{ path };
}

FileError listDirectory(const ResourcePath& path, const bool recursive, vector<DirectoryEntry>& entriesInOut)
{
    FileSystemEntryType type = FileSystemEntryType::NONE;
    const FileError typeError = getEntryType(path, type);
    if (typeError != FileError::NONE)
    {
        return typeError;
    }

    if (type != FileSystemEntryType::DIRECTORY)
    {
        return FileError::FILE_NOT_FOUND;
    }

    const std::filesystem::path& root = path.fileSystemPath();
    const auto appendEntry = [&entriesInOut, &root](const std::filesystem::directory_entry& entry)
    {
        std::error_code statusError;
        const std::filesystem::file_status status = entry.status(statusError);
        entriesInOut.emplace_back(DirectoryEntry
        {
            ._path = ResourcePath{ entry.path().lexically_relative(root) },
            ._type = statusError && status.type() != std::filesystem::file_type::not_found ? FileSystemEntryType::UNKNOWN : ToEntryType(status)
        });
    };

    std::error_code ec;
    if (recursive)
    {
        for (std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::none, ec); !ec && it != std::filesystem::recursive_directory_iterator{}; it.increment(ec))
        {
            appendEntry(*it);
        }
    }
    else
    {
        for (std::filesystem::directory_iterator it(root, ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec))
        {
            appendEntry(*it);
        }
    }

    return ec ? FileError::FILE_READ_ERROR : FileError::NONE;
}

size_t numberOfFilesInDirectory( const ResourcePath& path )
{
    size_t count = 0u;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(path.fileSystemPath(), ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec))
    {
        std::error_code entryError;
        if (it->is_regular_file(entryError))
        {
            ++count;
        }
    }

    return count;
}

bool createFileInternal(const ResourcePath& filePathAndName, const bool overwriteExisting)
{
    if (!overwriteExisting && fileExists(filePathAndName))
    {
        return std::ifstream(filePathAndName.fileSystemPath(), std::ios::in).good();
    }

    if (createDirectory(const_sysInfo()._workingDirectory / splitPathToNameAndLocation(filePathAndName)._path) != FileError::NONE)
    {
        return false;
    }

    const std::ios::openmode mode = std::ios::out | (overwriteExisting ? std::ios::trunc : std::ios::app);
    std::ofstream file(filePathAndName.fileSystemPath(), mode);
    file.close();
    return file.good();
}

bool createFile(const ResourcePath& filePathAndName, const bool overwriteExisting)
{
    U8 retryCount = 0u;
    bool state = true;

    do
    {
        state = createFileInternal(filePathAndName, overwriteExisting);
    } while (!state && ++retryCount < s_maxIORetries);

    if (!state)
    {
        Console::errorfn("Failed to create file '{}'", filePathAndName);
    }

    return state;
}

bool createNewFile(const ResourcePath& filePathAndName)
{
    if ( filePathAndName.empty() )
    {
        return false;
    }

    if ( createDirectory( const_sysInfo()._workingDirectory / splitPathToNameAndLocation( filePathAndName )._path ) != FileError::NONE )
    {
        return false;
    }

    // Exclusive create: fails when another process already claimed this path
    std::FILE* file = OpenNewFile( filePathAndName.fileSystemPath() );
    return file != nullptr && std::fclose( file ) == 0;
}

FileError openFile(const std::string_view cmd, const ResourcePath& filePath, const std::string_view fileName)
{
    if (fileName.empty() || !fileExists(filePath, fileName))
    {
        return FileError::FILE_NOT_FOUND;
    }

    const auto file = (const_sysInfo()._workingDirectory / filePath / fileName).string();
    const bool opened = cmd.empty() ? OpenFileInDefaultTextEditor( file ) : OpenFileInProgram( cmd, file );
    return opened ? FileError::NONE : FileError::FILE_OPEN_ERROR;
}

FileError deleteFileInternal(const ResourcePath& filePathAndName)
{
    if (!fileExists(filePathAndName))
    {
        return FileError::FILE_NOT_FOUND;
    }

    std::error_code ec;
    if (std::filesystem::remove(filePathAndName.fileSystemPath(), ec))
    {
        return FileError::NONE;
    }

    return FileError::FILE_DELETE_ERROR;
}

FileError deleteFile(const ResourcePath& filePathAndName)
{
    U8 retryCount = 0u;
    FileError ret = FileError::NONE;
    do
    {
        ret = deleteFileInternal(filePathAndName);
    } while (ret == FileError::FILE_DELETE_ERROR && ++retryCount < s_maxIORetries);

    return ret;
}

FileError deleteFile(const ResourcePath& filePath, const std::string_view fileName)
{
    if ( fileName.empty() )
    {
        return FileError::FILE_NOT_FOUND;
    }

    return deleteFile(filePath / fileName);
}

FileError movePathInternal(const ResourcePath& source, const ResourcePath& target)
{
    if (!entryExists(source))
    {
        return FileError::FILE_NOT_FOUND;
    }

    std::error_code ec;
    std::filesystem::rename(source.fileSystemPath(), target.fileSystemPath(), ec);
    return ec ? FileError::FILE_MOVE_ERROR : FileError::NONE;
}

FileError movePath(const ResourcePath& source, const ResourcePath& target)
{
    if (source.empty() || target.empty())
    {
        return FileError::FILE_NOT_FOUND;
    }

    U8 retryCount = 0u;
    FileError ret = FileError::NONE;
    do
    {
        ret = movePathInternal(source, target);
    } while (ret == FileError::FILE_MOVE_ERROR && ++retryCount < s_maxIORetries);

    return ret;
}

FileError moveFileInternal(const ResourcePath& sourcePath, const std::string_view sourceName, const ResourcePath& targetPath, const std::string_view targetName)
{
    if (sourceName.empty() || targetName.empty())
    {
        return FileError::FILE_NOT_FOUND;
    }

    const ResourcePath source{ sourcePath / sourceName };

    if (!fileExists(source))
    {
        return FileError::FILE_NOT_FOUND;
    }

    const ResourcePath target{ targetPath / targetName };

    std::error_code ec;
    rename(source.fileSystemPath(), target.fileSystemPath(), ec);
    if (!ec)
    {
        return FileError::NONE;
    }

    return FileError::FILE_MOVE_ERROR;
}

FileError moveFile(const ResourcePath& sourcePath, const std::string_view sourceName, const ResourcePath& targetPath, const std::string_view targetName)
{
    U8 retryCount = 0u;
    FileError ret = FileError::NONE;
    do
    {
        ret = moveFileInternal(sourcePath, sourceName, targetPath, targetName);
    } while (ret == FileError::FILE_MOVE_ERROR && ++retryCount < s_maxIORetries);

    return ret;
}

FileError copyFileInternal(const ResourcePath& sourcePath, const std::string_view sourceName, const ResourcePath&  targetPath, const std::string_view targetName, const bool overwrite)
{
    if (sourceName.empty() || targetName.empty())
    {
        return FileError::FILE_NOT_FOUND;
    }

    const ResourcePath source{ sourcePath / sourceName };

    if (!fileExists(source))
    {
        return FileError::FILE_NOT_FOUND;
    }

    const ResourcePath target{ targetPath / targetName };

    if (!overwrite && fileExists(target))
    {
        return FileError::FILE_OVERWRITE_ERROR;
    }

    std::error_code ec;
    if (copy_file(source.fileSystemPath(),
                  target.fileSystemPath(),
                  std::filesystem::copy_options::overwrite_existing,
                  ec) && !ec)
    {
        return FileError::NONE;
    }

    return FileError::FILE_COPY_ERROR;
}

FileError copyFile(const ResourcePath& sourcePath, const std::string_view sourceName, const ResourcePath& targetPath, const std::string_view targetName, const bool overwrite)
{
    U8 retryCount = 0u;
    FileError ret = FileError::NONE;
    do
    {
        ret = copyFileInternal(sourcePath, sourceName, targetPath, targetName, overwrite);
    } while (ret == FileError::FILE_COPY_ERROR && ++retryCount < s_maxIORetries);

    return ret;
}

FileError copyFileIntoFolder( const ResourcePath& source, const ResourcePath& folder, string& nameInOut, bool& isNewOut )
{
    isNewOut = false;
    std::string content;
    if ( const FileError error = readFile( source, FileType::BINARY, content ); error != FileError::NONE )
    {
        return error;
    }
    if ( const FileError error = createDirectory( folder ); error != FileError::NONE )
    {
        return error;
    }

    const std::filesystem::path wanted{ nameInOut.c_str() };
    const string stem = wanted.stem().string().c_str();
    const string extension = wanted.extension().string().c_str();
    const std::span<const Byte> bytes{ reinterpret_cast<const Byte*>( content.data() ), content.size() };
    // Another copy of the same file that is only half written would look like a different file
    NO_DESTROY static Mutex s_CopyLock;
    LockGuard<Mutex> w_lock( s_CopyLock );
    for ( U32 number = 1u;; ++number )
    {
        const FileError error = writeNewFile( folder, nameInOut, bytes );
        std::error_code ec;
        const std::filesystem::file_type type = std::filesystem::symlink_status( ( folder / nameInOut ).fileSystemPath(), ec ).type();
        const bool isTaken = type != std::filesystem::file_type::not_found && type != std::filesystem::file_type::none;
        if ( error != FileError::FILE_CREATE_ERROR || !isTaken )
        {
            isNewOut = error == FileError::NONE;
            return error;
        }

        std::string existing;
        if ( type == std::filesystem::file_type::regular &&
             readFile( folder, nameInOut, FileType::BINARY, existing ) == FileError::NONE &&
             existing == content )
        {
            // A file system that ignores case finds the file under any spelling
            const string onDisk = std::filesystem::canonical( ( folder / nameInOut ).fileSystemPath(), ec ).filename().string().c_str();
            if ( Util::CompareIgnoreCase( onDisk, nameInOut ) )
            {
                nameInOut = onDisk;
            }
            return FileError::NONE;
        }
        nameInOut = Util::StringFormat( "{}_{}{}", stem, number, extension );
    }
}

FileError copyDirectoryInternal( const ResourcePath& sourcePath, const ResourcePath& targetPath, bool recursively, bool overwrite )
{
    if (!pathExists(sourcePath))
    {
        return FileError::FILE_NOT_FOUND;
    }

    std::error_code ec;
    if ( !std::filesystem::exists( targetPath.fileSystemPath(), ec ) )
    {
        std::filesystem::create_directories( targetPath.fileSystemPath(), ec );
    }

    if ( !ec ) 
    {
        std::filesystem::copy(sourcePath.fileSystemPath(), 
                              targetPath.fileSystemPath(),
                                (overwrite ? std::filesystem::copy_options::overwrite_existing : std::filesystem::copy_options::none) | 
                                (recursively ? std::filesystem::copy_options::recursive : std::filesystem::copy_options::none),
                              ec);
    }

    return ec ? FileError::FILE_COPY_ERROR: FileError::NONE;
}

FileError copyDirectory(const ResourcePath& sourcePath, const ResourcePath& targetPath, bool recursively, bool overwrite)
{
    if (!overwrite && entryExists(targetPath))
    {
        return FileError::FILE_OVERWRITE_ERROR;
    }

    U8 retryCount = 0u;
    FileError ret = FileError::NONE;
    do
    {
        ret = copyDirectoryInternal(sourcePath, targetPath, recursively, overwrite);
    } while (ret == FileError::FILE_COPY_ERROR && ++retryCount < s_maxIORetries);

    return ret;
}

FileError findFile(const ResourcePath& filePath, const std::string_view fileName, string& foundPath)
{
    const std::filesystem::path file_name(fileName);

    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(filePath.fileSystemPath(), std::filesystem::directory_options::none, ec); !ec && it != std::filesystem::recursive_directory_iterator{}; it.increment(ec))
    {
        if (it->path().filename() == file_name)
        {
            foundPath = it->path().string();
            return FileError::NONE;
        }
    }

    return FileError::FILE_NOT_FOUND;
}

string getExtension(const std::string_view fileName)
{
    return getExtension(ResourcePath{ fileName });
}

string getExtension(const ResourcePath& fileName )
{
    return string { fileName.fileSystemPath().extension().string().c_str() };
}

ResourcePath getTopLevelFolderName(const ResourcePath& filePath)
{
    return ResourcePath { filePath.fileSystemPath().filename().string() };
}

string stripExtension( const std::string_view fileName ) noexcept
{
    return stripExtension(ResourcePath{fileName}).string();
}

ResourcePath stripExtension( const ResourcePath& filePath ) noexcept
{
    return ResourcePath{ filePath.fileSystemPath().stem().string() };
}

bool hasExtension(const ResourcePath& filePath, const std::string_view extensionNoDot)
{
    return hasExtension(filePath.string(), extensionNoDot);
}

bool hasExtension(const std::string_view filePath, const std::string_view extensionNoDot)
{
    const string targetExt = getExtension(filePath);
    if (extensionNoDot.empty())
    {
        return targetExt.empty();
    }

    if (targetExt.empty())
    {
        return false;
    }

    return Util::CompareIgnoreCase(targetExt.substr(1), extensionNoDot);
}

bool deleteAllFiles(const ResourcePath& filePath, const char* extension, const char* extensionToSkip)
{
    bool ret = false;

    std::error_code ec;
    for (std::filesystem::directory_iterator it(filePath.fileSystemPath(), ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec))
    {
        std::error_code entryError;
        const std::filesystem::file_status status = it->status(entryError);
        if (std::filesystem::is_regular_file(status))
        {
            if (extensionToSkip && HasExtensionNoDot(it->path(), extensionToSkip))
            {
                continue;
            }

            if ((!extension || HasExtensionNoDot(it->path(), extension)) && std::filesystem::remove(it->path(), entryError))
            {
                ret = true;
            }
        }
        else if (std::filesystem::is_directory(status) && deleteAllFiles(ResourcePath{ it->path() }, extension, extensionToSkip))
        {
            ret = true;
        }
    }

    return ret;
}

bool getAllFilesInDirectory( const ResourcePath& filePath, FileList& listInOut, const char* extensionNoDot )
{
    bool ret = false;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(filePath.fileSystemPath(), ec); !ec && it != std::filesystem::directory_iterator{}; it.increment(ec))
    {
        std::error_code entryError;
        const std::filesystem::file_status status = it->status(entryError);
        if (std::filesystem::is_regular_file(status))
        {
            if (extensionNoDot && !HasExtensionNoDot(it->path(), extensionNoDot))
            {
                continue;
            }

            const auto writeTime = it->last_write_time(entryError);
            if (entryError)
            {
                continue;
            }

            listInOut.emplace_back(FileEntry
            {
                ._name = ResourcePath{ it->path().filename() },
                ._lastWriteTime = to_I64(std::chrono::duration_cast<std::chrono::seconds>(writeTime.time_since_epoch()).count())
            });
            ret = true;
        }
        else if (std::filesystem::is_directory(status) && getAllFilesInDirectory(ResourcePath{ it->path() }, listInOut, extensionNoDot))
        {
            ret = true;
        }
    }

    return ret;
}

string extractFilePathAndName(char* argv0)
{
    std::error_code ec;
    std::filesystem::path currentPath = std::filesystem::current_path(ec);
    currentPath.append(argv0);

    std::filesystem::path p(std::filesystem::canonical(currentPath, ec));

    return p.make_preferred().string().c_str();
}

}; //namespace Divide
