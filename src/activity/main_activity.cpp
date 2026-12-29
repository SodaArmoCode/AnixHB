#include "activity/main_activity.hpp"

#include "anime/anime_catalog_service.hpp"
#include "anime/anime_resolver.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"
#include "newpipe/settings_store.hpp"

#include "activity/anime_catalog_activity.hpp"
#include "activity/anime_profile_activity.hpp"
#include "activity/anime_search_activity.hpp"
#include "newpipe/exit_dialog.hpp"

#include <borealis.hpp>

namespace anime {

class AnimeCatalogActivity;
class AnimeSearchActivity;

MainActivity::MainActivity() {}

brls::View *MainActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(64, 80, 64, 80);
    root->setAlignItems(brls::AlignItems::FLEX_START);
    root->setJustifyContent(brls::JustifyContent::CENTER);

    auto *title = new brls::Label();
    title->setText("AnixHB");
    title->setFontSize(56);
    title->setMarginBottom(10);
    root->addView(title);

    auto *subtitle = new brls::Label();
    subtitle->setText("Каталог и просмотр аниме на Nintendo Switch");
    subtitle->setFontSize(22);
    subtitle->setTextColor(nvgRGB(160, 160, 160));
    subtitle->setMarginBottom(6);
    root->addView(subtitle);

    auto *credits = new brls::Label();
    credits->setText("Автор: Sodacode • Версия 1.0.1");
    credits->setFontSize(20);
    credits->setTextColor(nvgRGB(120, 120, 120));
    credits->setMarginBottom(44);
    root->addView(credits);

    auto *catalog_btn = new brls::Button();
    catalog_btn->setStyle(&brls::BUTTONSTYLE_PRIMARY);
    catalog_btn->setText("Каталог аниме");
    catalog_btn->setFontSize(26);
    catalog_btn->setDimensions(440, 72);
    catalog_btn->setMarginBottom(20);
    catalog_btn->registerClickAction([this](brls::View *) {
        brls::Application::pushActivity(new AnimeCatalogActivity(), brls::TransitionAnimation::NONE);
        return true;
    });
    root->addView(catalog_btn);

    auto *search_btn = new brls::Button();
    search_btn->setText("Поиск");
    search_btn->setFontSize(26);
    search_btn->setDimensions(440, 72);
    search_btn->setMarginBottom(20);
    search_btn->registerClickAction([this](brls::View *) {
        brls::Application::pushActivity(new AnimeSearchActivity(), brls::TransitionAnimation::NONE);
        return true;
    });
    root->addView(search_btn);

    auto *profile_btn = new brls::Button();
    profile_btn->setText("Профиль");
    profile_btn->setFontSize(26);
    profile_btn->setDimensions(440, 72);
    profile_btn->registerClickAction([this](brls::View *) {
        brls::Application::pushActivity(new AnimeProfileActivity(), brls::TransitionAnimation::NONE);
        return true;
    });
    root->addView(profile_btn);

    return root;
}

void MainActivity::onContentAvailable() {
    newpipe::register_exit_dialog(this);
    newpipe::log_line("main_activity: content available");
}

}  // namespace anime
