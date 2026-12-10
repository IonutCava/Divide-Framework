

#include "Headers/SDLEventManager.h"
#include "Headers/SDLEventListener.h"

namespace Divide {

    std::atomic_bool SDLEventManager::s_waiting{ false };
    SharedMutex SDLEventManager::s_eventListenerLock;
    NO_DESTROY vector<SDLEventListener*> SDLEventManager::s_eventListeners;

    void SDLEventManager::registerListener(SDLEventListener& listener)
    {
        LockGuard<SharedMutex> lock(s_eventListenerLock);

        DIVIDE_ASSERT(!eastl::any_of(eastl::cbegin(s_eventListeners),
                              eastl::cend(s_eventListeners),
                              [&listener](SDLEventListener* l)
                              {
                                    return l != nullptr && l->listenerID() == listener.listenerID();
                              }));

        s_eventListeners.push_back(&listener);
    }

    void SDLEventManager::unregisterListener(const SDLEventListener& listener)
    {
        LockGuard<SharedMutex> lock(s_eventListenerLock);

        const bool success = dvd_erase_if(s_eventListeners,
                                          [targetID = listener.listenerID()](SDLEventListener* l)
                                          {
                                              return l && l->listenerID() == targetID;
                                          });
        DIVIDE_ASSERT(success);
    }

    void SDLEventManager::pollEvents() 
    {
        static SDL_Event evt;

        PROFILE_SCOPE_AUTO( Profiler::Category::IO );

        while (SDL_PollEvent(&evt))
        {
            PROFILE_SCOPE("OnLoop", Profiler::Category::IO);
            PROFILE_TAG("Event", evt.type);

            SharedLock<SharedMutex> lock(s_eventListenerLock);

            for (SDLEventListener* listener : s_eventListeners)
            {
                DIVIDE_ASSERT(listener != nullptr);

                if (listener->onSDLEvent(evt))
                {
                    break;
                }
            }
        }
    }

    void SDLEventManager::waitForEvents( const I32 timeoutMS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::IO );

        s_waiting.store( true, std::memory_order_release );
        auto ret = SDL_WaitEventTimeout( nullptr, timeoutMS );
        DIVIDE_UNUSED( ret );
        s_waiting.store( false, std::memory_order_release );

        pollEvents();
    }

    void SDLEventManager::wakeWaitingThread() noexcept
    {
        if ( s_waiting.load( std::memory_order_relaxed ) && s_waiting.exchange( false, std::memory_order_acq_rel ) )
        {
            SDL_Event wakeEvent{};
            wakeEvent.type = SDL_EVENT_USER;
            auto ret = SDL_PushEvent( &wakeEvent );
            DIVIDE_UNUSED( ret );
        }
    }
}; //namespace Divide
