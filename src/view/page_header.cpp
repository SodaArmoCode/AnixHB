#include "view/page_header.hpp"

PageHeader::PageHeader() {}

brls::View *PageHeader::create() {
    return new PageHeader();
}

void PageHeader::draw(nvg::NVGcontext *vg, float x, float y, float width, float height,
                      brls::Style style, brls::FrameContext *ctx) {
    // Simple pass-through: just fill background
    (void)vg;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
    (void)style;
    (void)ctx;
}

void PageHeader::setActions(std::function<void()> search_action,
                            std::function<void()> bell_action,
                            std::function<void()> account_action) {
    (void)search_action;
    (void)bell_action;
    (void)account_action;
}
