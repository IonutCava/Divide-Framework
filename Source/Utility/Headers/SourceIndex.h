#pragma once
// Copyright (c) 2026 DIVIDE-Studio

namespace Divide
{
    struct ResourcePath;

    /// Content hashes of cook sources. See docs/architecture/asset-pipeline.md, "Cache identity".
    namespace SourceIndex
    {
        /// Deterministic 64-bit hash of a byte range. It detects edits; it does not resist forgery.
        [[nodiscard]] U64 HashBytes( const U8* data, size_t size, U64 seed = val_64_const ) noexcept;

        /// Content hash of a source file. When the stored size and modification time still match, the stored hash is
        /// returned without reading the file and bytesOut stays empty. Otherwise the file is read once, hashed and recorded,
        /// and bytesOut (when given) receives those bytes. Returns false when the file cannot be read.
        [[nodiscard]] bool ContentHash( const ResourcePath& file, U64& hashOut, vector<U8>* bytesOut = nullptr );

        /// Writes the index to disk when it has unsaved entries.
        void Flush();

        /// Drops every in-memory entry and deletes nothing on disk. Tests use it to start from a known state.
        void Reset();
    }
}
