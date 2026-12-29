#pragma once

#include <borealis.hpp>

namespace anime {

class SettingsTab : public brls::Tab {
public:
    SettingsTab();
    ~SettingsTab() override = default;

    void onContentAvailable() override;
};

}  // namespace anime
