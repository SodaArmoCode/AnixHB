#include "activity/anime_detail_activity.hpp"

#include "activity/anime_related_activity.hpp"
#include "activity/anime_watch_activity.hpp"
#include "anime/anime_cards.hpp"
#include "newpipe/exit_dialog.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

#include <cstdio>

namespace anime {

namespace {

constexpr int kRelatedPreviewCount = 3;

const brls::ButtonStyle kPlayStyle = {
    .shadowType              = brls::ShadowType::GENERIC,
    .hideHighlightBackground = false,
    .highlightPadding        = "",
    .borderThickness         = "",
    .enabledBackgroundColor  = "color/anime_play",
    .enabledLabelColor       = "brls/text",
    .enabledBorderColor      = "",
    .disabledBackgroundColor = "brls/button/default_disabled_background",
    .disabledLabelColor      = "brls/button/default_disabled_text",
    .disabledBorderColor     = "",
};

const brls::ButtonStyle kMoreStyle = {
    .shadowType              = brls::ShadowType::GENERIC,
    .hideHighlightBackground = false,
    .highlightPadding        = "",
    .borderThickness         = "",
    .enabledBackgroundColor  = "color/anime_card",
    .enabledLabelColor       = "brls/text",
    .enabledBorderColor      = "",
    .disabledBackgroundColor = "brls/button/default_disabled_background",
    .disabledLabelColor      = "brls/button/default_disabled_text",
    .disabledBorderColor     = "",
};

std::string age_rating_text(int v) {
    switch (v) {
        case 1: return "6+";
        case 2: return "12+";
        case 3: return "14+";
        case 4: return "16+";
        case 5: return "18+";
        default: return "";
    }
}

std::string release_title(const AnimeRelease &r) {
    return r.title_ru.empty() ? r.title_original : r.title_ru;
}

// Number of UTF-8 code points in a string.
size_t utf8_length(const std::string &s) {
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) n++;
    }
    return n;
}

// First `chars` UTF-8 code points of a string.
std::string utf8_prefix(const std::string &s, size_t chars) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); i++) {
        if (((unsigned char)s[i] & 0xC0) != 0x80) {
            if (n >= chars) return s.substr(0, i);
            n++;
        }
    }
    return s;
}

}  // namespace

AnimeDetailActivity::AnimeDetailActivity(AnimeRelease release)
    : release_(std::move(release)), alive_(std::make_shared<bool>(true)) {}

AnimeDetailActivity::~AnimeDetailActivity() {
    if (alive_) *alive_ = false;
    related_anim_.clear();
    title_anim_.stop();
}

brls::View *AnimeDetailActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(24, 60, 0, 60);
    root->setAlignItems(brls::AlignItems::FLEX_START);

    status_label_ = new brls::Label();
    status_label_->setText("");
    status_label_->setFontSize(18);
    status_label_->setTextColor(nvgRGB(160, 160, 160));
    status_label_->setMarginBottom(6);
    root->addView(status_label_);

    auto *scroll = new brls::ScrollingFrame();
    scroll_ = scroll;
    scroll->setGrow(1);
    scroll->setWidthPercentage(100);

    content_ = new brls::Box(brls::Axis::COLUMN);
    content_->setWidthPercentage(100);
    content_->setAlignItems(brls::AlignItems::FLEX_START);
    content_->setPaddingRight(20);
    content_->setPaddingBottom(60);
    scroll->setContentView(content_);
    root->addView(scroll);

    hero_ = new brls::Box(brls::Axis::ROW);
    hero_->setWidthPercentage(100);
    hero_->setAlignItems(brls::AlignItems::FLEX_START);
    hero_->setMarginBottom(18);
    content_->addView(hero_);

    related_header_ = new brls::Label();
    related_header_->setText("Связанные релизы");
    related_header_->setFontSize(26);
    related_header_->setMarginTop(14);
    related_header_->setMarginBottom(10);
    related_header_->setVisibility(brls::Visibility::GONE);
    content_->addView(related_header_);

    related_box_ = new brls::Box(brls::Axis::COLUMN);
    related_box_->setWidthPercentage(100);
    related_box_->setAlignItems(brls::AlignItems::FLEX_START);
    content_->addView(related_box_);

    rebuild_hero();

    return root;
}

void AnimeDetailActivity::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [](brls::View *) {
                             brls::Application::popActivity(brls::TransitionAnimation::NONE);
                             return true;
                         });

    newpipe::register_exit_dialog(this);

    newpipe::logf("anime_detail_activity: content available release=%lld", (long long)release_.id);
    load_release_info();
}

