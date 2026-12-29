#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

#include "anime/anime_cards.hpp"
#include "anime/anime_catalog_service.hpp"

namespace anime {

class AnimeDetailActivity : public brls::Activity {
public:
    explicit AnimeDetailActivity(AnimeRelease release);
    ~AnimeDetailActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    AnimeRelease release_;
    std::vector<AnimeRelease> related_;
    std::shared_ptr<bool> alive_;

    brls::Label *status_label_ = nullptr;
    brls::ScrollingFrame *scroll_ = nullptr;
    brls::Box *content_ = nullptr;
    brls::Box *hero_ = nullptr;
    brls::Label *title_label_ = nullptr;
    brls::Label *related_header_ = nullptr;
    brls::Box *related_box_ = nullptr;
    brls::Button *play_btn_ = nullptr;

    FadeInAnimator related_anim_;
    brls::Animatable title_anim_{0.0f};

    void load_release_info();
    void rebuild_hero();
    void rebuild_related();
    void start_title_typewriter(const std::string &text);
};

}  // namespace anime
