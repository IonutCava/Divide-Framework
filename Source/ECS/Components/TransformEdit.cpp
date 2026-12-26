// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TransformEdit.h"

#include "Core/Headers/ByteBuffer.h"
#include "ECS/Components/Headers/TransformComponent.h"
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

    void TransformEdit::onEdited( const TransformValues& values, const U32 partsMask )
    {
        if ( edited() )
        {
            CopyTransformParts( *_editedValues, values, partsMask );
        }
        else
        {
            _editedValues = std::make_unique<TransformValues>( values );
        }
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
            if ( writtenFileID == _pendingFileID && !_editedSinceWriteStart )
            {
                _editedValues.reset();
            }
        }
        _pendingFileID = 0u;
    }

    void TransformEdit::save( ByteBuffer& outputBuffer ) const
    {
        outputBuffer << edited();
        if ( edited() )
        {
            outputBuffer << _fileID;
            outputBuffer << _editedValues->_translation;
            outputBuffer << _editedValues->_scale;
            outputBuffer << _editedValues->_orientation;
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
        onEdited( values, to_U32( TransformType::ALL ) );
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
