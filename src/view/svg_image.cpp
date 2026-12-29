#include "view/svg_image.hpp"

SVGImage::SVGImage() {}

brls::View *SVGImage::create() {
    return new SVGImage();
}
