#pragma once

#include <borealis.hpp>
#include <functional>

class PageHeader : public brls::View {
public:
    PageHeader();
    ~PageHeader() override = default;

    static brls::View *create();

    void draw(nvg::NVGcontext *vg, float x, float y, float width, float height,
              brls::Style style, brls::FrameContext *ctx) override;

    static void setActions(std::function<void()> search_action,
                           std::function<void()> bell_action,
                           std::function<void()> account_action);
};
