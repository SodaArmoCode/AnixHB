#include "newpipe/exit_dialog.hpp"

#include <borealis.hpp>

namespace newpipe {

void register_exit_dialog(brls::Activity *activity) {
    if (!activity) return;

    activity->registerAction("Выход", brls::ControllerButton::BUTTON_START,
                             [](brls::View *) {
                                 auto *dialog = new brls::Dialog("Вы точно хотите выйти?");
                                 dialog->setCancelable(true);
                                 dialog->addButton("Да, выйти", [] {
                                     brls::Application::quit();
                                 });
                                 dialog->addButton("Нет", [] {});
                                 if (auto *yes = dynamic_cast<brls::Button *>(
                                         dialog->getView("brls/dialog/button1"))) {
                                     yes->setTextColor(nvgRGB(255, 255, 255));
                                 }
                                 if (auto *no = dynamic_cast<brls::Button *>(
                                         dialog->getView("brls/dialog/button2"))) {
                                     no->setTextColor(nvgRGB(160, 160, 160));
                                 }
                                 dialog->open();
                                 return true;
                             });
}

}  // namespace newpipe
