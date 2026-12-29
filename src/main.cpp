#if defined(__SWITCH__)
#include <switch.h>
#endif

#include <borealis.hpp>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#include "activity/anime_watch_activity.hpp"
#include "activity/intro_activity.hpp"
#include "activity/main_activity.hpp"
#include "anime/anime_catalog_service.hpp"
#include "anime/anime_resolver.hpp"
#include "newpipe/app_paths.hpp"
#include "newpipe/content_locale.hpp"
#include "newpipe/i18n.hpp"
#include "newpipe/image_loader.hpp"
#include "newpipe/log.hpp"
#include "newpipe/playback_helper.hpp"
#include "newpipe/runtime.hpp"
#include "newpipe/settings_store.hpp"
#if defined(__SWITCH__)
#include "newpipe/switch_player.hpp"
#endif

namespace {

void configure_theme() {
    brls::Application::getPlatform()->setThemeVariant(brls::ThemeVariant::DARK);

    auto &dark = brls::Theme::getDarkTheme();
    dark.addColor("brls/clear", nvgRGB(15, 15, 15));
    dark.addColor("brls/background", nvgRGB(15, 15, 15));
    dark.addColor("brls/text", nvgRGB(241, 241, 241));
    dark.addColor("brls/highlight/background", nvgRGB(39, 39, 39));
    dark.addColor("brls/highlight/color1", nvgRGB(241, 241, 241));
    dark.addColor("brls/highlight/color2", nvgRGB(160, 160, 160));
    dark.addColor("brls/click_pulse", nvgRGBA(255, 255, 255, 30));
    dark.addColor("brls/applet_frame/separator", nvgRGB(48, 48, 48));
    dark.addColor("brls/sidebar/background", nvgRGB(15, 15, 15));
    dark.addColor("brls/sidebar/separator", nvgRGB(15, 15, 15));
    dark.addColor("brls/sidebar/active_item", nvgRGB(241, 241, 241));
    dark.addColor("brls/list/listItem_value_color", nvgRGB(62, 166, 255));
    dark.addColor("brls/button/primary_enabled_background", nvgRGB(241, 241, 241));
    dark.addColor("brls/button/primary_enabled_text", nvgRGB(15, 15, 15));
    dark.addColor("brls/button/default_enabled_background", nvgRGB(39, 39, 39));
    dark.addColor("brls/button/highlight_enabled_text", nvgRGB(62, 166, 255));
    dark.addColor("brls/button/highlight_disabled_text", nvgRGB(62, 166, 255));
    dark.addColor("brls/slider/line_filled", nvgRGB(255, 0, 0));
    dark.addColor("brls/spinner/bar_color", nvgRGBA(241, 241, 241, 90));

    brls::Theme::getDarkTheme().addColor("color/anime", nvgRGB(241, 241, 241));
    brls::Theme::getDarkTheme().addColor("color/anime_bg", nvgRGB(15, 15, 15));
    brls::Theme::getDarkTheme().addColor("color/anime_card", nvgRGB(39, 39, 39));
    brls::Theme::getDarkTheme().addColor("color/anime_play", nvgRGB(229, 57, 53));
    brls::Theme::getDarkTheme().addColor("color/grey_1", nvgRGB(28, 28, 28));
    brls::Theme::getDarkTheme().addColor("color/grey_2", nvgRGB(36, 38, 42));
    dark.addColor("color/grey_3", nvgRGBA(160, 160, 160, 160));

    brls::Theme::getLightTheme().addColor("color/anime", nvgRGB(216, 67, 21));
    brls::Theme::getLightTheme().addColor("color/anime_bg", nvgRGB(248, 248, 248));
    brls::Theme::getLightTheme().addColor("color/anime_card", nvgRGB(255, 255, 255));
    brls::Theme::getLightTheme().addColor("color/anime_play", nvgRGB(229, 57, 53));
    brls::Theme::getLightTheme().addColor("color/grey_1", nvgRGB(255, 255, 255));
    brls::Theme::getLightTheme().addColor("color/grey_2", nvgRGB(235, 236, 238));
    brls::Theme::getLightTheme().addColor("color/grey_3", nvgRGBA(200, 200, 200, 16));

    brls::getStyle().addMetric("brls/tab_frame/sidebar_width", 160);
}

bool run_borealis_ui() {
    bool image_loader_started = false;
    newpipe::log_line("main: borealis init begin");

    if (!brls::Application::init()) {
        newpipe::log_line("main: Application::init failed");
        return false;
    }

    newpipe::logf("main: locale=%s content=%s-%s",
                  brls::Application::getLocale().c_str(),
                  newpipe::content_hl(), newpipe::content_gl());

    brls::Application::createWindow("AnixHB");
    brls::Application::setGlobalQuit(false);
    configure_theme();

    newpipe::log_line("main: start ImageLoader");
    newpipe::ImageLoader::instance().start();
    image_loader_started = true;

    // After the player, return to the saved episode list; only a cold start
    // shows the intro and the main screen.
    anime::WatchReturnState return_state;
    if (anime::take_watch_return_state(&return_state)) {
        newpipe::logf("main: push AnimeWatchActivity restored step=%d dub=%d source=%d "
                      "autoplay=%d episodes=%zu",
                      return_state.step, return_state.dub_sel, return_state.source_sel,
                      return_state.autoplay_position, return_state.episodes.size());
        brls::Application::pushActivity(
            new anime::AnimeWatchActivity(std::move(return_state)),
            brls::TransitionAnimation::NONE);
    } else {
        newpipe::log_line("main: push IntroActivity");
        brls::Application::pushActivity(new anime::IntroActivity());
    }

    newpipe::log_line("main: enter mainLoop");
    try {
        while (brls::Application::mainLoop()) {
        }
    } catch (...) {
        if (image_loader_started) {
            newpipe::ImageLoader::instance().stop();
        }
        throw;
    }
    newpipe::log_line("main: mainLoop exit");

    if (image_loader_started) {
        newpipe::ImageLoader::instance().stop();
    }
    return true;
}

}  // namespace

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    const int copied_files = newpipe::prepare_app_folder();
#if defined(__SWITCH__)
    newpipe::init_log_file("sdmc:/switch/anime-player/anime-player.log");
