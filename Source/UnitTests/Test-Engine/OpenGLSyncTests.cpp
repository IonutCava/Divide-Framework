// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/RenderBackend/OpenGL/Headers/glLockManager.h"

namespace Divide
{
    TEST_CASE( "OpenGL sync objects safely reset an absent fence", "[gl_lock_manager]" )
    {
        glSyncObject sync{ LockManager::DEFAULT_SYNC_FLAG_BUFFER, 1u };
        CHECK( sync._syncObject == nullptr );
        sync.reset();
        CHECK( sync._frameNumber == SyncObject::INVALID_FRAME_NUMBER );
        CHECK( sync._syncObject == nullptr );
    }
}
