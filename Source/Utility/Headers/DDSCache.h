#pragma once
// Copyright (c) 2026 DIVIDE-Studio

namespace Divide
{
    enum class FileError : U8;
    enum class TaskPoolType : U8;
    enum class TaskPriority : U8;
    struct ResourcePath;

    namespace ImageTools::DDSCache
    {
        enum class WriteStatus : U8
        {
            CREATED,
            ALREADY_EXISTS,
            DIRECTORY_ERROR,
            CONVERSION_ERROR,
            MOVE_ERROR,
            CANCELLED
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

        // Cache folder for textures loaded from sourceDirectory. Absolute and ".." paths map to lowercase keys inside
        // the cache root.
        [[nodiscard]] ResourcePath CacheDirectory( const ResourcePath& sourceDirectory );

        // Ensures the texture cache root matches Config::TextureCache::VERSION, clearing cache files but preserving .keep
        // markers when the stamp is missing or stale. The engine's root is already per version (texturedata_v<VERSION>),
        // so the cleanup never reaches entries or staging files that another version's process is writing.
        [[nodiscard]] FileError ValidateCacheVersion( const ResourcePath& cacheRoot );

        // A cache entry that already exists is kept unless overwrite is set, which replaces it with the freshly generated one.
        [[nodiscard]] WriteResult Write( const ResourcePath& cachePath, std::string_view cacheFileName,
                                         const std::function<bool( const ResourcePath& )>& generate, bool overwrite = false );

        // Background conversions run on a pool that no frame work waits on or runs Parallel_For partitions on, and with a
        // priority that keeps task waits on that pool from starting an encode on the waiting thread.
        [[nodiscard]] TaskPoolType ConversionPool() noexcept;
        [[nodiscard]] TaskPriority ConversionPriority() noexcept;

        // Shutdown cancels cache writes before it drains the task pools. Writes that have not started return
        // CANCELLED at once; running conversions stop between block batches (CompressionSettings::_stop), delete
        // their temporary file and return CANCELLED, so no partial entry is published. ImageTools::OnStartup resumes writing.
        void CancelWrites() noexcept;
        void ResumeWrites() noexcept;
        [[nodiscard]] bool WritesCancelled() noexcept;
    }
}
