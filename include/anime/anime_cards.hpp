#pragma once

#include <borealis.hpp>
#include <memory>
#include <vector>

#include "anime/anime_catalog_service.hpp"

namespace anime {

// Plays a slide-up + fade-in tween for list items, with a delay per index.
class FadeInAnimator {
public:
    // Animate a view: alpha 0 -> 1 and Y offset 24 -> 0. index sets the stagger delay.
    void animate(brls::View *view, int index, std::shared_ptr<bool> alive);
    // Stop and forget all running animations (call before rebuilding a list).
    void clear();

private:
    std::vector<std::shared_ptr<brls::Animatable>> anims_;
};

// Builds a 5-column grid of poster cards (cover, title, meta) inside a parent box.
class AnimeCardGrid {
public:
    AnimeCardGrid(brls::Box *parent, std::shared_ptr<bool> alive);

    void clear();
    void add(const std::vector<AnimeRelease> &items);

    // First card added since the last add() call (for initial focus).
    brls::Button *first_new_card() const { return first_new_; }
    size_t card_count() const { return count_; }

private:
    brls::Box *parent_ = nullptr;
    brls::Box *row_ = nullptr;
    std::shared_ptr<bool> alive_;
    brls::Button *first_new_ = nullptr;
    int cols_in_row_ = 0;
    size_t count_ = 0;
    FadeInAnimator animator_;

    void add_card(const AnimeRelease &release);
};

// Download (with cache) and show a poster image in an image view.
void load_poster_image(const std::string &url, brls::Image *image, std::shared_ptr<bool> alive);

// Card for the related-releases lists (poster, meta, details). Click opens the title page.
brls::View *build_related_card(const AnimeRelease &release, std::shared_ptr<bool> alive);

}  // namespace anime
