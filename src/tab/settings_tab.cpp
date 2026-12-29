#include "tab/settings_tab.hpp"

#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"
#include "newpipe/settings_store.hpp"

#include <borealis.hpp>

namespace anime {

SettingsTab::SettingsTab() {}

void SettingsTab::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [](brls::View *) {
                             brls::Application::popActivity();
                             return true;
                         });

    newpipe::log_line("settings_tab: content available");
}

}  // namespace anime
