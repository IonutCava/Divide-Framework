/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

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
#ifndef DVD_PLATFORM_FILE_FILE_MANAGEMENT_H_
#define DVD_PLATFORM_FILE_FILE_MANAGEMENT_H_

namespace Divide {

enum class FileError : U8 {
    NONE = 0,
    FILE_NOT_FOUND,
    FILE_EMPTY,
    FILE_CREATE_ERROR,
    FILE_READ_ERROR,
    FILE_OPEN_ERROR,
    FILE_WRITE_ERROR,
    FILE_DELETE_ERROR,
    FILE_OVERWRITE_ERROR,
    FILE_COPY_ERROR,
    FILE_MOVE_ERROR,
    FILE_TARGET_BUFFER_ERROR,
    COUNT
};

namespace Names
{
    static const char* fileError[] = {
            "NONE", "FILE_NOT_FOUND", "FILE_EMPTY", "FILE_CREATE_ERROR","FILE_READ_ERROR", "FILE_OPEN_ERROR", "FILE_WRITE_ERROR", "FILE_DELETE_ERROR", "FILE_OVERWRITE_ERROR", "FILE_COPY_ERROR", "FILE_MOVE_ERROR", "FILE_TARGET_BUFFER_ERROR", "UNKNOWN"
    };
}

struct SysInfo;
class PlatformContext;
struct Paths {
    constexpr static const char g_pathSeparator =
#if defined(IS_WINDOWS_BUILD)
        '\\';
#else //IS_WINDOWS_BUILD
        '/';
#endif //IS_WINDOWS_BUILD

    static ResourcePath g_logPath;
    static ResourcePath g_screenshotPath;
    static ResourcePath g_assetsLocation;
    static ResourcePath g_modelsLocation;
    static ResourcePath g_shadersLocation;
    static ResourcePath g_texturesLocation;
    static ResourcePath g_proceduralTexturesLocation;
    static ResourcePath g_heightmapLocation;
    static ResourcePath g_climatesLowResLocation;
    static ResourcePath g_climatesMedResLocation;
    static ResourcePath g_climatesHighResLocation;
    static ResourcePath g_imagesLocation;
    static ResourcePath g_materialsLocation;
    static ResourcePath g_decalsLocation;
    static ResourcePath g_decalTexturesLocation;
    static ResourcePath g_nodeTemplatesLocation;
    static ResourcePath g_soundsLocation;
    static ResourcePath g_musicLocation;
    static ResourcePath g_xmlDataLocation;
    static ResourcePath g_navMeshesLocation;
    static ResourcePath g_scenesLocation;
    static ResourcePath g_projectLocalisationLocation;
    static ResourcePath g_projectsLocation;
    static ResourcePath g_userDataLocation;
    static ResourcePath g_saveLocation;
    static ResourcePath g_nodesSaveLocation;
    static ResourcePath g_GUILocation;
    static ResourcePath g_fontsPath;
    static ResourcePath g_iconsPath;
    static ResourcePath g_localisationPath;
    static ResourcePath g_cacheLocation;
    static ResourcePath g_buildTypeLocation;
    static ResourcePath g_terrainCacheLocation;
    static ResourcePath g_geometryCacheLocation;
    static ResourcePath g_collisionMeshCacheLocation;

    struct Editor {
        static ResourcePath g_saveLocation;
    };

    struct Scripts {
        static ResourcePath g_scriptsLocation;
        static ResourcePath g_scriptsAtomsLocation;
    };

    struct Textures {
        static ResourcePath g_metadataLocation;
        static Str<8> g_ddsExtension;
    };

    struct Shaders {
        static ResourcePath g_cacheLocation;
        static ResourcePath g_cacheLocationGL;
        static ResourcePath g_cacheLocationVK;
        static ResourcePath g_cacheLocationText;
        static ResourcePath g_cacheLocationSpv;
        static ResourcePath g_cacheLocationRefl;
        static ResourcePath g_cacheLocationBin;

        static Str<8> g_ReflectionExt;
        static Str<8> g_SPIRVExt;
        // Shader subfolder name that contains SPIRV shader files
        static ResourcePath g_SPIRVShaderLoc;

