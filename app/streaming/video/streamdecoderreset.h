#pragma once

#include "decoder.h"

#include <utility>

namespace StreamDecoderReset {

// The session holds its decoder lock across teardown and publication. Native
// window callbacks on the same thread may still query the layout in between.
template<typename CreateDecoder>
bool rebuild(IVideoDecoder*& active, CreateDecoder createDecoder)
{
    delete std::exchange(active, nullptr);

    IVideoDecoder* replacement = nullptr;
    if (!createDecoder(replacement)) {
        return false;
    }

    active = replacement;
    return true;
}

inline bool isVideoStretched(IVideoDecoder* active, bool preferred)
{
    return active != nullptr ? active->isVideoStretched() : preferred;
}

}
