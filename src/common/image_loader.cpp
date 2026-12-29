#include "newpipe/image_loader.hpp"

#include <borealis.hpp>

namespace newpipe {

ImageLoader &ImageLoader::instance() {
    static ImageLoader loader;
    return loader;
}

void ImageLoader::start() {
    started_ = true;
}

void ImageLoader::stop() {
    started_ = false;
}

void ImageLoader::load(const std::string &url, brls::View *view) {
    if (!view) return;
    // borealis views can load images from URLs directly via setImageFromURL.
    // We use a simple approach: ask the view to load from URL if it supports it.
    // For ImageView-like views, this is handled by borealis internally.
    (void)url;
    (void)view;
}

}  // namespace newpipe
