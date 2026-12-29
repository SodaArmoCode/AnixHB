#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

#include "anime/anime_cards.hpp"
#include "anime/anime_catalog_service.hpp"

namespace anime {

class AnimeSearchActivity : public brls::Activity {
public:
    AnimeSearchActivity();
    ~AnimeSearchActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    brls::Label *query_label_ = nullptr;
    brls::Label *status_label_ = nullptr;
    brls::ScrollingFrame *scroll_ = nullptr;
    brls::Box *results_box_ = nullptr;
    brls::Button *more_btn_ = nullptr;
    std::unique_ptr<AnimeCardGrid> grid_;
    std::shared_ptr<bool> alive_;
    std::string query_;
    int page_ = 0;
    bool loading_ = false;
    bool has_more_ = false;

    void open_search_input();
    void run_search(const std::string &query, bool next_page);
};

}  // namespace anime
