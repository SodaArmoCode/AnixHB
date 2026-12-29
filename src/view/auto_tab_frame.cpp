#include "view/auto_tab_frame.hpp"

AutoTabFrame::AutoTabFrame() {}

brls::View *AutoTabFrame::create() {
    return new AutoTabFrame();
}
