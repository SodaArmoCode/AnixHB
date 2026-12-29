#pragma once

#include <borealis.hpp>
#include <memory>

namespace anime {

// Short animated intro shown on app start, then pushes MainActivity.
class IntroActivity : public brls::Activity {
public:
    IntroActivity();
    ~IntroActivity() override;

    brls::View *createContentView() override;
    void onContentAvailable() override;

private:
    brls::Label *title_ = nullptr;
    brls::Label *subtitle_ = nullptr;
    brls::Label *version_ = nullptr;
    brls::Rectangle *bar_ = nullptr;
    std::shared_ptr<bool> alive_;
    brls::Animatable title_alpha_{0.0f};
    brls::Animatable sub_alpha_{0.0f};
    brls::Animatable bar_progress_{0.0f};
};

}  // namespace anime
