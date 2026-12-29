#pragma once

#include <borealis.hpp>
#include <memory>
#include <string>

#include "anime/anime_catalog_service.hpp"

namespace anime {

class AnimeProfileActivity : public brls::Activity {
public:
    AnimeProfileActivity();
    ~AnimeProfileActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    bool logged_in_ = false;
    bool busy_ = false;
    std::string login_;
    std::string password_;
    std::shared_ptr<bool> alive_;

    brls::Box *login_box_ = nullptr;
    brls::Box *account_box_ = nullptr;
    brls::Button *login_btn_ = nullptr;
    brls::Button *password_btn_ = nullptr;
    brls::Label *status_label_ = nullptr;
    brls::Label *profile_label_ = nullptr;
    brls::Button *signin_btn_ = nullptr;
    brls::Button *logout_btn_ = nullptr;

    void update_ui();
    void open_login_input();
    void open_password_input();
    void do_login();
    void open_list(const std::string &title, int status);
};

}  // namespace anime
