

#include <thread>
#include "Headers/PlatformRuntime.h"

namespace Divide::Runtime
{

namespace detail
{
    static std::thread::id g_mainThreadID;
    // Zero without a limit
    static U32 g_logicalCoreLimit{ 0u };
};

const std::thread::id& mainThreadID() noexcept
{
    return detail::g_mainThreadID;
}

void mainThreadID(const std::thread::id& threadID) noexcept
{
    detail::g_mainThreadID = threadID;
}

bool resetMainThreadID() noexcept
{
    detail::g_mainThreadID = {};
    return true;
}

U32 logicalCoreCount() noexcept
{
    return detail::g_logicalCoreLimit != 0u ? detail::g_logicalCoreLimit : std::max( 1u, std::thread::hardware_concurrency() );
}

bool limitLogicalCores( const U32 count ) noexcept
{
    if ( !SetLogicalCoreLimit( count ) )
    {
        return false;
    }
    detail::g_logicalCoreLimit = count;
    return true;
}

}; //namespace Divide::Runtime
