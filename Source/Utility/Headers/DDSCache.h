#pragma once
// Copyright (c) 2026 DIVIDE-Studio

#if !defined(IS_MACOS_BUILD)
namespace nvtt
{
    struct Compressor;
}
#endif //!IS_MACOS_BUILD

namespace Divide
{
    enum class FileError : U8;
    struct ResourcePath;

    namespace ImageTools::DDSCache
    {
        enum class WriteStatus : U8
        {
            CREATED,
            ALREADY_EXISTS,
            DIRECTORY_ERROR,
            CONVERSION_ERROR,
            MOVE_ERROR
        };

        struct WriteResult
        {
            WriteStatus _status;
            FileError _error;
        };

        // Serialises access to one cache file. Holders of guards for different paths never contend.
        class PathGuard
        {
        public:
            explicit PathGuard( const ResourcePath& cacheFilePath );
            ~PathGuard();

            PathGuard( const PathGuard& ) = delete;
            PathGuard& operator=( const PathGuard& ) = delete;

        private:
            U64 _pathHash{ 0u };
        };

#if !defined(IS_MACOS_BUILD)
        // NVTT 2.1 rebuilds its process-wide BC1 lookup tables in place in every context constructor, so each
        // thread creates one context, only while no other thread compresses, and reuses it. Compress only while
        // the scope is alive, and hold at most one scope per thread.
        class NVTTContextScope
        {
        public:
            NVTTContextScope();
            ~NVTTContextScope();

            NVTTContextScope( const NVTTContextScope& ) = delete;
            NVTTContextScope& operator=( const NVTTContextScope& ) = delete;

            [[nodiscard]] nvtt::Compressor& context() const noexcept;

        private:
            SharedLock<SharedMutex> _compressionLock;
        };
#endif //!IS_MACOS_BUILD

        // Cache folder for textures loaded from sourceDirectory. Absolute and ".." paths map to keys inside the
        // versioned cache root, so every cache file is invalidated by Config::TextureCache::VERSION.
        [[nodiscard]] ResourcePath CacheDirectory( const ResourcePath& sourceDirectory );

        [[nodiscard]] WriteResult Write( const ResourcePath& cachePath, std::string_view cacheFileName,
                                         const std::function<bool( const ResourcePath& )>& generate );
    }
}
