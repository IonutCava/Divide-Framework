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
#ifndef DVD_SDL_EVENT_MANAGER_H_
#define DVD_SDL_EVENT_MANAGER_H_


namespace Divide {

    class SDLEventListener;
    class SDLEventManager 
    {
    public:
        static void registerListener(SDLEventListener& listener);
        static void unregisterListener(const SDLEventListener& listener);
        static void pollEvents();
        /// Blocks until an event arrives, wakeWaitingThread() is called or the timeout elapses, then dispatches everything pending
        static void waitForEvents( I32 timeoutMS );
        /// Ends a waitForEvents() call early. Cheap when nothing is waiting; safe from any thread
        static void wakeWaitingThread() noexcept;

    private:
        static std::atomic_bool s_waiting;
        static std::atomic_bool s_wakeRequested;
        static SharedMutex s_eventListenerLock;
        static vector<SDLEventListener*> s_eventListeners;
    };

}; //namespace Divide

#endif //DVD_SDL_EVENT_MANAGER_H_