        struct GLSL {
            // these must match the last 4 characters of the atom file
            static Str<8> g_fragAtomExt;
            static Str<8> g_vertAtomExt;
            static Str<8> g_geomAtomExt;
            static Str<8> g_tescAtomExt;
            static Str<8> g_teseAtomExt;
            static Str<8> g_compAtomExt;
            static Str<8> g_meshAtomExt;
            static Str<8> g_taskAtomExt;
            static Str<8> g_comnAtomExt;

            // Shader subfolder name that contains GLSL shader files
            static ResourcePath g_GLSLShaderLoc;
            // Atom folder names in parent shader folder
            static ResourcePath g_fragAtomLoc;
            static ResourcePath g_vertAtomLoc;
            static ResourcePath g_geomAtomLoc;
            static ResourcePath g_tescAtomLoc;
            static ResourcePath g_teseAtomLoc;
            static ResourcePath g_compAtomLoc;
            static ResourcePath g_meshAtomLoc;
            static ResourcePath g_taskAtomLoc;
            static ResourcePath g_comnAtomLoc;
        }; //class GLSL
    }; //class Shaders

    static constexpr auto g_includePattern = ctll::fixed_string{ R"(\s*#\s*include\s+["<]([^">]+)*[">][ \t]*(?://[^\r\n]*|/\*[^\r\n]*\*/[ \t]*)?)" };
    static constexpr auto g_definePattern = ctll::fixed_string{ R"(([#!][A-z]{2,}[\s]{1,}?([A-z]{2,}[\s]{1,}?)?)([\\(]?[^\s\\)]{1,}[\\)]?)?)" };
    static constexpr auto g_usePattern = ctll::fixed_string{ R"(\s*use\s*\(\s*\"(.+)\"\s*\).*)" };
    static constexpr auto g_uniformPattern = ctll::fixed_string{ R"(\s*uniform\s+\s*([^),^;^\s]*)\s+([^),^;^\s]*\[*\s*\]*)\s*(?:=*)\s*(?:\d*.*)\s*(?:;+).*)" };

    [[nodiscard]] static ErrorCode initPaths();
}; //class Paths

struct FileEntry
{
    ResourcePath _name{};
    /// Seconds on the file system clock; see fileSystemTimeNow
    I64 _lastWriteTime{0};
};
using FileList = fixed_vector<FileEntry, 64, true>;

enum class FileSystemEntryType : U8
{
    NONE = 0,
    FILE,
    DIRECTORY,
    OTHER,
    UNKNOWN,
    COUNT
};

struct DirectoryEntry
{
    /// Relative to the listed directory
    ResourcePath _path{};
    FileSystemEntryType _type{ FileSystemEntryType::NONE };
};

/// Empty if the current directory cannot be read
[[nodiscard]] ResourcePath getWorkingDirectory();

/// True if the path is a directory
[[nodiscard]] bool pathExists(const ResourcePath& filePath);
/// True if anything exists at the path: a file, a directory or another kind of entry
[[nodiscard]] bool entryExists(const ResourcePath& path);
/// Follows symlinks. Sets NONE and returns FileError::NONE when nothing exists at the path; returns FILE_READ_ERROR and sets UNKNOWN when the status cannot be read
[[nodiscard]] FileError getEntryType(const ResourcePath& path, FileSystemEntryType& typeOut);

[[nodiscard]] bool fileExists(const ResourcePath& filePathAndName);
[[nodiscard]] bool fileExists(const ResourcePath& filePath, std::string_view fileName);
/// A regular file with an execute permission bit set for its owner, group or others. Every regular file qualifies on Windows
[[nodiscard]] bool fileIsExecutable(const ResourcePath& filePathAndName);
[[nodiscard]] FileError fileSize(const ResourcePath& filePathAndName, U64& sizeOut);

/// The path made absolute against the working directory, without resolving symlinks. Windows also collapses "." and ".." segments; other platforms keep them
[[nodiscard]] FileError getAbsolutePath(const ResourcePath& path, ResourcePath& absoluteOut);
/// Absolute path with existing symlinks resolved (`weakly_canonical`). Existing path prefixes are resolved; missing trailing components are kept.
[[nodiscard]] FileError getCanonicalPath(const ResourcePath& path, ResourcePath& canonicalOut);
/// True if both paths name the same existing file or directory
[[nodiscard]] bool pathsAreEquivalent(const ResourcePath& lhs, const ResourcePath& rhs);
/// The same for two spellings that differ only in what the platform's file systems ignore by default: the letter case on Windows
/// and macOS. Only ASCII letters are covered. Does not touch the disk
[[nodiscard]] U64 filePathKey( std::string_view filePath ) noexcept;
/// Orders UTF-8 file names. Names that differ only in letter case count as equal on every platform
struct FileNameLess
{
    [[nodiscard]] bool operator()( const string& lhs, const string& rhs ) const noexcept;
};

[[nodiscard]] bool fileIsEmpty(const ResourcePath& filePathAndName);
[[nodiscard]] bool fileIsEmpty(const ResourcePath& filePath, std::string_view fileName);

[[nodiscard]] FileError createDirectory(const ResourcePath& path);
/// Creates one directory inside an existing one. False if anything already exists at the path or creation fails.
[[nodiscard]] bool createNewDirectory(const ResourcePath& path);
[[nodiscard]] FileError removeDirectory( const ResourcePath& path );
/// Creates a symbolic link to an existing file or directory, stored as an absolute path. Windows needs administrator rights or developer mode for this
[[nodiscard]] FileError createSymlink(const ResourcePath& target, const ResourcePath& link);

[[nodiscard]] bool createFile(const ResourcePath& filePathAndName, bool overwriteExisting);
/// Creates a new empty file only when nothing exists at the path, not even a link to a missing file. False if the path already exists or creation fails.
[[nodiscard]] bool createNewFile(const ResourcePath& filePathAndName);

[[nodiscard]] bool deleteAllFiles(const ResourcePath& filePath, const char* extensionNoDot = nullptr, const char* extensionToSkip = nullptr);

[[nodiscard]] bool getAllFilesInDirectory(const ResourcePath& filePath, FileList& listInOut, const char* extensionNoDot = nullptr);

/// Seconds on the file system clock, like pathLastWriteTime, but only for regular files
[[nodiscard]] FileError fileLastWriteTime(const ResourcePath& filePathAndName, I64& timeOutSec);
[[nodiscard]] FileError fileLastWriteTime(const ResourcePath& filePath, std::string_view fileName, I64& timeOutSec);
/// Seconds on the file system clock, comparable with pathLastWriteTime. Signed: the clock's epoch is implementation defined and may lie in the future.
[[nodiscard]] I64 fileSystemTimeNow() noexcept;
/// Last write time of a file or a directory, read from the path itself (a directory listing's copy can lag a recent change)
[[nodiscard]] FileError pathLastWriteTime(const ResourcePath& path, I64& timeOutSec);
/// pathLastWriteTime in microseconds, for change detection that must see two writes within one second
[[nodiscard]] FileError pathLastWriteTimeMicroseconds(const ResourcePath& path, I64& timeOutUs);
[[nodiscard]] FileError setPathLastWriteTime(const ResourcePath& path, I64 timeSec);
/// Names of the direct child directories, symlinks excluded
[[nodiscard]] bool getAllDirectoriesInDirectory(const ResourcePath& path, vector<ResourcePath>& namesInOut);
/// Names of the regular files directly inside the path; see getAllFilesInDirectory for a recursive search with timestamps
[[nodiscard]] bool getFilesInDirectory(const ResourcePath& path, vector<ResourcePath>& namesInOut);
/// Appends every entry inside the path, with paths relative to it, in file system order. A recursive listing does not descend into directory symlinks.
/// Entry types follow symlinks; an entry whose status cannot be read is listed as UNKNOWN.
/// Returns FILE_NOT_FOUND if the path does not exist or is not a directory, and FILE_READ_ERROR if its type cannot be read or the listing stopped early, keeping the entries read so far.
[[nodiscard]] FileError listDirectory(const ResourcePath& path, bool recursive, vector<DirectoryEntry>& entriesInOut);
/// The operating system's directory for temporary files
[[nodiscard]] ResourcePath getTemporaryDirectory();

[[nodiscard]] size_t numberOfFilesInDirectory(const ResourcePath& path);

/// Read the contents of a file into an ifstream. Will not close the stream!
[[nodiscard]] FileError readFile(const ResourcePath& filePath, std::string_view fileName, FileType fileType, std::ifstream& streamOut);
/// Read a complete native path without converting its filename to the system narrow encoding.
[[nodiscard]] FileError readFile( const ResourcePath& path, FileType fileType, std::string& contentOut );
[[nodiscard]] FileError readFile(const ResourcePath& filePath, std::string_view fileName, FileType fileType, string& contentOut);
[[nodiscard]] FileError readFile(const ResourcePath& filePath, std::string_view fileName, FileType fileType, std::string& contentOut);
[[nodiscard]] FileError readFile(const ResourcePath& filePath, std::string_view fileName, FileType fileType, Byte* contentOut, size_t& sizeInOut);

[[nodiscard]] FileError openFile(const ResourcePath& filePath, std::string_view fileName);
/// An empty cmd opens the file in the system's default text editor
[[nodiscard]] FileError openFile(std::string_view cmd, const ResourcePath& filePath, std::string_view fileName);

[[nodiscard]] FileError writeFile(const ResourcePath& filePath, std::string_view fileName, bufferPtr content, size_t length, FileType fileType);
[[nodiscard]] FileError writeFile(const ResourcePath& filePath, std::string_view fileName, const char* content, size_t length, FileType fileType);
/// Writes the parts, in order, to a temporary sibling and renames it over the target, so a reader never sees a partial file
[[nodiscard]] FileError writeFileReplacing(const ResourcePath& filePath, std::string_view fileName, std::span<const std::span<const Byte>> parts);

/// Writes a file only when nothing exists at the path; never writes through a link there. The folder must exist.
/// If writing fails, it tries to delete the partial file. A crash or missing delete rights can still leave one behind.
[[nodiscard]] FileError writeNewFile(const ResourcePath& filePath, std::string_view fileName, std::span<const Byte> content);

[[nodiscard]] FileError deleteFile(const ResourcePath& filePathAndName);
[[nodiscard]] FileError deleteFile(const ResourcePath& filePath, std::string_view fileName);

[[nodiscard]] FileError copyFile(const ResourcePath& sourcePath, std::string_view sourceName, const ResourcePath& targetPath, std::string_view targetName, bool overwrite);
/// Copies a file into a folder without replacing anything there. If the name is taken by other content, nameInOut gets a number added.
/// If a file with the same content has it, nothing is copied and isNewOut is false. Symbolic links only count as taken names.
[[nodiscard]] FileError copyFileIntoFolder(const ResourcePath& source, const ResourcePath& folder, string& nameInOut, bool& isNewOut);

[[nodiscard]] FileError moveFile(const ResourcePath& sourcePath, std::string_view sourceName, const ResourcePath& targetPath, std::string_view targetName);
/// Renames a file or a directory. An existing target file is replaced; an existing target directory must be empty, on some platforms it must not exist.
[[nodiscard]] FileError movePath(const ResourcePath& source, const ResourcePath& target);

[[nodiscard]] FileError copyDirectory(const ResourcePath& sourcePath, const ResourcePath& targetPath, bool recursively, bool overwrite);

[[nodiscard]] FileError findFile(const ResourcePath& filePath, std::string_view fileName, string& foundPath);

/// True for the name of an entry directly inside its folder: not empty, "." or "..", and without path separators, a drive colon or a null character.
[[nodiscard]] bool isPlainFileName( std::string_view name ) noexcept;
/// True for plain file names joined by / or \, so the path stays below any folder it is added to.
[[nodiscard]] bool isPlainRelativePath( std::string_view path ) noexcept;

[[nodiscard]] bool hasExtension(std::string_view fileName, std::string_view extensionNoDot);

[[nodiscard]] bool hasExtension(const ResourcePath& filePath, std::string_view extensionNoDot);

[[nodiscard]] string getExtension(std::string_view fileName );

[[nodiscard]] string getExtension(const ResourcePath& filePath );

[[nodiscard]] ResourcePath getTopLevelFolderName(const ResourcePath& filePath);

[[nodiscard]] string stripExtension(std::string_view fileName ) noexcept;

[[nodiscard]] ResourcePath stripExtension(const ResourcePath& filePath) noexcept;

[[nodiscard]] string stripQuotes( std::string_view input);

[[nodiscard]] FileNameAndPath splitPathToNameAndLocation(const ResourcePath& input);

[[nodiscard]] string extractFilePathAndName(char* argv0);

}; //namespace Divide

#endif //DVD_PLATFORM_FILE_FILE_MANAGEMENT_H_

#include "FileManagement.inl"
