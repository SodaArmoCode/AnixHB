#include "activity/anime_related_activity.hpp"

#include "anime/anime_cards.hpp"
#include "newpipe/exit_dialog.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

namespace anime {

AnimeRelatedActivity::AnimeRelatedActivity(std::vector<AnimeRelease> items, std::string subtitle,
                                           int64_t group_id)
    : items_(std::move(items)), subtitle_(std::move(subtitle)), group_id_(group_id),
      alive_(std::make_shared<bool>(true)) {}

AnimeRelatedActivity::~AnimeRelatedActivity() {
    if (alive_) *alive_ = false;
    animator_.clear();
}

brls::View *AnimeRelatedActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(24, 60, 0, 60);
    root->setAlignItems(brls::AlignItems::FLEX_START);

    auto *title = new brls::Label();
    title->setText("Связанные релизы");
    title->setFontSize(30);
    title->setMarginBottom(4);
    root->addView(title);

    if (!subtitle_.empty()) {
        auto *sub = new brls::Label();
        sub->setText(subtitle_);
        sub->setFontSize(18);
        sub->setTextColor(nvgRGB(160, 160, 160));
        sub->setMarginBottom(10);
        root->addView(sub);
    }

    status_label_ = new brls::Label();
    status_label_->setText("");
    status_label_->setFontSize(18);
    status_label_->setTextColor(nvgRGB(160, 160, 160));
    status_label_->setMarginBottom(6);
    root->addView(status_label_);

    auto *scroll = new brls::ScrollingFrame();
    scroll->setGrow(1);
    scroll->setWidthPercentage(100);

    list_ = new brls::Box(brls::Axis::COLUMN);
    list_->setWidthPercentage(100);
    list_->setAlignItems(brls::AlignItems::FLEX_START);
    list_->setPaddingRight(20);
    list_->setPaddingBottom(60);
    scroll->setContentView(list_);
    root->addView(scroll);

    rebuild_list();

    return root;
}

void AnimeRelatedActivity::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [](brls::View *) {
                             brls::Application::popActivity(brls::TransitionAnimation::NONE);
                             return true;
                         });
    newpipe::register_exit_dialog(this);

    newpipe::logf("anime_related_activity: content available count=%zu group=%lld",
                  items_.size(), (long long)group_id_);
    if (group_id_ != 0) load_full_list();
}

void AnimeRelatedActivity::load_full_list() {
    if (status_label_) status_label_->setText("Загрузка...");
    auto alive = alive_;
    int64_t group_id = group_id_;
    brls::async([this, alive, group_id]() {
        std::vector<AnimeRelease> out;
        int total = 0;
        Error e = get_related_releases(group_id, 0, &out, &total);
        brls::sync([this, alive, e, out, total]() mutable {
            if (!alive || !*alive) return;
            newpipe::logf("anime_related_activity: load error=%d count=%zu total=%d",
                          (int)e, out.size(), total);
            if (e != Error::Ok) {
                if (status_label_) status_label_->setText(std::string("Ошибка: ") + error_text(e));
                return;
            }
            if (out.empty()) {
                if (status_label_) status_label_->setText("");
                return;
            }
            items_ = out;
            if (status_label_) status_label_->setText("");
            rebuild_list();
        });
    });
}

void AnimeRelatedActivity::rebuild_list() {
    if (!list_) return;
    animator_.clear();
    list_->clearViews();

    int index = 0;
    for (const auto &rel : items_) {
        auto *card = build_related_card(rel, alive_);
        list_->addView(card);
        animator_.animate(card, index++, alive_);
    }
    list_->invalidate();

    if (!focus_done_ && !list_->getChildren().empty()) {
        focus_done_ = true;
        brls::Application::giveFocus(list_->getChildren().front());
    }
}

}  // namespace anime
