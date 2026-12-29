#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

#include "anime/anime_cards.hpp"
#include "anime/anime_catalog_service.hpp"

namespace anime {

// Full list of related releases of a title.
class AnimeRelatedActivity : public brls::Activity {
public:
    AnimeRelatedActivity(std::vector<AnimeRelease> items, std::string subtitle,
                         int64_t group_id = 0);
    ~AnimeRelatedActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    std::vector<AnimeRelease> items_;
    std::string subtitle_;
    int64_t group_id_ = 0;
    std::shared_ptr<bool> alive_;
    FadeInAnimator animator_;
    brls::Box *list_ = nullptr;
    brls::Label *status_label_ = nullptr;
    bool focus_done_ = false;

    void rebuild_list();
    void load_full_list();
};

}  // namespace anime
