#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>
#include <vector>

#include "anime/anime_cards.hpp"
#include "anime/anime_catalog_service.hpp"

namespace anime {

class AnimeCatalogActivity : public brls::Activity {
public:
    AnimeCatalogActivity();
    ~AnimeCatalogActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    brls::Label *status_label_ = nullptr;
    brls::Box *results_box_ = nullptr;
    brls::Button *more_btn_ = nullptr;
    brls::Button *sort_btn_ = nullptr;
    brls::Button *status_btn_ = nullptr;
    brls::Button *type_btn_ = nullptr;
    brls::Button *year_btn_ = nullptr;
    std::unique_ptr<AnimeCardGrid> grid_;
    std::shared_ptr<bool> alive_;
    AnimeFilter filter_;
    int page_ = 0;
    int total_pages_ = 0;
    bool loading_ = false;

    void load_page(bool next_page);
    void update_filter_labels();
    void on_filter_changed();
};

}  // namespace anime
