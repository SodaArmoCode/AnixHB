#include "activity/intro_activity.hpp"

#include "activity/main_activity.hpp"
#include "newpipe/exit_dialog.hpp"
#include "newpipe/log.hpp"

#include <borealis.hpp>

namespace anime {

namespace {
constexpr float kBarMaxWidth = 380.0f;
}

IntroActivity::IntroActivity() : alive_(std::make_shared<bool>(true)) {}

IntroActivity::~IntroActivity() {
    if (alive_) *alive_ = false;
}

brls::View *IntroActivity::createContentView() {
    auto *root = new brls::Box(brls::Axis::COLUMN);
    root->setBackgroundColor(nvgRGB(15, 15, 15));
    root->setJustifyContent(brls::JustifyContent::CENTER);
    root->setAlignItems(brls::AlignItems::CENTER);

    title_ = new brls::Label();
    title_->setText("AnixHB");
    title_->setFontSize(112);
    title_->setTextColor(nvgRGB(241, 241, 241));
    title_->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    root->addView(title_);

    auto *accent = new brls::Rectangle(nvgRGB(242, 121, 53));
    accent->setDimensions(96, 5);
    accent->setMarginTop(4);
    accent->setMarginBottom(18);
    root->addView(accent);

    subtitle_ = new brls::Label();
    subtitle_->setText("by Sodacode");
    subtitle_->setFontSize(28);
    subtitle_->setTextColor(nvgRGB(180, 180, 180));
    subtitle_->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    root->addView(subtitle_);

    version_ = new brls::Label();
    version_->setText("версия 1.0.1");
    version_->setFontSize(20);
    version_->setTextColor(nvgRGB(130, 130, 130));
    version_->setMarginTop(6);
    version_->setHorizontalAlign(brls::HorizontalAlign::CENTER);
    root->addView(version_);

    bar_ = new brls::Rectangle(nvgRGB(241, 241, 241));
    bar_->setDimensions(0, 4);
    bar_->setMarginTop(56);
    root->addView(bar_);

    return root;
}

void IntroActivity::onContentAvailable() {
    newpipe::log_line("intro_activity: content available");
    newpipe::register_exit_dialog(this);

    auto alive = alive_;

    title_alpha_.reset(0.0f);
    title_alpha_.addStep(1.0f, 700, brls::EasingFunction::quadraticOut);
    title_alpha_.setTickCallback([this, alive]() {
        if (!alive || !*alive) return;
        if (title_) title_->setAlpha(title_alpha_.getValue());
    });
    if (title_) title_->setAlpha(0.0f);
    title_alpha_.start();

    sub_alpha_.reset(0.0f);
    sub_alpha_.addStep(0.0f, 300);
    sub_alpha_.addStep(1.0f, 600, brls::EasingFunction::quadraticOut);
    sub_alpha_.setTickCallback([this, alive]() {
        if (!alive || !*alive) return;
        float a = sub_alpha_.getValue();
        if (subtitle_) subtitle_->setAlpha(a);
        if (version_) version_->setAlpha(a);
    });
    if (subtitle_) subtitle_->setAlpha(0.0f);
    if (version_) version_->setAlpha(0.0f);
    sub_alpha_.start();

    bar_progress_.reset(0.0f);
    bar_progress_.addStep(1.0f, 1900, brls::EasingFunction::quadraticInOut);
    bar_progress_.setTickCallback([this, alive]() {
        if (!alive || !*alive) return;
        if (bar_) bar_->setWidth(kBarMaxWidth * bar_progress_.getValue());
    });
    bar_progress_.start();

    brls::delay(2500, [alive]() {
        if (!alive || !*alive) return;
        newpipe::log_line("intro_activity: push MainActivity");
        brls::Application::pushActivity(new MainActivity(), brls::TransitionAnimation::FADE);
    });
}

}  // namespace anime
