#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

#include "anime/anime_cards.hpp"
#include "anime/anime_catalog_service.hpp"

namespace anime {

struct SkipPrefetch;

// Saved "Смотреть" screen state. It is restored after the player exits, so the
// app returns to the episode list instead of the intro and main screen.
struct WatchReturnState {
    AnimeRelease release;
    std::vector<AnimeDubType> dub_types;
    std::vector<AnimeSource> sources;
    std::vector<AnimeEpisode> episodes;
    int dub_sel = -1;
    int source_sel = -1;
    int step = 2;             // 0 dub, 1 source, 2 episodes
    int autoplay_position = 0;  // > 0: start this episode at once
};

void save_watch_return_state(const WatchReturnState &state);
bool take_watch_return_state(WatchReturnState *out);
// Set the episode to auto-play in the saved state (0 clears it).
void set_watch_return_autoplay(int position);

// "Смотреть" screen: step by step selection.
// 1. dub types -> 2. sources -> 3. episodes -> player.
// Every step loads its list only after the previous choice.
class AnimeWatchActivity : public brls::Activity {
public:
    explicit AnimeWatchActivity(AnimeRelease release);
    explicit AnimeWatchActivity(WatchReturnState state);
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
    std::shared_ptr<SkipPrefetch> prefetch_;
    bool restored_ = false;
    int autoplay_position_ = 0;

    brls::Label *step_label_ = nullptr;
    brls::Label *status_label_ = nullptr;
    brls::Box *list_box_ = nullptr;

    void rebuild_content(bool focus_first = true);
    void go_back();
    void load_dub_types();
    void load_sources(int type_index);
    void load_episodes(int source_index);
    void play_episode(const AnimeEpisode &ep);
    void open_player(const AnimeStream &stream, const AnimeEpisode &ep,
                     const std::shared_ptr<SkipPrefetch> &prefetch);
    std::shared_ptr<SkipPrefetch> start_skip_prefetch(const AnimeEpisode &ep);
    void cancel_prefetch();
};

}  // namespace anime
