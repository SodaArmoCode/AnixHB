#include "tab/anime_search_tab.hpp"

#include "activity/anime_detail_activity.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

namespace anime {

AnimeSearchTab::AnimeSearchTab() {}

void AnimeSearchTab::onContentAvailable() {
    this->search_box = this->findViewById<brls::EditText *>("search_box");
    this->list_box = this->findViewById<brls::Box *>("list_box");
    this->status_label = this->findViewById<brls::Label *>("status_label");
    this->spinner = this->findViewById<brls::ProgressSpinner *>("spinner");

    this->registerTabAction(newpipe::tr("search/action"), brls::ControllerButton::BUTTON_X,
                            [this](brls::View *) {
                                this->do_search();
                                return true;
                            });

    if (this->search_box) {
        this->search_box->registerClickAction([this](brls::View *) {
            this->do_search();
            return true;
        });
    }
}

brls::View *AnimeSearchTab::getDefaultFocus() {
    if (this->search_box) return this->search_box;
    return this;
}

void AnimeSearchTab::do_search() {
    std::string query;
    if (this->search_box) query = this->search_box->getText();
    if (query.empty()) return;

    this->last_query_ = query;
    this->results_.clear();

    if (this->list_box) this->list_box->removeAllSubviews();
    if (this->spinner) this->spinner->setVisibility(brls::Visibility::VISIBLE);
    if (this->status_label) this->status_label->setVisibility(brls::Visibility::GONE);

    // Placeholder results.
    for (int i = 0; i < 4; i++) {
        auto *card = new brls::Rectangle();
        card->setPreferredSize(280, 400);
        auto *label = new brls::Label(query + " — результат " + std::to_string(i + 1));
        label->setPreferredSize(260, 30);
        card->addView(label);
        card->registerClickAction([this, i](brls::View *) {
            this->open_anime(static_cast<size_t>(i));
            return true;
        });
        if (this->list_box) this->list_box->addView(card);
    }

    if (this->spinner) this->spinner->setVisibility(brls::Visibility::GONE);
    if (this->status_label) {
        this->status_label->setText("Поиск: " + query);
        this->status_label->setVisibility(brls::Visibility::VISIBLE);
    }
}

void AnimeSearchTab::open_anime(size_t index) {
    if (index >= this->results_.size()) return;
    const AnimeRelease &rel = this->results_[index];
    newpipe::logf("anime: search opening release id=%lld title=%s",
                  (long long)rel.id, rel.title_ru.c_str());
    brls::Application::pushActivity(new AnimeDetailActivity(rel),
                                    brls::TransitionAnimation::NONE);
}

}  // namespace anime
