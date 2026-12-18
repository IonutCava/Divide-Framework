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
#ifndef DVD_RENDER_PACKAGE_TABLE_H_
#define DVD_RENDER_PACKAGE_TABLE_H_

#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Video/Headers/RenderStagePass.h"
#include "Platform/Threading/Headers/SharedMutex.h"

namespace Divide
{

/// The render packages of one node, keyed by the full render stage pass.
/// Only the packages a node has asked for exist, and the table allocates nothing until the first one.
/// Lookups are lock-free; creating a package takes a lock. Package addresses stay valid for the table's lifetime.
class RenderPackageTable
{
  public:
    static constexpr U32 INITIAL_CAPACITY = 8u;

    RenderPackageTable() = default;
    ~RenderPackageTable();

    RenderPackageTable( const RenderPackageTable& ) = delete;
    RenderPackageTable& operator=( const RenderPackageTable& ) = delete;
    RenderPackageTable( RenderPackageTable&& ) = delete;
    RenderPackageTable& operator=( RenderPackageTable&& ) = delete;

    /// `created`, when given, is set to whether this call made the package: one caller per stage pass sees true.
    [[nodiscard]] RenderPackage& getOrCreate( RenderStagePass stagePass, bool* created = nullptr );
    [[nodiscard]] RenderPackage* find( RenderStagePass stagePass ) const noexcept;

    /// Visits every package with the stage pass it was created for. Packages created concurrently may be skipped.
    template<typename Func>
    void forEach( Func&& func ) const;

    [[nodiscard]] size_t size() const noexcept;
    [[nodiscard]] size_t capacity() const noexcept;

  private:
    struct Slot
    {
        std::atomic<RenderPackage*> _package{ nullptr };
        RenderStagePass _stagePass{};
    };

    struct Table
    {
        explicit Table( U32 capacity );

        std::unique_ptr<Slot[]> _slots;
        std::unique_ptr<Table> _retired;
        U32 _capacity{ 0u };
    };

    [[nodiscard]] static RenderPackage* Find( const Table& table, RenderStagePass stagePass ) noexcept;
    static void Insert( Table& table, RenderStagePass stagePass, RenderPackage* package ) noexcept;

    /// Tables a reader may still be probing are kept in the current table's retired chain until the destructor.
    std::atomic<Table*> _table{ nullptr };
    SharedMutex _insertLock;
    std::atomic<U32> _size{ 0u };
};

template<typename Func>
void RenderPackageTable::forEach( Func&& func ) const
{
    const Table* table = _table.load( std::memory_order_acquire );
    if ( table == nullptr )
    {
        return;
    }

    for ( U32 i = 0u; i < table->_capacity; ++i )
    {
        const Slot& slot = table->_slots[i];
        if ( RenderPackage* package = slot._package.load( std::memory_order_acquire ); package != nullptr )
        {
            func( slot._stagePass, *package );
        }
    }
}

} // namespace Divide

#endif //DVD_RENDER_PACKAGE_TABLE_H_
