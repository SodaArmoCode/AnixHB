#include "tab/anime_catalog_tab.hpp"

#include "activity/anime_detail_activity.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

namespace anime {

AnimeCatalogTab::AnimeCatalogTab() {}

void AnimeCatalogTab::onContentAvailable() {
    this->scroll = this->findViewById<brls::ScrollingFrame *>("scroll");
    this->list_box = this->findViewById<brls::Box *>("list_box");
    this->status_label = this->findViewById<brls::Label *>("status_label");
    this->spinner = this->findViewById<brls::ProgressSpinner *>("spinner");

    this->registerTabAction(newpipe::tr("common/refresh"), brls::ControllerButton::BUTTON_X,
                            [this](brls::View *) {
                                this->rebuild_list();
                                return true;
                            });

    this->rebuild_list();
}

brls::View *AnimeCatalogTab::getDefaultFocus() {
    if (this->list_box && this->list_box->getNumberOfSubviews() > 0) {
        return this->list_box->getSubviews().front();
    }
    return this;
}

void AnimeCatalogTab::rebuild_list() {
    if (!this->list_box) return;
    this->list_box->removeAllSubviews();

    if (this->spinner) this->spinner->setVisibility(brls::Visibility::VISIBLE);
    if (this->status_label) this->status_label->setVisibility(brls::Visibility::GONE);

    this->releases_.clear();

    // Placeholder items.
    for (int i = 0; i < 6; i++) {
        auto *card = new brls::Rectangle();
        card->setPreferredSize(280, 400);
        auto *label = new brls::Label("Аниме #" + std::to_string(i + 1));
        label->setPreferredSize(260, 30);
        card->addView(label);
        card->registerClickAction([this, i](brls::View *) {
            this->open_anime(static_cast<size_t>(i));
            return true;
        });
        this->list_box->addView(card);
    }

    if (this->spinner) this->spinner->setVisibility(brls::Visibility::GONE);
}

void AnimeCatalogTab::setup_card(brls::View *card, size_t index) {
    (void)card;
    (void)index;
}

void AnimeCatalogTab::open_anime(size_t index) {
    if (index >= this->releases_.size()) return;
    const AnimeRelease &rel = this->releases_[index];
    newpipe::logf("anime: opening release id=%lld title=%s",
                  (long long)rel.id, rel.title_ru.c_str());
    brls::Application::pushActivity(new AnimeDetailActivity(rel),
                                    brls::TransitionAnimation::NONE);
}

}  // namespace anime
