

#include "Headers/RTDrawDescriptor.h"

namespace Divide
{

BlitEntry INVALID_BLIT_ENTRY = {};

RTClearEntry DEFAULT_CLEAR_ENTRY =
{
    ._colour = DefaultColours::WHITE,
    ._enabled = true
};

RTClearEntry DEFAULT_DEPTH_CLEAR_ENTRY =
{
    ._colour = { 1.f, 0.f, 0.f, 0.f },
    ._enabled = true
};

} //namespace Divide
