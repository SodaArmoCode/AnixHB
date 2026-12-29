#pragma once

#include <borealis.hpp>

namespace newpipe {

// Registers the Plus (Start) button action on the activity: opens a confirmation dialog
// with "Да, выйти" and "Нет" buttons.
void register_exit_dialog(brls::Activity *activity);

}  // namespace newpipe
