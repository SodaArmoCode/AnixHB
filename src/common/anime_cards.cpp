#include "anime/anime_cards.hpp"

#include "activity/anime_detail_activity.hpp"
#include "newpipe/http_client.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace anime {

namespace {

constexpr int kColumns = 5;
constexpr float kCardWidth = 204;
constexpr float kCardHeight = 342;
constexpr float kImageWidth = 188;
constexpr float kImageHeight = 260;

const brls::ButtonStyle kCardStyle = {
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

// ---- Poster download cache ----

std::mutex &poster_mutex() {
    static std::mutex m;
    return m;
}

std::map<std::string, std::string> &poster_cache() {
    static std::map<std::string, std::string> cache;
    return cache;
}

bool poster_cache_get(const std::string &url, std::string *out) {
    std::lock_guard<std::mutex> lock(poster_mutex());
    auto it = poster_cache().find(url);
    if (it == poster_cache().end()) return false;
    *out = it->second;
    return true;
}

void poster_cache_put(const std::string &url, const std::string &data) {
    std::lock_guard<std::mutex> lock(poster_mutex());
    if (poster_cache().size() >= 120) poster_cache().clear();
    poster_cache()[url] = data;
}

void load_poster(const std::string &url, brls::Image *image, std::shared_ptr<bool> alive) {
    if (url.empty()) return;

    std::string cached;
    if (poster_cache_get(url, &cached)) {
        image->setImageFromMem((const unsigned char *)cached.data(), (int)cached.size());
        return;
    }

    brls::async([url, image, alive]() {
        newpipe::HttpsHttpClient client;
        auto data = client.get(url, {});
        if (!data.has_value() || data->empty()) {
            newpipe::logf("anime: poster download failed %s", url.c_str());
            return;
        }
        poster_cache_put(url, *data);
        brls::sync([url, image, alive, data]() {
            if (!alive || !*alive) return;
            image->setImageFromMem((const unsigned char *)data->data(), (int)data->size());
        });
    });
}

const brls::ButtonStyle kRelatedStyle = {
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

std::string release_title(const AnimeRelease &r) {
    return r.title_ru.empty() ? r.title_original : r.title_ru;
}

}  // namespace

void load_poster_image(const std::string &url, brls::Image *image, std::shared_ptr<bool> alive) {
    load_poster(url, image, alive);
}

void FadeInAnimator::animate(brls::View *view, int index, std::shared_ptr<bool> alive) {
    if (!view) return;
    view->setAlpha(0.0f);
    view->setTranslationY(22.0f);

    auto anim = std::make_shared<brls::Animatable>(0.0f);
    anim->reset(0.0f);
    // Stagger the start with a 0 -> 0 step instead of brls::delay, so the
    // animation starts right away and always ticks.
    int delay_ms = (index < 0 ? 0 : (index > 14 ? 14 : index)) * 40;
    if (delay_ms > 0) anim->addStep(0.0f, delay_ms);
    anim->addStep(1.0f, 320, brls::EasingFunction::quadraticOut);
    brls::Animatable *anim_ptr = anim.get();
    anim->setTickCallback([view, alive, anim_ptr]() {
        if (!alive || !*alive) return;
        float v = anim_ptr->getValue();
        view->setAlpha(v);
        view->setTranslationY((1.0f - v) * 22.0f);
    });
    anim->setEndCallback([view, alive, index](bool finished) {
        if (!alive || !*alive) return;
        if (!finished) return;
        newpipe::logf("anime_cards: fadein done index=%d", index);
        view->setAlpha(1.0f);
        view->setTranslationY(0.0f);
    });
    newpipe::logf("anime_cards: fadein start index=%d delay=%d", index, delay_ms);
    anims_.push_back(anim);
    anim->start();
}

void FadeInAnimator::clear() {
    for (auto &anim : anims_) {
        if (anim) anim->stop();
    }
    anims_.clear();
}

brls::View *build_related_card(const AnimeRelease &rel, std::shared_ptr<bool> alive) {
    auto *card = new brls::Button();
    card->setStyle(&kRelatedStyle);
    card->setAxis(brls::Axis::ROW);
    card->setAlignItems(brls::AlignItems::FLEX_START);
    card->setJustifyContent(brls::JustifyContent::FLEX_START);
    card->setPadding(12, 12, 12, 12);
    card->setWidth(1100);
    card->setHeight(240);
    card->setCornerRadius(12);
    card->setHighlightCornerRadius(12);
    card->setMarginBottom(12);
    if (auto *lbl = dynamic_cast<brls::Label *>(card->getView("brls/button/label"))) {
        lbl->setVisibility(brls::Visibility::GONE);
    }

    auto *poster_col = new brls::Box(brls::Axis::COLUMN);
    poster_col->setAlignItems(brls::AlignItems::CENTER);
    poster_col->setWidth(144);
    card->addView(poster_col);

    auto *poster = new brls::Image();
    poster->setDimensions(138, 194);
    poster->setScalingType(brls::ImageScalingType::FILL);
    poster->setCornerRadius(8);
    poster->setBackgroundColor(nvgRGB(28, 28, 28));
    poster_col->addView(poster);
    load_poster(rel.poster_url, poster, alive);

    if (rel.is_viewed) {
        auto *watched = new brls::Label();
        watched->setText("просмотрено");
        watched->setFontSize(14);
        watched->setTextColor(nvgRGB(62, 166, 255));
        watched->setMarginTop(4);
        poster_col->addView(watched);
    }

    auto *info = new brls::Box(brls::Axis::COLUMN);
    info->setGrow(1);
    info->setMarginLeft(18);
    info->setAlignItems(brls::AlignItems::FLEX_START);
    card->addView(info);

    auto *rel_title = new brls::Label();
    rel_title->setText(release_title(rel));
    rel_title->setFontSize(21);
    rel_title->setSingleLine(true);
    rel_title->setWidth(900);
    info->addView(rel_title);

    if (!rel.title_original.empty() && rel.title_original != rel.title_ru) {
        auto *orig = new brls::Label();
        orig->setText(rel.title_original);
        orig->setFontSize(15);
        orig->setSingleLine(true);
        orig->setWidth(900);
        orig->setTextColor(nvgRGB(150, 150, 150));
        info->addView(orig);
    }

    // Meta line: grade • votes • year • country • status • duration.
    std::string meta;
    if (rel.grade > 0.0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f", rel.grade);
        meta += buf;
        if (rel.votes > 0) meta += " • " + std::to_string(rel.votes);
    }
    auto append_meta = [&meta](const std::string &s) {
        if (s.empty()) return;
        if (!meta.empty()) meta += " • ";
        meta += s;
    };
    append_meta(rel.year);
    append_meta(rel.country);
    append_meta(rel.status_name.empty() ? rel.category : rel.status_name);
    if (rel.duration > 0) append_meta(std::to_string(rel.duration) + " мин");
    if (rel.episodes_total > 0) append_meta(std::to_string(rel.episodes_total) + " эп.");
    if (!meta.empty()) {
        auto *meta_lbl = new brls::Label();
        meta_lbl->setText(meta);
        meta_lbl->setFontSize(15);
        meta_lbl->setSingleLine(true);
        meta_lbl->setWidth(900);
        meta_lbl->setTextColor(nvgRGB(175, 175, 175));
        meta_lbl->setMarginTop(2);
        info->addView(meta_lbl);
    }

    if (!rel.description.empty()) {
        auto *desc = new brls::Label();
        desc->setText(rel.description);
        desc->setFontSize(15);
        desc->setWidth(900);
        desc->setHeight(60);
        desc->setMarginTop(4);
        desc->setAutoAnimate(false);
        desc->setTextColor(nvgRGB(170, 170, 170));
        info->addView(desc);
    }

    auto *details = new brls::Box(brls::Axis::COLUMN);
    details->setWidth(900);
    details->setBackgroundColor(nvgRGB(24, 24, 24));
    details->setCornerRadius(8);
    details->setPadding(6, 10, 6, 10);
    details->setMarginTop(6);
    details->setAlignItems(brls::AlignItems::FLEX_START);
    info->addView(details);

    auto add_detail = [details](const std::string &text) {
        if (text.empty()) return;
        auto *lbl = new brls::Label();
        lbl->setText(text);
        lbl->setFontSize(14);
        lbl->setSingleLine(true);
        lbl->setWidth(880);
        lbl->setTextColor(nvgRGB(170, 170, 170));
        lbl->setMarginBottom(2);
        details->addView(lbl);
    };
    auto join2 = [](const std::string &a, const std::string &b) {
        if (a.empty()) return b;
        if (b.empty()) return a;
        return a + ", " + b;
    };
    if (!rel.category.empty()) add_detail("Тип: " + rel.category);
    if (!rel.source.empty()) add_detail("Источник: " + rel.source);
    if (!rel.studio.empty()) add_detail("Студия: " + rel.studio);
    if (!rel.author.empty() || !rel.director.empty()) {
        std::string authors;
        if (!rel.author.empty()) authors += "автор: " + rel.author;
        authors = join2(authors, rel.director.empty() ? "" : "режиссёр: " + rel.director);
        add_detail(authors);
    }
    if (!rel.genres.empty()) add_detail("Жанры: " + rel.genres);

    AnimeRelease copy = rel;
    card->registerClickAction([copy, alive](brls::View *) {
        if (!alive || !*alive) return true;
        brls::Application::pushActivity(new AnimeDetailActivity(copy),
                                        brls::TransitionAnimation::NONE);
        return true;
    });

    return card;
}

AnimeCardGrid::AnimeCardGrid(brls::Box *parent, std::shared_ptr<bool> alive)
    : parent_(parent), alive_(std::move(alive)) {}

void AnimeCardGrid::clear() {
    animator_.clear();
    if (parent_) parent_->clearViews();
    row_ = nullptr;
    cols_in_row_ = 0;
    count_ = 0;
    first_new_ = nullptr;
}

void AnimeCardGrid::add(const std::vector<AnimeRelease> &items) {
    first_new_ = nullptr;
    for (const auto &r : items) add_card(r);
    if (parent_) parent_->invalidate();
}

void AnimeCardGrid::add_card(const AnimeRelease &release) {
    if (!parent_) return;
    if (!row_ || cols_in_row_ >= kColumns) {
        row_ = new brls::Box(brls::Axis::ROW);
        row_->setAlignItems(brls::AlignItems::FLEX_START);
        row_->setJustifyContent(brls::JustifyContent::FLEX_START);
        row_->setMarginBottom(10);
        parent_->addView(row_);
        cols_in_row_ = 0;
    }

    auto *btn = new brls::Button();
    btn->setStyle(&kCardStyle);
    btn->setAxis(brls::Axis::COLUMN);
    btn->setAlignItems(brls::AlignItems::CENTER);
    btn->setJustifyContent(brls::JustifyContent::FLEX_START);
    btn->setPadding(8, 8, 8, 8);
    btn->setDimensions(kCardWidth, kCardHeight);
    btn->setMarginRight(6);
    btn->setMarginLeft(6);
    btn->setCornerRadius(10);
    if (auto *lbl = dynamic_cast<brls::Label *>(btn->getView("brls/button/label"))) {
        lbl->setVisibility(brls::Visibility::GONE);
    }

    auto *image = new brls::Image();
    image->setDimensions(kImageWidth, kImageHeight);
    image->setScalingType(brls::ImageScalingType::FILL);
    image->setCornerRadius(8);
    image->setBackgroundColor(nvgRGB(28, 28, 28));
    btn->addView(image);
    load_poster(release.poster_url, image, alive_);

    std::string title = release.title_ru.empty() ? release.title_original : release.title_ru;
    auto *title_label = new brls::Label();
    title_label->setText(title);
    title_label->setFontSize(15);
    title_label->setWidth(kImageWidth);
    title_label->setHeight(42);
    title_label->setMarginTop(6);
    title_label->setHorizontalAlign(brls::HorizontalAlign::LEFT);
    title_label->setVerticalAlign(brls::VerticalAlign::TOP);
    title_label->setLineHeight(18);
    title_label->setTextColor(nvgRGB(241, 241, 241));
    title_label->setAutoAnimate(false);
    btn->addView(title_label);

    std::string meta;
    if (!release.year.empty()) meta += release.year;
    if (release.episodes_total > 0) {
        if (!meta.empty()) meta += " • ";
        meta += std::to_string(release.episodes_total) + " сер.";
    } else if (!release.genres.empty()) {
        if (!meta.empty()) meta += " • ";
        meta += release.genres.substr(0, 16);
    }
    if (release.grade > 0.0) {
        if (!meta.empty()) meta += " • ";
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%.2f", release.grade);
        meta += buf;
    }
    auto *meta_label = new brls::Label();
    meta_label->setText(meta);
    meta_label->setFontSize(13);
    meta_label->setSingleLine(true);
    meta_label->setWidth(kImageWidth);
    meta_label->setMarginTop(2);
    meta_label->setHorizontalAlign(brls::HorizontalAlign::LEFT);
    meta_label->setTextColor(nvgRGB(160, 160, 160));
    btn->addView(meta_label);

    AnimeRelease copy = release;
    auto alive = alive_;
    btn->registerClickAction([copy, alive](brls::View *) {
        if (!alive || !*alive) return true;
        brls::Application::pushActivity(new AnimeDetailActivity(copy),
                                        brls::TransitionAnimation::NONE);
        return true;
    });

    row_->addView(btn);
    animator_.animate(btn, (int)count_, alive_);
    cols_in_row_++;
    count_++;
    if (!first_new_) first_new_ = btn;
}

}  // namespace anime
