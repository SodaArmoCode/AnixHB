#pragma once

#include <borealis.hpp>
#include <string>
#include <vector>

#include "anime/anime_catalog_service.hpp"

namespace anime {

class AnimeCatalogTab : public brls::Tab {
public:
    AnimeCatalogTab();
    ~AnimeCatalogTab() override = default;

    void onContentAvailable() override;
    brls::View *getDefaultFocus() override;

private:
    void rebuild_list();
    void setup_card(brls::View *card, size_t index);
    void open_anime(size_t index);

    brls::ScrollingFrame *scroll = nullptr;
    brls::Box *list_box = nullptr;
    brls::Label *status_label = nullptr;
    brls::ProgressSpinner *spinner = nullptr;

    std::vector<AnimeRelease> releases_;
};

}  // namespace anime
