#include "activity/anime_search_activity.hpp"

#include "anime/anime_catalog_service.hpp"
#include "activity/anime_detail_activity.hpp"
#include "newpipe/exit_dialog.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

namespace anime {

AnimeSearchActivity::AnimeSearchActivity() : alive_(std::make_shared<bool>(true)) {}

AnimeSearchActivity::~AnimeSearchActivity() {
    if (alive_) *alive_ = false;
}

brls::View *AnimeSearchActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(44, 80, 44, 80);
    root->setAlignItems(brls::AlignItems::FLEX_START);

    auto *title = new brls::Label();
    title->setText("Поиск аниме");
    title->setFontSize(38);
    title->setMarginBottom(10);
    root->addView(title);

    query_label_ = new brls::Label();
    query_label_->setText("Запрос не введён");
    query_label_->setFontSize(22);
    query_label_->setTextColor(nvgRGB(160, 160, 160));
    query_label_->setMarginBottom(14);
    root->addView(query_label_);

    auto *search_btn = new brls::Button();
    search_btn->setStyle(&brls::BUTTONSTYLE_PRIMARY);
    search_btn->setText("Ввести запрос");
    search_btn->setFontSize(24);
    search_btn->setDimensions(420, 60);
    search_btn->setMarginBottom(14);
    search_btn->registerClickAction([this](brls::View *) {
        open_search_input();
        return true;
    });
    root->addView(search_btn);

    status_label_ = new brls::Label();
    status_label_->setText("");
    status_label_->setFontSize(20);
    status_label_->setTextColor(nvgRGB(160, 160, 160));
    status_label_->setMarginBottom(8);
    root->addView(status_label_);

    auto *scroll = new brls::ScrollingFrame();
    scroll_ = scroll;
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
        if (!query_.empty()) run_search(query_, true);
        return true;
    });
    results_box_->addView(more_btn_);

    scroll->setContentView(results_box_);
    root->addView(scroll);

    return root;
}

void AnimeSearchActivity::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [](brls::View *) {
                             brls::Application::popActivity(brls::TransitionAnimation::NONE);
                             return true;
                         });

    newpipe::register_exit_dialog(this);

    newpipe::log_line("anime_search_activity: content available");
}

void AnimeSearchActivity::open_search_input() {
    auto alive = alive_;
    brls::Application::getImeManager()->openForText(
        [this, alive](std::string text) {
            if (!alive || !*alive) return;
            if (text.empty()) return;
            query_ = text;
            if (query_label_) query_label_->setText("Запрос: " + query_);
            run_search(query_, false);
        },
        "Поиск аниме", "Введите название", 128, query_);
}

void AnimeSearchActivity::run_search(const std::string &query, bool next_page) {
    if (loading_) return;
    loading_ = true;
    if (status_label_) status_label_->setText("Загрузка...");

    auto alive = alive_;
    int request_page = next_page ? page_ + 1 : 0;
    newpipe::logf("anime: search query=%s page=%d", query.c_str(), request_page);

    brls::async([this, alive, query, request_page, next_page]() {
        std::vector<AnimeRelease> out;
        Error e = search(query, request_page, &out);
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
            if (scroll_) scroll_->setContentOffsetY(0, false);
            grid_->add(out);
            if (!next_page && grid_->first_new_card()) {
                brls::Application::giveFocus(grid_->first_new_card());
            }
            has_more_ = !out.empty();
            if (more_btn_) {
                more_btn_->setVisibility(has_more_ ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
            }
            if (status_label_) {
                if (out.empty() && page_ == 0) {
                    status_label_->setText("Ничего не найдено");
                } else {
                    status_label_->setText("Найдено: " + std::to_string(grid_->card_count()));
                }
            }
        });
    });
}


}  // namespace anime
