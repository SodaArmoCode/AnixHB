#pragma once

#include <borealis.hpp>
#include <string>
#include <vector>

#include "anime/anime_catalog_service.hpp"

namespace anime {

class AnimeSearchTab : public brls::Tab {
public:
    AnimeSearchTab();
    ~AnimeSearchTab() override = default;

    void onContentAvailable() override;
    brls::View *getDefaultFocus() override;

private:
    void do_search();
    void open_anime(size_t index);

    brls::EditText *search_box = nullptr;
    brls::Box *list_box = nullptr;
    brls::Label *status_label = nullptr;
    brls::ProgressSpinner *spinner = nullptr;

    std::string last_query_;
    std::vector<AnimeRelease> results_;
};

}  // namespace anime