void AnimeDetailActivity::load_release_info() {
    if (status_label_) status_label_->setText("Загрузка...");
    auto alive = alive_;
    int64_t rid = release_.id;
    brls::async([this, alive, rid]() {
        AnimeRelease full;
        std::vector<AnimeRelease> related;
        Error e = get_release_full(rid, &full, &related);
        brls::sync([this, alive, e, full, related]() mutable {
            if (!alive || !*alive) return;
            newpipe::logf("anime: get_release_full error=%d related=%zu", (int)e, related.size());
            if (e != Error::Ok) {
                if (status_label_) status_label_->setText(std::string("Ошибка: ") + error_text(e));
                return;
            }
            // Keep the list fields if the detail response leaves them empty.
            if (full.title_ru.empty()) full.title_ru = release_.title_ru;
            if (full.title_original.empty()) full.title_original = release_.title_original;
            if (full.description.empty()) full.description = release_.description;
            if (full.year.empty()) full.year = release_.year;
            if (full.poster_url.empty()) full.poster_url = release_.poster_url;
            if (full.genres.empty()) full.genres = release_.genres;
            if (full.episodes_total == 0) full.episodes_total = release_.episodes_total;
            if (full.grade <= 0.0) full.grade = release_.grade;
            release_ = full;
            related_ = related;
            if (status_label_) {
                status_label_->setText(related_.empty() ? "Связанных релизов нет" : "");
            }
            rebuild_hero();
            rebuild_related();
        });
    });
}

void AnimeDetailActivity::start_title_typewriter(const std::string &text) {
    if (!title_label_) return;
    size_t len = utf8_length(text);
    if (len == 0) {
        title_label_->setText(text);
        return;
    }

    title_anim_.stop();
    title_anim_.reset(0.0f);
    int duration = (int)len * 32;
    if (duration < 350) duration = 350;
    if (duration > 1600) duration = 1600;
    title_anim_.addStep(1.0f, duration, brls::EasingFunction::quadraticOut);
    title_label_->setText("");

    auto alive = alive_;
    std::string full = text;
    title_anim_.setTickCallback([this, alive, full, len]() {
        if (!alive || !*alive || !title_label_) return;
        float v = title_anim_.getValue();
        size_t shown = (size_t)(v * (float)len + 0.0001f);
        if (shown >= len) title_label_->setText(full);
        else title_label_->setText(utf8_prefix(full, shown));
    });
    title_anim_.start();
}