#else
    newpipe::init_log_file("anime-player.log");
#endif
    if (newpipe::log_file()) {
        brls::Logger::setLogOutput(newpipe::log_file());
    }
    newpipe::logf("main: start argc=%d", argc);
    if (copied_files > 0) {
        newpipe::logf("main: copied %d files into the app folder", copied_files);
    }

    try {
        std::string settings_error;
        if (!newpipe::SettingsStore::instance().load(&settings_error)) {
            if (!settings_error.empty()) {
                newpipe::logf("main: settings load failed error=%s", settings_error.c_str());
            }
            // First run: write the defaults so the file exists and can be edited.
            std::string save_error;
            if (newpipe::SettingsStore::instance().save(&save_error)) {
                newpipe::log_line("main: settings file created with defaults");
            } else {
                newpipe::logf("main: settings save failed error=%s", save_error.c_str());
            }
        }
        {
            const auto &s = newpipe::SettingsStore::instance().settings();
            newpipe::logf("main: settings skip_op_mode=%s skip_ed_mode=%s mal_lookup_source=%s mal_lookup_base_url=%s",
                          s.skip_op_mode.c_str(), s.skip_ed_mode.c_str(),
                          s.mal_lookup_source.c_str(), s.mal_lookup_base_url.c_str());
        }
        {
            anime::AnimeProfile saved_profile;
            if (anime::load_saved_session(&saved_profile)) {
                newpipe::logf("main: session restored login=%s", saved_profile.login.c_str());
            }
        }

        brls::Logger::setLogLevel(brls::LogLevel::LOG_DEBUG);
        while (true) {
            brls::Platform::APP_LOCALE_DEFAULT = newpipe::locale_from_setting(
                newpipe::SettingsStore::instance().settings().language);

            if (!run_borealis_ui()) {
                return EXIT_FAILURE;
            }

#if defined(__SWITCH__)
            // After the UI loop quits (because a video was queued), run the mpv player.
            auto pending = newpipe::take_pending_playback();
            if (!pending.has_value()) {
                break;
            }
            while (pending.has_value()) {
                newpipe::logf("main: launch player title=%s", pending->title.c_str());
                std::string playback_error;
                if (!newpipe::run_switch_player(*pending, playback_error)) {
                    newpipe::logf("main: player failed error=%s", playback_error.c_str());
                } else {
                    newpipe::log_line("main: player finished");
                }
                pending = newpipe::take_pending_playback();
                if (!pending.has_value()) {
                    const int next_pos = newpipe::take_next_episode_position();
                    if (next_pos > 0) {
                        newpipe::logf("main: next episode requested pos=%d", next_pos);
                        anime::set_watch_return_autoplay(next_pos);
                    }
                }
            }
            continue;
#else
            break;
#endif
        }

        return EXIT_SUCCESS;
    } catch (const std::exception &ex) {
        newpipe::logf("main: exception: %s", ex.what());
    } catch (...) {
        newpipe::log_line("main: unknown exception");
    }

    return EXIT_FAILURE;
}
