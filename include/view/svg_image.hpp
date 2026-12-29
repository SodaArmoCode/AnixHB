#pragma once

#include <borealis.hpp>

class SVGImage : public brls::ImageView {
public:
    SVGImage();
    ~SVGImage() override = default;

    static brls::View *create();
};
