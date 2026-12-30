// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ByteBuffer.h"

#include "Utility/Headers/Localization.h"

#include "Platform/File/Headers/FileManagement.h"

namespace Divide {

ByteBufferException::ByteBufferException(const bool add, const size_t pos, const size_t esize, const size_t size)
  : _add(add), _pos(pos), _esize(esize), _size(size)
{
    printPosError();
}

void ByteBufferException::printPosError() const {

    Console::errorfn(LOCALE_STR("BYTE_BUFFER_ERROR"),
                     _add ? "append" : "read", 
                     _pos,
                     _esize,
                     _size);
}

void ByteBuffer::clear() noexcept {
    _storage.clear();
    _rpos = _wpos = 0u;
    _readFailed = false;
}

void ByteBuffer::onReadPastEnd(const size_t pos, const size_t len) const
{
    if (!_readFailed && _logFailedRead)
    {
        Console::errorfn(LOCALE_STR("BYTE_BUFFER_ERROR"), "read", pos, len, _storage.size());
    }
    _readFailed = true;
}

std::string_view ByteBuffer::peekText() const
{
    const size_t available = _rpos < _storage.size() ? _storage.size() - _rpos : 0u;
    const char* const text = reinterpret_cast<const char*>(_storage.data()) + (available > 0u ? _rpos : 0u);
    const void* const terminator = available > 0u ? std::memchr(text, 0, available) : nullptr;
    if (terminator == nullptr)
    {
        onReadPastEnd(_rpos, available + 1u);
        return {};
    }

    return { text, to_size(static_cast<const char*>(terminator) - text) };
}

void ByteBuffer::append(const Byte *src, const size_t cnt)
 {
    if (src != nullptr && cnt > 0) {
        _storage.reserve(DEFAULT_SIZE);

        if (_storage.size() < _wpos + cnt) {
            _storage.resize(_wpos + cnt);
        }

        memcpy(&_storage[_wpos], src, cnt);
        _wpos += cnt;
    }
}

size_t ByteBuffer::beginBlock()
{
    const size_t blockPosition = _wpos;
    *this << U32{ 0u };
    return blockPosition;
}

void ByteBuffer::endBlock(const size_t blockPosition)
{
    DIVIDE_ASSERT(blockPosition + sizeof(U32) <= _wpos);
    put(blockPosition, to_U32(_wpos - blockPosition - sizeof(U32)));
}

bool ByteBuffer::readBlock(size_t& endPosOut)
{
    endPosOut = _rpos;
    if (bufferSize() < sizeof(U32))
    {
        return false;
    }

    U32 blockSize = 0u;
    readNoSkip(blockSize);
    if (bufferSize() - sizeof(U32) < blockSize)
    {
        return false;
    }

    _rpos += sizeof(U32);
    endPosOut = _rpos + blockSize;
    return true;
}

bool ByteBuffer::dumpToFile(const ResourcePath& path, const std::string_view fileName, const U8 version)
{
    if (!_storage.empty() && to_U8(_storage.back()) != version)
    {
        append(version);
    }

    return writeFile(path, fileName, _storage.data(), _storage.size(), FileType::BINARY) == FileError::NONE;
}

bool ByteBuffer::loadFromFile(const ResourcePath& path, const std::string_view fileName, const U8 version)
{
    clear();

    std::ifstream data;
    if (readFile(path, fileName, FileType::BINARY, data) == FileError::NONE)
    {
        data.seekg(0, std::ios::end);
        const auto endPosition = data.tellg();
        if (endPosition < 0)
        {
            Console::errorfn(LOCALE_STR( "ERROR_BYTE_BUFFER_FAILED_DETERMINE_SIZE_BYTE_BUFFER_FILE" ), path / fileName);
            return false;
        }
        const size_t fileSize = to_size(endPosition);
        data.seekg(0);
        _storage.resize(fileSize);
        if (fileSize > 0u && !data.read(reinterpret_cast<char*>(_storage.data()), fileSize))
        {
            Console::errorfn(LOCALE_STR( "ERROR_BYTE_BUFFER_FAILED_READ_BYTE_BUFFER_FILE" ), path / fileName);
            clear();
            return false;
        }
        _wpos = fileSize;
        return version == 0u || (!_storage.empty() && to_U8(_storage.back()) == version);
    }

    return false;
}

}  // namespace Divide
