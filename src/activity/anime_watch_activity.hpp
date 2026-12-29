#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

#include "anime/anime_cards.hpp"
#include "anime/anime_catalog_service.hpp"

namespace anime {

// "Смотреть" screen: step by step selection.
// 1. dub types -> 2. sources -> 3. episodes -> player.
// Every step loads its list only after the previous choice.
class AnimeWatchActivity : public brls::Activity {
public:
    explicit AnimeWatchActivity(AnimeRelease release);
    ~AnimeWatchActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    enum class Step { Dub, Source, Episode };

    AnimeRelease release_;
    std::vector<AnimeDubType> dub_types_;
    std::vector<AnimeSource> sources_;
    std::vector<AnimeEpisode> episodes_;
    int dub_sel_ = -1;
    int source_sel_ = -1;
    Step step_ = Step::Dub;
    bool loading_ = false;
    bool playing_ = false;
    std::shared_ptr<bool> alive_;
    FadeInAnimator animator_;

    brls::Label *step_label_ = nullptr;
    brls::Label *status_label_ = nullptr;
    brls::Box *list_box_ = nullptr;

    void rebuild_content(bool focus_first = true);
    void go_back();
    void load_dub_types();
    void load_sources(int type_index);
    void load_episodes(int source_index);
    void play_episode(const AnimeEpisode &ep);
    void open_player(const AnimeStream &stream, const AnimeEpisode &ep);
};

}  // namespace anime
