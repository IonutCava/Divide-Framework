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
#ifndef DVD_UNDO_MANAGER_H_
#define DVD_UNDO_MANAGER_H_

enum class PushConstantType;

namespace Divide {
    struct IUndoEntry {
        virtual ~IUndoEntry() = default;

        PushConstantType _type = PushConstantType::COUNT;
        string _name = "";
        I64 _ownerGUID = -1;
        I64 _nodeGUID = -1;
        std::array<I64, 13> _nodeGUIDs{};
        U8 _nodeGUIDCount{ 0u };
        DELEGATE<void, std::string_view> _onChangedCbk;

        virtual void swapValues() = 0;
        virtual void apply() = 0;
        [[nodiscard]] virtual bool referencesNode( I64 nodeGUID ) const noexcept
        {
            if ( _nodeGUID == nodeGUID )
            {
                return true;
            }
            for ( U8 i = 0u; i < _nodeGUIDCount; ++i )
            {
                if ( _nodeGUIDs[i] == nodeGUID )
                {
                    return true;
                }
            }
            return false;
        }
    };

    template<typename T>
    struct UndoEntry final : IUndoEntry {
        T _oldVal = {};
        T _newVal = {};
        DELEGATE_STD<void, const T&> _dataSetter = {};

        void swapValues() noexcept override {
            std::swap(_oldVal, _newVal);
        }

        void apply() override {
            DIVIDE_ASSERT(_dataSetter != nullptr);
            _dataSetter(_oldVal);
            if (_onChangedCbk) {
                _onChangedCbk(_name.c_str());
            }
        }
    };

    class UndoManager {

    public:
        using UndoStack = std::deque<std::shared_ptr<IUndoEntry>>;

    public:
        explicit UndoManager(U32 maxSize);

        [[nodiscard]] bool Undo();
        [[nodiscard]] bool Redo();
        void removeEntriesForOwner(I64 ownerGUID);
        void removeEntriesForNode(I64 nodeGUID);

        [[nodiscard]] size_t UndoStackSize() const noexcept { return _undoStack.size(); }
        [[nodiscard]] size_t RedoStackSize() const noexcept { return _redoStack.size(); }

        [[nodiscard]] const string& lasActionName() const noexcept;

        template<typename T>
        void registerUndoEntry(const UndoEntry<T>& entry)
        {
            _redoStack.clear();
            _undoStack.emplace_back( std::make_shared<UndoEntry<T>>( entry ) );
            if (to_U32(_undoStack.size()) > _maxSize)
            {
                _undoStack.pop_front();
            }
        }

    private:
        [[nodiscard]] bool apply(const std::shared_ptr<IUndoEntry>& entry);

    private:
        const U32 _maxSize = 10;
        UndoStack _undoStack;
        UndoStack _redoStack;
        string _lastActionName;
    };

    FWD_DECLARE_MANAGED_CLASS(UndoManager);

} //namespace Divide

#endif //DVD_UNDO_MANAGER_H_
