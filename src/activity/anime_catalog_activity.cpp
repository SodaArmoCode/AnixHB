#include "activity/anime_catalog_activity.hpp"

#include "anime/anime_catalog_service.hpp"
#include "activity/anime_detail_activity.hpp"
#include "newpipe/exit_dialog.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

namespace anime {

namespace {

struct Option {
    int value;
    const char *label;
};

const Option kSortOptions[] = {
    { 3, "по популярности ↓" },
    { 1, "по оценке ↓" },
    { 2, "по году ↓" },
    { 0, "по дате обновления ↓" },
    { 7, "по популярности ↑" },
    { 5, "по оценке ↑" },
    { 6, "по году ↑" },
    { 4, "по дате обновления ↑" },
};

const Option kStatusOptions[] = {
    { 0, "Любой" },
    { 1, "Вышел" },
    { 2, "Выходит" },
    { 3, "Анонс" },
};

const Option kTypeOptions[] = {
    { 0, "Любой" },
    { 1, "Сериал" },
    { 2, "Фильм" },
    { 3, "OVA" },
    { 6, "Спецвыпуск" },
};

const Option kYearOptions[] = {
    { 0, "Любой" },    { 2026, "2026" }, { 2025, "2025" }, { 2024, "2024" },
    { 2023, "2023" },  { 2022, "2022" }, { 2021, "2021" }, { 2020, "2020" },
    { 2019, "2019" },  { 2018, "2018" }, { 2017, "2017" }, { 2016, "2016" },
    { 2015, "2015" },
};

template <size_t N>
const Option *find_option(const Option (&options)[N], int value) {
    for (size_t i = 0; i < N; i++) {
        if (options[i].value == value) return &options[i];
    }
    return &options[0];
}

template <size_t N>
int next_value(const Option (&options)[N], int value) {
    for (size_t i = 0; i < N; i++) {
        if (options[i].value == value) return options[(i + 1) % N].value;
    }
    return options[0].value;
}

}  // namespace

AnimeCatalogActivity::AnimeCatalogActivity() : alive_(std::make_shared<bool>(true)) {}

AnimeCatalogActivity::~AnimeCatalogActivity() {
    if (alive_) *alive_ = false;
}

brls::View *AnimeCatalogActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(44, 80, 44, 80);
    root->setAlignItems(brls::AlignItems::FLEX_START);

    auto *title = new brls::Label();
    title->setText("Каталог аниме");
    title->setFontSize(38);
    title->setMarginBottom(10);
    root->addView(title);

    // Filter controls: each button cycles through its options and reloads page 0.
    auto *filters = new brls::Box(brls::Axis::COLUMN);
    filters->setMarginBottom(8);

    auto *row1 = new brls::Box(brls::Axis::ROW);
    row1->setMarginBottom(6);
    auto *row2 = new brls::Box(brls::Axis::ROW);

    auto make_filter_button = [this](brls::Box *row, brls::Button **out_btn) {
        auto *btn = new brls::Button();
        btn->setFontSize(19);
        btn->setWidth(500);
        btn->setHeight(46);
        btn->setMarginRight(12);
        btn->setMarginBottom(6);
        row->addView(btn);
        *out_btn = btn;
    };

    make_filter_button(row1, &sort_btn_);
    make_filter_button(row1, &status_btn_);
    make_filter_button(row2, &type_btn_);
    make_filter_button(row2, &year_btn_);
    filters->addView(row1);
    filters->addView(row2);
    root->addView(filters);

    // Wire each button to its own option list.
    sort_btn_->registerClickAction([this](brls::View *) {
        filter_.sort = next_value(kSortOptions, filter_.sort);
        on_filter_changed();
        return true;
    });
    status_btn_->registerClickAction([this](brls::View *) {
        filter_.status_id = next_value(kStatusOptions, filter_.status_id);
        on_filter_changed();
        return true;
    });
    type_btn_->registerClickAction([this](brls::View *) {
        filter_.category_id = next_value(kTypeOptions, filter_.category_id);
        on_filter_changed();
        return true;
    });
    year_btn_->registerClickAction([this](brls::View *) {
        filter_.year = next_value(kYearOptions, filter_.year);
        on_filter_changed();
        return true;
    });
    update_filter_labels();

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

void AnimeCatalogActivity::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [](brls::View *) {
                             brls::Application::popActivity(brls::TransitionAnimation::NONE);
                             return true;
                         });

    newpipe::register_exit_dialog(this);

    newpipe::log_line("anime_catalog_activity: content available");
    load_page(false);
}

void AnimeCatalogActivity::update_filter_labels() {
    if (sort_btn_) sort_btn_->setText(std::string("Сортировка: ") + find_option(kSortOptions, filter_.sort)->label);
    if (status_btn_) status_btn_->setText(std::string("Статус: ") + find_option(kStatusOptions, filter_.status_id)->label);
    if (type_btn_) type_btn_->setText(std::string("Тип: ") + find_option(kTypeOptions, filter_.category_id)->label);
    if (year_btn_) year_btn_->setText(std::string("Год: ") + find_option(kYearOptions, filter_.year)->label);
}

void AnimeCatalogActivity::on_filter_changed() {
    update_filter_labels();
    if (loading_) return;
    load_page(false);
}

void AnimeCatalogActivity::load_page(bool next_page) {
    if (loading_) return;
    loading_ = true;
    if (status_label_) status_label_->setText("Загрузка...");

    auto alive = alive_;
    int request_page = next_page ? page_ + 1 : 0;
    AnimeFilter filter = filter_;
    newpipe::logf("anime: filter page=%d sort=%d status=%d category=%d year=%d", request_page,
                  filter.sort, filter.status_id, filter.category_id, filter.year);

    brls::async([this, alive, request_page, next_page, filter]() {
        std::vector<AnimeRelease> out;
        int total_pages = 0;
        int total_count = 0;
        Error e = filter_releases(filter, request_page, &out, &total_pages, &total_count);
        brls::sync([this, alive, e, out, request_page, next_page, total_pages, total_count]() {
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
            total_pages_ = total_pages;
            grid_->add(out);
            if (!next_page && grid_->first_new_card()) {
                brls::Application::giveFocus(grid_->first_new_card());
            }
            // The API does not report page counts reliably, so more pages exist
            // as long as the last request returned something.
            const bool has_more = !out.empty();
            if (more_btn_) {
                more_btn_->setVisibility(has_more ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
            }
            if (status_label_) {
                if (out.empty() && page_ == 0) {
                    status_label_->setText("Ничего не найдено");
                } else {
                    status_label_->setText("Загружено: " + std::to_string(grid_->card_count()));
                }
            }
        });
    });
}


}  // namespace anime
