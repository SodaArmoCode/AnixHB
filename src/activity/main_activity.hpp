#pragma once

#include <borealis.hpp>

namespace anime {

class MainActivity : public brls::Activity {
public:
    MainActivity();
    ~MainActivity() override = default;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    brls::TabFrame *tabsFrame = nullptr;
};

}  // namespace anime
