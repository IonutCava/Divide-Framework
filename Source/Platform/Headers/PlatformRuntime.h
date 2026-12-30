/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_PLATFORM_RUNTIME_H_
#define DVD_PLATFORM_RUNTIME_H_

namespace Divide::Runtime
{

[[nodiscard]] const std::thread::id& mainThreadID() noexcept;
// Can only be called once! The first registered thread is the main thread
void mainThreadID(const std::thread::id& threadID) noexcept;
bool resetMainThreadID() noexcept;

[[nodiscard]] inline bool isMainThread() noexcept;

/// CPU threads this process should size its thread pools for: the limit below, or all of the machine's. Never zero.
[[nodiscard]] U32 logicalCoreCount() noexcept;
/// Keeps the calling thread and every thread started later on the first count CPU threads. Call before starting any other thread.
/// Returns false and changes nothing if this process may not use that many, or if the platform has no such limit (macOS).
[[nodiscard]] bool limitLogicalCores( U32 count ) noexcept;

}; // namespace Divide::Runtime

#endif //DVD_PLATFORM_RUNTIME_H_

#include "PlatformRuntime.inl"
