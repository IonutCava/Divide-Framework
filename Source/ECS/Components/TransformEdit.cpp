// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TransformEdit.h"

#include "Core/Headers/ByteBuffer.h"
#include "Utility/Headers/SourceIndex.h"

namespace Divide
{
    U64 TransformEdit::FileID( const float3& position, const vec3<Angle::DEGREES_F>& orientation, const float3& scale ) noexcept
    {
        const std::array<F32, 9> values
        {
            position.x, position.y, position.z,
            orientation.pitch.value, orientation.yaw.value, orientation.roll.value,
            scale.x, scale.y, scale.z
        };
        return SourceIndex::HashBytes( reinterpret_cast<const U8*>( values.data() ), sizeof( values ) );
    }

    void TransformEdit::onEdited() noexcept
    {
        _edited = true;
        _editedSinceWriteStart = true;
    }

    void TransformEdit::onFileRead( const U64 fileID ) noexcept
    {
        *this = {};
        _fileID = fileID;
    }

    void TransformEdit::onFileWriteStart( const U64 fileID ) noexcept
    {
        _pendingFileID = fileID;
        _editedSinceWriteStart = false;
    }

    void TransformEdit::onFileWriteEnd( const U64 writtenFileID ) noexcept
    {
        if ( writtenFileID != 0u )
        {
            _fileID = writtenFileID;
            if ( writtenFileID == _pendingFileID )
            {
                _edited = _editedSinceWriteStart;
            }
        }
        _pendingFileID = 0u;
    }

    void TransformEdit::save( const TransformValues& values, ByteBuffer& outputBuffer ) const
    {
        outputBuffer << _edited;
        if ( _edited )
        {
            outputBuffer << _fileID;
            outputBuffer << values._translation;
            outputBuffer << values._scale;
            outputBuffer << values._orientation;
        }
    }

    TransformEdit::LoadResult TransformEdit::load( ByteBuffer& inputBuffer, TransformValues& valuesInOut )
    {
        bool hasEdit = false;
        inputBuffer.read<bool>( hasEdit );
        if ( !hasEdit )
        {
            return LoadResult::NONE;
        }

        U64 editedFileID = 0u;
        TransformValues values{};
        inputBuffer >> editedFileID;
        inputBuffer >> values._translation;
        inputBuffer >> values._scale;
        inputBuffer >> values._orientation;
        if ( _fileID == 0u )
        {
            // Nothing tells what the file has, so the next load decides
            _fileID = editedFileID;
        }
        else if ( editedFileID != _fileID )
        {
            return LoadResult::OUTDATED;
        }

        valuesInOut = values;
        onEdited();
        return LoadResult::RESTORED;
    }

    bool TransformEdit::DropSaved( ByteBuffer& bufferInOut )
    {
        const size_t position = bufferInOut.rpos();
        bool hasEdit = false;
        bufferInOut >> hasEdit;
        if ( hasEdit )
        {
            bufferInOut.put( position, I8_ZERO );
        }
        return hasEdit;
    }
} //namespace Divide
