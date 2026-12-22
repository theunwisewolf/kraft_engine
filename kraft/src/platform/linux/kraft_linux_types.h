#pragma once

namespace kraft {

struct PlatformState {
#if defined(KRAFT_GUI_APP)
    Window* PrimaryWindow = nullptr;
#endif
};

} // namespace kraft
