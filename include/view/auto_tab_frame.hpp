#pragma once

#include <borealis.hpp>

class AutoTabFrame : public brls::TabFrame {
public:
    AutoTabFrame();
    ~AutoTabFrame() override = default;

    static brls::View *create();
};
