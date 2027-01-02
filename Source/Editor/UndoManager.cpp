// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/UndoManager.h"

namespace Divide {

void UndoGroup::swapValues()
{
    for (const auto& entry : _entries)
    {
        entry->swapValues();
    }
}

void UndoGroup::apply()
{
    for (const auto& entry : _entries)
    {
        entry->apply();
    }
}

bool UndoGroup::removeOwner(const I64 ownerGUID)
{
    dvd_erase_if(_entries, [ownerGUID](const std::shared_ptr<IUndoEntry>& entry) { return entry->removeOwner(ownerGUID); });
    return _entries.empty();
}

UndoManager::UndoManager(const U32 maxSize)
    : _maxSize(maxSize)
{
}

bool UndoManager::CanApplyLast( const UndoStack& stack )
{
    if ( stack.empty() )
    {
        return false;
    }

    const std::shared_ptr<IUndoEntry>& entry = stack.back();
    return entry == nullptr || ( ( !entry->_canApply || entry->_canApply() ) && BlockedReason( stack ).empty() );
}

string UndoManager::BlockedReason( const UndoStack& stack )
{
    return !stack.empty() && stack.back() != nullptr && stack.back()->_blockedReason ? stack.back()->_blockedReason() : string{};
}

string UndoManager::undoBlockedReason() const
{
    return BlockedReason( _undoStack );
}

string UndoManager::redoBlockedReason() const
{
    return BlockedReason( _redoStack );
}

bool UndoManager::Undo() {
    if (CanApplyLast(_undoStack)) {
        auto entry = _undoStack.back();
        const bool ret = apply(entry);
        _undoStack.pop_back();
        if (ret) {
            entry->swapValues();
            _redoStack.push_back(entry);
        }
        return ret;
    }

    return false;
}

bool UndoManager::Redo() {
    if (CanApplyLast(_redoStack)) {
        auto entry = _redoStack.back();
        const bool ret = apply(entry);
        _redoStack.pop_back();
        if (ret) {
            entry->swapValues();
            _undoStack.push_back(entry);
        }
        return ret;
    }
    return false;
}

void UndoManager::removeEntriesForOwner(const I64 ownerGUID)
{
    if (ownerGUID == -1)
    {
        return;
    }
    const auto belongsToOwner = [ownerGUID](const std::shared_ptr<IUndoEntry>& entry)
    {
        return entry != nullptr && entry->removeOwner(ownerGUID);
    };
    std::erase_if(_undoStack, belongsToOwner);
    std::erase_if(_redoStack, belongsToOwner);
}

void UndoManager::registerUndoGroup(const UndoGroup& group)
{
    if (!group._entries.empty())
    {
        registerEntry(std::make_shared<UndoGroup>(group));
    }
}

void UndoManager::registerEntry(std::shared_ptr<IUndoEntry> entry)
{
    _redoStack.clear();
    _undoStack.push_back(MOV(entry));
    if (to_U32(_undoStack.size()) > _maxSize)
    {
        _undoStack.pop_front();
    }
}

bool UndoManager::apply(const std::shared_ptr<IUndoEntry>& entry) {
    if (entry != nullptr) {
        entry->apply();
        _lastActionName = entry->_name;
        _lastActionEditsScene = entry->_editsScene;
        return true;
    }
    return false;
}


const string& UndoManager::lasActionName() const noexcept {
    return _lastActionName;
}

} //namespace Divide
