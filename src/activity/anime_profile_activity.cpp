#include "activity/anime_profile_activity.hpp"

#include "activity/anime_list_activity.hpp"
#include "newpipe/exit_dialog.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

namespace anime {

AnimeProfileActivity::AnimeProfileActivity() : alive_(std::make_shared<bool>(true)) {}

AnimeProfileActivity::~AnimeProfileActivity() {
    if (alive_) *alive_ = false;
}

brls::View *AnimeProfileActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setPadding(44, 80, 44, 80);
    root->setAlignItems(brls::AlignItems::FLEX_START);

    auto *title = new brls::Label();
    title->setText("Профиль Anixart");
    title->setFontSize(38);
    title->setMarginBottom(16);
    root->addView(title);

    // ---- Login form ----
    login_box_ = new brls::Box(brls::Axis::COLUMN);
    login_box_->setAlignItems(brls::AlignItems::FLEX_START);

    auto *hint = new brls::Label();
    hint->setText("Войдите в аккаунт Anixart, чтобы видеть свои списки и отмечать просмотр.");
    hint->setFontSize(20);
    hint->setTextColor(nvgRGB(160, 160, 160));
    hint->setMarginBottom(16);
    login_box_->addView(hint);

    login_btn_ = new brls::Button();
    login_btn_->setFontSize(24);
    login_btn_->setDimensions(720, 58);
    login_btn_->setMarginBottom(10);
    login_btn_->registerClickAction([this](brls::View *) {
        open_login_input();
        return true;
    });
    login_box_->addView(login_btn_);

    password_btn_ = new brls::Button();
    password_btn_->setFontSize(24);
    password_btn_->setDimensions(720, 58);
    password_btn_->setMarginBottom(16);
    password_btn_->registerClickAction([this](brls::View *) {
        open_password_input();
        return true;
    });
    login_box_->addView(password_btn_);

    signin_btn_ = new brls::Button();
    signin_btn_->setStyle(&brls::BUTTONSTYLE_PRIMARY);
    signin_btn_->setText("Войти");
    signin_btn_->setFontSize(26);
    signin_btn_->setDimensions(360, 62);
    signin_btn_->registerClickAction([this](brls::View *) {
        do_login();
        return true;
    });
    login_box_->addView(signin_btn_);

    root->addView(login_box_);

    // ---- Logged-in view ----
    account_box_ = new brls::Box(brls::Axis::COLUMN);
    account_box_->setAlignItems(brls::AlignItems::FLEX_START);

    profile_label_ = new brls::Label();
    profile_label_->setFontSize(24);
    profile_label_->setTextColor(nvgRGB(62, 166, 255));
    profile_label_->setMarginBottom(16);
    account_box_->addView(profile_label_);

    struct ListEntry {
        const char *title;
        int status;
    };
    static const ListEntry kLists[] = {
        { "Смотрю", 1 },
        { "В планах", 2 },
        { "Просмотрено", 3 },
        { "Отложено", 4 },
        { "Брошено", 5 },
    };
    for (const auto &entry : kLists) {
        auto *btn = new brls::Button();
        btn->setText(entry.title);
        btn->setFontSize(24);
        btn->setDimensions(560, 58);
        btn->setMarginBottom(10);
        std::string list_title = entry.title;
        int status = entry.status;
        btn->registerClickAction([this, list_title, status](brls::View *) {
            open_list(list_title, status);
            return true;
        });
        account_box_->addView(btn);
    }

    logout_btn_ = new brls::Button();
    logout_btn_->setText("Выйти из профиля");
    logout_btn_->setFontSize(22);
    logout_btn_->setDimensions(360, 56);
    logout_btn_->setMarginTop(10);
    logout_btn_->registerClickAction([this](brls::View *) {
        clear_session();
        logged_in_ = false;
        update_ui();
        brls::Application::notify("Вы вышли из профиля");
        return true;
    });
    account_box_->addView(logout_btn_);

    root->addView(account_box_);

    status_label_ = new brls::Label();
    status_label_->setText("");
    status_label_->setFontSize(20);
    status_label_->setTextColor(nvgRGB(160, 160, 160));
    status_label_->setMarginTop(14);
    root->addView(status_label_);

    logged_in_ = has_token();
    update_ui();
    return root;
}

void AnimeProfileActivity::onContentAvailable() {
    this->registerAction(newpipe::tr("hints/back"), brls::ControllerButton::BUTTON_B,
                         [](brls::View *) {
                             brls::Application::popActivity(brls::TransitionAnimation::NONE);
                             return true;
                         });
    newpipe::register_exit_dialog(this);
}

void AnimeProfileActivity::update_ui() {
    if (!login_box_ || !account_box_) return;
    login_box_->setVisibility(logged_in_ ? brls::Visibility::GONE : brls::Visibility::VISIBLE);
    account_box_->setVisibility(logged_in_ ? brls::Visibility::VISIBLE : brls::Visibility::GONE);
    if (!logged_in_) {
        login_btn_->setText("Логин: " + (login_.empty() ? std::string("не введён") : login_));
        password_btn_->setText(password_.empty() ? "Пароль: не введён" : "Пароль: ******");
        brls::Application::giveFocus(login_btn_);
    } else {
        profile_label_->setText("Вы вошли как " + login_);
        if (logout_btn_) brls::Application::giveFocus(logout_btn_);
    }
}

void AnimeProfileActivity::open_login_input() {
    auto alive = alive_;
    brls::Application::getImeManager()->openForText(
        [this, alive](std::string text) {
            if (!alive || !*alive) return;
            login_ = text;
            update_ui();
        },
        "Вход в Anixart", "Логин", 64, login_);
}

void AnimeProfileActivity::open_password_input() {
    auto alive = alive_;
    brls::Application::getImeManager()->openForText(
        [this, alive](std::string text) {
            if (!alive || !*alive) return;
            password_ = text;
            update_ui();
        },
        "Вход в Anixart", "Пароль", 128, password_);
}

void AnimeProfileActivity::do_login() {
    if (busy_) return;
    if (login_.empty() || password_.empty()) {
        if (status_label_) status_label_->setText("Введите логин и пароль");
        return;
    }
    busy_ = true;
    if (status_label_) status_label_->setText("Вход...");

    auto alive = alive_;
    std::string login = login_;
    std::string password = password_;
    newpipe::logf("anime: sign in as %s", login.c_str());

    brls::async([this, alive, login, password]() {
        AnimeProfile profile;
        Error e = sign_in(login, password, &profile);
        brls::sync([this, alive, e, profile, login]() {
            if (!alive || !*alive) return;
            busy_ = false;
            if (e != Error::Ok) {
                if (status_label_) status_label_->setText(std::string("Ошибка входа: ") + error_text(e));
                return;
            }
            save_saved_session(profile);
            login_ = profile.login.empty() ? login : profile.login;
            password_.clear();
            logged_in_ = true;
            if (status_label_) status_label_->setText("");
            update_ui();
            brls::Application::notify("Вход выполнен");
        });
    });
}

void AnimeProfileActivity::open_list(const std::string &title, int status) {
    brls::Application::pushActivity(new AnimeListActivity(title, status),
                                    brls::TransitionAnimation::NONE);
}

}  // namespace anime
