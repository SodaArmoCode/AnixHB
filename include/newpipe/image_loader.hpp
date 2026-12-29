#pragma once

#include <borealis.hpp>
#include <string>

namespace newpipe {

class ImageLoader {
public:
    static ImageLoader &instance();

    void start();
    void stop();

    // Load an image from a URL into a borealis view (asynchronously).
    void load(const std::string &url, brls::View *view);

private:
    ImageLoader() = default;
    bool started_ = false;
};

}  // namespace newpipe