void AnimeDetailActivity::rebuild_hero() {
    if (!hero_) return;
    bool had_focus = play_btn_ && brls::Application::getCurrentFocus() == play_btn_;
    title_anim_.stop();
    title_label_ = nullptr;
    hero_->clearViews();
    play_btn_ = nullptr;

    auto *left = new brls::Box(brls::Axis::COLUMN);
    left->setAlignItems(brls::AlignItems::CENTER);
    left->setWidth(270);
    hero_->addView(left);

    auto *poster = new brls::Image();
    poster->setDimensions(260, 370);
    poster->setScalingType(brls::ImageScalingType::FILL);
    poster->setCornerRadius(12);
    poster->setBackgroundColor(nvgRGB(28, 28, 28));
    left->addView(poster);
    load_poster_image(release_.poster_url, poster, alive_);

    auto *play = new brls::Button();
    play_btn_ = play;
    play->setStyle(&kPlayStyle);
    play->setFontSize(22);
    play->setDimensions(260, 56);
    play->setMarginTop(14);
    play->setCornerRadius(28);
    play->setHighlightCornerRadius(28);
    play->setText("Смотреть");
    left->addView(play);
    play->registerClickAction([this](brls::View *) {
        auto alive = alive_;
        if (!alive || !*alive) return true;
        brls::Application::pushActivity(new AnimeWatchActivity(release_),
                                        brls::TransitionAnimation::NONE);
        return true;
    });

    auto *right = new brls::Box(brls::Axis::COLUMN);
    right->setGrow(1);
    right->setMarginLeft(28);
    right->setAlignItems(brls::AlignItems::FLEX_START);
    hero_->addView(right);

    auto *title = new brls::Label();
    title->setText(release_title(release_));
    title->setFontSize(34);
    title->setMarginBottom(4);
    right->addView(title);
    title_label_ = title;
    start_title_typewriter(release_title(release_));

    // Original title + age rating pill.
    std::string age = age_rating_text(release_.age_rating);
    if (!release_.title_original.empty() || !age.empty()) {
        auto *orig_row = new brls::Box(brls::Axis::ROW);
        orig_row->setAlignItems(brls::AlignItems::CENTER);
        orig_row->setMarginBottom(10);
        right->addView(orig_row);

        if (!release_.title_original.empty() && release_.title_original != release_.title_ru) {
            auto *original = new brls::Label();
            original->setText(release_.title_original);
            original->setFontSize(19);
            original->setTextColor(nvgRGB(160, 160, 160));
            orig_row->addView(original);
        }
        if (!age.empty()) {
            auto *pill = new brls::Box(brls::Axis::ROW);
            pill->setBackgroundColor(nvgRGB(229, 57, 53));
            pill->setCornerRadius(5);
            pill->setPadding(2, 8, 2, 8);
            pill->setMarginLeft(10);
            auto *age_lbl = new brls::Label();
            age_lbl->setText(age);
            age_lbl->setFontSize(15);
            age_lbl->setTextColor(nvgRGB(255, 255, 255));
            pill->addView(age_lbl);
            orig_row->addView(pill);
        }
    }

    auto add_line = [right](const std::string &text, bool accent) {
        if (text.empty()) return;
        auto *lbl = new brls::Label();
        lbl->setText(text);
        lbl->setFontSize(18);
        lbl->setTextColor(accent ? nvgRGB(62, 166, 255) : nvgRGB(205, 205, 205));
        lbl->setMarginBottom(4);
        right->addView(lbl);
    };

    std::string line;
    if (!release_.country.empty()) line += release_.country;
    if (!release_.year.empty()) {
        if (!line.empty()) line += ", ";
        line += release_.year + " г.";
    }
    add_line(line, false);

    line.clear();
    if (release_.episodes_total > 0) {
        line = std::to_string(release_.episodes_total) + " эп.";
        if (release_.duration > 0) line += " по ~" + std::to_string(release_.duration) + " мин.";
    }
    add_line(line, false);

    line.clear();
    if (!release_.category.empty()) line += release_.category;
    if (!release_.status_name.empty()) {
        if (!line.empty()) line += ", ";
        line += release_.status_name;
    }
    if (line.empty() && release_.episodes_released > 0)
        line = "Вышло серий: " + std::to_string(release_.episodes_released);
    add_line(line, false);

    line.clear();
    if (!release_.studio.empty()) line += "Студия: " + release_.studio;
    if (!release_.author.empty()) {
        if (!line.empty()) line += ", ";
        line += "автор: " + release_.author;
    }
    if (!release_.director.empty()) {
        if (!line.empty()) line += ", ";
        line += "режиссёр: " + release_.director;
    }
    add_line(line, false);

    if (!release_.source.empty()) add_line("Источник: " + release_.source, false);

    line.clear();
    if (release_.grade > 0.0) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.2f", release_.grade);
        line += "Рейтинг: ";
        line += buf;
        if (release_.votes > 0) line += " (" + std::to_string(release_.votes) + " голосов)";
    }
    add_line(line, false);

    if (!release_.related_name.empty()) add_line("Связанный тайтл: " + release_.related_name, false);

    if (!release_.genres.empty()) add_line(release_.genres, true);

    if (!release_.description.empty()) {
        auto *desc = new brls::Label();
        desc->setText(release_.description);
        desc->setFontSize(17);
        desc->setWidth(800);
        desc->setMarginTop(6);
        desc->setTextColor(nvgRGB(190, 190, 190));
        right->addView(desc);
    }

    hero_->invalidate();
    if (had_focus && play_btn_) brls::Application::giveFocus(play_btn_);
}

void AnimeDetailActivity::rebuild_related() {
    if (!related_box_ || !related_header_) return;
    related_anim_.clear();
    related_box_->clearViews();
    if (related_.empty()) {
        related_header_->setVisibility(brls::Visibility::GONE);
        return;
    }
    related_header_->setVisibility(brls::Visibility::VISIBLE);

    int anim_index = 0;
    size_t shown = 0;
    for (const auto &rel : related_) {
        if (shown >= (size_t)kRelatedPreviewCount) break;
        shown++;
        auto *card = build_related_card(rel, alive_);
        related_box_->addView(card);
        related_anim_.animate(card, anim_index++, alive_);
    }

    const bool has_more = related_.size() > (size_t)kRelatedPreviewCount ||
                          (release_.related_id != 0 && release_.related_count > (int64_t)related_.size());
    if (has_more) {
        auto *more = new brls::Button();
        more->setStyle(&kMoreStyle);
        more->setFontSize(20);
        more->setDimensions(300, 54);
        more->setCornerRadius(12);
        more->setHighlightCornerRadius(12);
        more->setMarginTop(2);
        more->setText("Смотреть все");
        auto all = related_;
        std::string subtitle = release_title(release_);
        int64_t group_id = release_.related_id;
        auto alive = alive_;
        more->registerClickAction([all, subtitle, group_id, alive](brls::View *) {
            if (!alive || !*alive) return true;
            brls::Application::pushActivity(new AnimeRelatedActivity(all, subtitle, group_id),
                                            brls::TransitionAnimation::NONE);
            return true;
        });
        related_box_->addView(more);
        related_anim_.animate(more, anim_index++, alive_);
    }
    related_box_->invalidate();
}

}  // namespace anime
