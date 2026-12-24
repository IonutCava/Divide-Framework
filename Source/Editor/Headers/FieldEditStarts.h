// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DIVIDE_EDITOR_FIELD_EDIT_STARTS_H_
#define DIVIDE_EDITOR_FIELD_EDIT_STARTS_H_

namespace Divide
{
    /// Start values of a property edit. Two slots, because focus can move between fields within one frame
    template <typename Values> class FieldEditStarts
    {
    public:
        /// Call once per field per frame. Returns the start of an edit that just finished, or nullptr
        [[nodiscard]] const Values* update( const Values& current,
                                            const I64     ownerGUID,
                                            const U32     activatedItem,
                                            const U32     deactivatedAfterEditItem,
                                            const bool    immediateChange )
        {
            bool ended = false;
            if ( deactivatedAfterEditItem != 0u )
            {
                // Latest first: a field revisited without an edit leaves its older start in the other slot
                for ( size_t i = 0u; i < _entries.size() && !ended; ++i )
                {
                    Entry& entry = _entries[_latest ^ i];
                    if ( entry._itemID == deactivatedAfterEditItem && entry._ownerGUID == ownerGUID )
                    {
                        _result       = entry._values;
                        entry._itemID = 0u;
                        ended         = true;
                    }
                }
            }
            if ( activatedItem != 0u )
            {
                _latest ^= 1u;
                _entries[_latest] = { current, ownerGUID, activatedItem };
            }
            if ( !ended && immediateChange )
            {
                _result = current;
                ended   = true;
            }
            return ended ? &_result : nullptr;
        }

        void clear() noexcept
        {
            _entries = {};
        }

    private:
        struct Entry
        {
            Values _values{};
            I64    _ownerGUID{ -1 };
            U32    _itemID{ 0u };
        };

        std::array<Entry, 2> _entries{};
        Values               _result{};
        size_t               _latest{ 0u };
    };
}

#endif // DIVIDE_EDITOR_FIELD_EDIT_STARTS_H_
