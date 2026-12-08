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
#ifndef DVD_SHADER_COMPUTE_QUEUE_H_
#define DVD_SHADER_COMPUTE_QUEUE_H_

#include "ShaderProgramInfo.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

#include <EASTL/deque.h>

namespace Divide {

namespace Time {
    class ProfileTimer;
};

class PlatformContext;

class ShaderComputeQueue {
public:
    struct ShaderQueueElement
    {
        ShaderProgramInfo* _shaderInfo{nullptr};
        ShaderProgramDescriptor _shaderDescriptor;
    };

public:
    explicit ShaderComputeQueue();

    // This is the main loop that steps through the queue and processes each entry
    void idle();
    // Processes a queue element on the spot
    void process(ShaderQueueElement& element);
    // Push a process request at the front of the queue
    void addToQueueFront(const ShaderQueueElement& element);
    // Push a process request at the end of the queue
    void addToQueueBack(const ShaderQueueElement& element);
    void cancel( ShaderProgramInfo& shaderInfo );
    void waitForPendingLoads() const;
    // Process the first entry in the queue immediately.
    // This is called in a loop in the 'update' call, but can be user called as well if the shader is needed immediately
    // Return true if the queue wasn't empty
    [[nodiscard]] bool stepQueue();

private:
    void processLocked( ShaderQueueElement& element );
    void cancelLocked( ShaderProgramInfo& shaderInfo );
    [[nodiscard]] bool stepQueueLocked();

private:

    Time::ProfileTimer& _queueComputeTimer;

    SharedMutex _queueLock;
    eastl::deque<ShaderQueueElement> _shaderComputeQueue;
    std::atomic_uint _maxShaderLoadsInFlight{0u};
};

}; //namespace Divide

#endif //DVD_SHADER_COMPUTE_QUEUE_H_
