// South Park: Let's Go Tower Defense Play! for PC: the Xbox Live Arcade game
// (default.xex 0.0.1.2), recompiled with the ReXGlue SDK v0.12.0.
//
// TRG Launcher 3.0 (../launcher) installs the player's game and DLC, prepares
// the shaders and starts this program with
//   --sptd_from_launcher=true --app.root=<games/south_park_td> --game_data_root=<.../game>
// It also runs on its own: the settings file, saves, logs and shader cache stay
// in one folder either way (paths.cpp).

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <rex/app/title_app.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/logger.h>
#include <rex/platform/process.h>
#include <rex/settings_registry.h>
#include <rex/ui/ui_system.h>

#include "achievement_chime.h"
#include "addons.h"
#include "generated/default/south_park_td_init.h"
#include "online/guest.h"
#include "online/online.h"
#include "online_notice.h"
#include "paths.h"
#include "recomp_achievements.h"
#include "settings.h"
#include "shader_prepare.h"
#include "test_window.h"

namespace {

// Exit code the launchers explain to the player (recomplauncher.json exit_codes).
constexpr rex::i32 kExitNoGameFiles = 4;

std::filesystem::path SettingPath(rex::SettingsRegistry& registry, std::string_view name) {
  auto s = registry.Find(name);
  return s && *s ? std::filesystem::path((*s)->GetText()) : std::filesystem::path();
}

}  // namespace

class SouthParkTdApp : public rex::app::TitleApp {
 public:
  SouthParkTdApp() : TitleApp("south_park_td", kPPCImageConfig) {}

 protected:
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override {
    sptd::HideWindowsFromStart();
    sptd::KeepTestWindowsBehind();
    if (auto r = settings.Register(sptd::Settings()); !r) return r;
    sptd::RegisterAliases(settings);
    sptd::ApplyPortableRoot(settings);
    if (auto r = sptd::ApplyPortDefaults(settings); !r) return r;
    sptd::ApplyDerived(settings);
    registry_ = &settings;
    return TitleApp::OnConfigure(settings);
  }

  rex::Result<void> OnInit() override {
    if (auto r = TitleApp::OnInit(); !r) return r;
    REXLOG_INFO("SPTD: South Park: Let's Go Tower Defense Play! {} (ReXGlue {})", SPTD_VERSION, "0.12.0");
    const std::filesystem::path game = SettingPath(*registry_, "title.game_root");
    std::error_code ec;
    if (game.empty() || !std::filesystem::exists(game / "default.xex", ec)) {
      Refuse(kExitNoGameFiles, "Game files needed",
             "South Park: Let's Go Tower Defense Play! needs your own copy of the game. Start it from its launcher "
             "and install your Xbox Live Arcade package there.");
      return {};
    }
    if (!GetUI().IsHeadless()) {
      sptd::StyleAchievementPopUp(GetUI());
      // Online notices (a direct address that never answered, a host with another version...) as a prompt in the
      // game's window: the game's own screens have no words for them.
      rex::ui::IUISystem* ui = &GetUI();
      sptd::online::SetNoticeHandler([ui](const std::string& heading, const std::string& body) {
        sptd::ShowOnlineNotice(*ui, heading, body);
      });
    }
    sptd::PrepareShaderCache();
    sptd::MountInstalledDlc(game);
    if (sptd::PreparingShaders()) {
      (void)registry_->SetText("apu.mute", "true");  // the shader screen is silent
      sptd::BeginShaderPreparation();
    }
    return {};
  }

  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override {
    // Test aid: SPTD_DUMP_IMAGE=<file> writes the loaded image (0x82000000
    // onwards) for analysis (tools/ppc_dis.py). Test builds only.
#if SPTD_DEV_AIDS
    if (const char* dump = std::getenv("SPTD_DUMP_IMAGE"); dump && *dump) {
      const rex::u8* image = title.GetMembase().GetBase() + kPPCImageConfig.image_base;
      std::ofstream(dump, std::ios::binary).write(reinterpret_cast<const char*>(image), kPPCImageConfig.image_size);
      REXLOG_INFO("SPTD: image written to {}", dump);
    }
#endif
    sptd::ConnectRecompAchievements(title.GetAchievementManager());
    // Online co-op (src/online): Steam or direct UDP under the game's Xbox LIVE mode; not for the shader warm-up.
    sptd::online::guest::SetBase(title.GetMembase().GetBase());
    if (!sptd::PreparingShaders()) sptd::online::Start();
    // Never released: the achievement manager goes with the title (TitleApp's final OnStop, before any hook of
    // ours) and drops its callbacks then, so unregistering afterwards would reach a manager that is gone.
    if (!achievements_)
      achievements_ = new rex::ScopeGuard(sptd::ListenForAchievements(title.GetAchievementManager()));
    return TitleApp::OnTitleLaunch(title);
  }

  void OnShutdown() override {
    sptd::DisconnectRecompAchievements();
    sptd::online::SetNoticeHandler(nullptr);
    sptd::online::Stop();
    TitleApp::OnShutdown();
  }

  // After the renderer has closed its shader store: the manifest the launcher checks (shader_prepare.cpp).
  void OnRelease() override {
    TitleApp::OnRelease();
    sptd::FinishShaderCache();
  }

  // The game's own way out (the dashboard item in its menus) ends the title:
  // close, so the launcher comes back, instead of asking to restart.
  void OnTitleExit(rex::kernel::TitleExitReason reason) override {
    REXLOG_INFO("SPTD: the game ended ({})", static_cast<int>(reason));
    rex::app::RequestShutdown(0);
  }

 private:
  void Refuse(rex::i32 code, std::string_view heading, std::string_view body) {
    REXLOG_WARN("SPTD: {}: {}", heading, body);
    if (!sptd::Settings().from_launcher.Get() && !sptd::PreparingShaders())
      GetUI().ShowMessage(rex::MessageType::kError, heading, body);
    rex::app::RequestShutdown(code);
  }

  rex::SettingsRegistry* registry_ = nullptr;
  rex::ScopeGuard* achievements_ = nullptr;
};

REX_TITLE_APP(SouthParkTdApp)
