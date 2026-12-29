#include "activity/anime_list_activity.hpp"

#include "newpipe/exit_dialog.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

namespace anime {

AnimeListActivity::AnimeListActivity(std::string title, int profile_status)
    : title_(std::move(title)),
      profile_status_(profile_status),
      alive_(std::make_shared<bool>(true)) {}

AnimeListActivity::~AnimeListActivity() {
    if (alive_) *alive_ = false;
}

brls::View *AnimeListActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(44, 80, 44, 80);
    root->setAlignItems(brls::AlignItems::FLEX_START);

    auto *title = new brls::Label();
    title->setText(title_);
    title->setFontSize(38);
    title->setMarginBottom(10);
    root->addView(title);

    status_label_ = new brls::Label();
    status_label_->setText("Загрузка...");
    status_label_->setFontSize(20);
    status_label_->setTextColor(nvgRGB(160, 160, 160));
    status_label_->setMarginBottom(8);
    root->addView(status_label_);

    auto *scroll = new brls::ScrollingFrame();
    scroll->setGrow(1);
    scroll->setWidthPercentage(100);
    scroll->setScrollingBehavior(brls::ScrollingBehavior::CENTERED);

    results_box_ = new brls::Box(brls::Axis::COLUMN);
    results_box_->setWidthPercentage(100);
    results_box_->setAlignItems(brls::AlignItems::FLEX_START);
    results_box_->setPaddingRight(24);

    auto *grid_box = new brls::Box(brls::Axis::COLUMN);
    grid_box->setWidthPercentage(100);
    grid_box->setAlignItems(brls::AlignItems::FLEX_START);
    grid_ = std::make_unique<AnimeCardGrid>(grid_box, alive_);
    results_box_->addView(grid_box);

    more_btn_ = new brls::Button();
    more_btn_->setText("Показать ещё");
    more_btn_->setFontSize(22);
    more_btn_->setDimensions(360, 52);
    more_btn_->setMarginTop(8);
    more_btn_->setVisibility(brls::Visibility::GONE);
    more_btn_->registerClickAction([this](brls::View *) {
        load_page(true);
        return true;
    });
    results_box_->addView(more_btn_);

    scroll->setContentView(results_box_);
    root->addView(scroll);

    return root;
}

void AnimeListActivity::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [](brls::View *) {
                             brls::Application::popActivity(brls::TransitionAnimation::NONE);
                             return true;
                         });

    newpipe::register_exit_dialog(this);

    newpipe::logf("anime_list_activity: content available status=%d", profile_status_);
    load_page(false);
}

void AnimeListActivity::load_page(bool next_page) {
    if (loading_) return;
    loading_ = true;
    if (status_label_) status_label_->setText("Загрузка...");

    auto alive = alive_;
    int request_page = next_page ? page_ + 1 : 0;
    int status = profile_status_;
    newpipe::logf("anime: profile list status=%d page=%d", status, request_page);

    brls::async([this, alive, status, request_page, next_page]() {
        std::vector<AnimeRelease> out;
        Error e = get_profile_list(status, request_page, &out);
        brls::sync([this, alive, e, out, request_page, next_page]() {
            if (!alive || !*alive) return;
            loading_ = false;
            if (e != Error::Ok) {
                if (status_label_) status_label_->setText(std::string("Ошибка: ") + error_text(e));
                return;
            }
            if (!next_page) {
                grid_->clear();
                page_ = 0;
            } else {
                page_ = request_page;
            }
            grid_->add(out);
            if (!next_page && grid_->first_new_card()) {
                brls::Application::giveFocus(grid_->first_new_card());
            }
            const bool has_more = !out.empty();
            if (more_btn_) {
                more_btn_->setVisibility(has_more ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
            }
            if (status_label_) {
                if (out.empty() && page_ == 0) {
                    status_label_->setText("Список пуст");
                } else {
                    status_label_->setText("Тайтлов: " + std::to_string(grid_->card_count()));
                }
            }
        });
    });
}

}  // namespace anime
