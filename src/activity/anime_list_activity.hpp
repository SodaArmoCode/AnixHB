#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>

#include "anime/anime_cards.hpp"
#include "anime/anime_catalog_service.hpp"

namespace anime {

// A profile list (watching / planned / completed / ...) shown as a card grid.
class AnimeListActivity : public brls::Activity {
public:
    AnimeListActivity(std::string title, int profile_status);
    ~AnimeListActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    std::string title_;
    int profile_status_ = 0;
    int page_ = 0;
    bool loading_ = false;
    std::shared_ptr<bool> alive_;

    brls::Label *status_label_ = nullptr;
    brls::Box *results_box_ = nullptr;
    brls::Button *more_btn_ = nullptr;
    std::unique_ptr<AnimeCardGrid> grid_;

    void load_page(bool next_page);
};

}  // namespace anime
