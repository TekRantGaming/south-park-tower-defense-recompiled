// South Park: Let's Go Tower Defense Play! Recompiled's launcher: TRG Launcher 3.0 (one game). Everything specific
// to the port is here.
//
// Portable: the launcher, the game and everything they write stay in the launcher's folder (Windows) or in a
// SouthParkTD folder beside the AppImage (Linux). Under RecompLauncher everything goes in its data folder
// instead, and its --prepare and --play modes are used (recomplauncher.json).

#include <trg/launcher3.h>

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#endif


namespace {

using trg::launcher3::DlcInfo;
using trg::launcher3::GameInfo;
using trg::launcher3::InstallSource;
using trg::launcher3::OtherProject;

constexpr const char* kRaw = "https://raw.githubusercontent.com/TekRantGaming/";

// Other TekRantGaming projects. Battlefield 1943 Reborn and King Kong first, always; the rest are shuffled each time
// the launcher starts (ProjectConfig::other_projects_pinned).
std::vector<OtherProject> OtherProjects() {
  static const std::string base = kRaw;
  // Art from each repo's own docs/steam folder (kept alive by these strings for the whole run).
  static const std::string whopping_wide = base + "whopping-recompilation-collection/main/docs/steam/wide.png",
                           whopping_hero = base + "whopping-recompilation-collection/main/docs/steam/hero.png",
                           cnr_wide = base + "cartoon-network-racing-recompiled/main/docs/steam/wide.png",
                           cnr_hero = base + "cartoon-network-racing-recompiled/main/docs/steam/hero.png",
                           muppet_wide = base + "muppet-racemania-recompiled/main/docs/steam/wide.png",
                           muppet_hero = base + "muppet-racemania-recompiled/main/docs/steam/hero.png",
                           trials_wide = base + "Trials-ReVolution-Collection/main/docs/steam/wide.png",
                           trials_hero = base + "Trials-ReVolution-Collection/main/docs/steam/hero.png",
                           birds_wide = base + "angry-birds-re-hatched-collection/main/docs/steam/wide.png",
                           birds_hero = base + "angry-birds-re-hatched-collection/main/docs/steam/hero.png",
                           avp_header = base + "avp-evolution-pc-edition/main/docs/images/header.jpg";
  const std::vector<OtherProject>& trg = trg::hub::TrgProjects();
  auto from_trg = [&](const char* repo) {
    for (const OtherProject& p : trg)
      if (std::string(p.repo) == repo) return p;
    return OtherProject{repo, "TekRantGaming", repo, "", ""};
  };
  return {
      // Pinned, in this order.
      // Its SteamGridDB art (Battlefield 1943, game 5248468): the wide Reborn grid and the game's hero.
      {"Battlefield 1943 Reborn", "TekRantGaming", "Battlefield-1943-Reborn",
       "https://cdn2.steamgriddb.com/grid/ebd0afd3781bb3e963025fae35e53ffd.png",
       "https://cdn2.steamgriddb.com/hero/aa826555e21b7c95a06600456effd501.png"},
      from_trg("king-kong-recompiled"),
      // Shuffled.
      {"AVP Evolution PC Edition", "TekRantGaming", "avp-evolution-pc-edition", avp_header.c_str(),
       avp_header.c_str()},
      {"The Whopping Recompilation Collection", "TekRantGaming", "whopping-recompilation-collection",
       whopping_wide.c_str(), whopping_hero.c_str()},
      {"Cartoon Network Racing Recompiled", "TekRantGaming", "cartoon-network-racing-recompiled", cnr_wide.c_str(),
       cnr_hero.c_str()},
      {"Muppet RaceMania Recompiled", "TekRantGaming", "muppet-racemania-recompiled", muppet_wide.c_str(),
       muppet_hero.c_str()},
      {"Trials ReVolution Collection", "TekRantGaming", "Trials-ReVolution-Collection", trials_wide.c_str(),
       trials_hero.c_str()},
      {"Angry Birds Re-Hatched Collection", "TekRantGaming", "angry-birds-re-hatched-collection",
       birds_wide.c_str(), birds_hero.c_str()},
      from_trg("outpost-kaloki-x-recompiled"),
      from_trg("earthworm-jim-hd-recompiled"),
      from_trg("point-blank-recompiled"),
      from_trg("simpsons-wrestling-recompiled"),
      from_trg("south-park-tenormans-revenge-recompiled"),
  };
}

// Players coming from v0.1.0 (one program that was launcher and game, its saves in Documents). v0.1.0's updater
// copies this release's top level files over the v0.1.0 folder (it finds south_park_td.exe in the zip: this launcher)
// and restarts it, and some players unzip v2 where v0.1.0 was. Once, before the launcher starts (never under
// RecompLauncher, whose data folder is its own):
//  - v0.1.0's installed game (game\ beside the program) moves to games\south_park_td\game;
//  - v0.1.0's settings file moves beside the game, its own controller keys renamed to v2's (the SDK's keys the game
//    reads under their old names, sptd/src/settings.cpp);
//  - v0.1.0's saves are COPIED in from its user folder (Documents\south_park_td on Windows,
//    ~/.local/share/south_park_td on Linux), which is only read, when this copy has none of its own;
//  - v0.1.0's leftover program files (its old files kept as .old, rexruntime.dll, rexgpu-xenos.dll, README.txt) go.
// What happened is written to v1-import.txt beside the game.
namespace fs = std::filesystem;

constexpr const char* kTitle = "58410931";

fs::path V1UserFolder() {
#if defined(_WIN32)
  PWSTR docs = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs)) && docs) out = fs::path(docs) / "south_park_td";
  CoTaskMemFree(docs);
  return out;
#else
  // v0.1.0's SDK kept it in the XDG data folder (XDG_DATA_HOME, else ~/.local/share).
  if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) return fs::path(xdg) / "south_park_td";
  const char* home = std::getenv("HOME");
  return home && *home ? fs::path(home) / ".local" / "share" / "south_park_td" : fs::path();
#endif
}

// v0.1.0's settings file with its controller keys under v2's names (sptd_camera_sensitivity was the right stick's
// speed, sptd_vibration_strength the rumble, sptd_map_<button> a remap). Keys v2 has no use for stay: the game
// ignores them (settings.cpp).
std::string RenameV1Keys(const std::string& text) {
  static const std::pair<const char*, const char*> kRenames[] = {
      {"sptd_camera_sensitivity", "sptd_stick_sensitivity"}, {"sptd_vibration_strength", "sptd_vibration"},
      {"sptd_invert_rs_x", "sptd_invert_x"},                 {"sptd_invert_rs_y", "sptd_invert_y"},
      {"sptd_map_", "sptd_remap_"}};
  std::string out;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    const size_t start = line.find_first_not_of(" \t");
    if (start != std::string::npos) {
      for (const auto& [from, to] : kRenames) {
        if (line.compare(start, std::strlen(from), from) == 0) {
          line.replace(start, std::strlen(from), to);
          break;
        }
      }
      // v0.1.0 also wrote vibration as on/off.
      if (line.compare(start, 15, "sptd_vibration ") == 0 || line.compare(start, 15, "sptd_vibration=") == 0) {
        if (line.find("false") != std::string::npos) line = line.substr(0, start) + "sptd_vibration = 0";
        else if (line.find("true") != std::string::npos) line = line.substr(0, start) + "sptd_vibration = 100";
      }
      // Left stick invert is gone in v2.
      if (line.compare(start, 16, "sptd_invert_ls_x") == 0 || line.compare(start, 16, "sptd_invert_ls_y") == 0)
        continue;
    }
    out += line;
    out += '\n';
  }
  return out;
}

bool IsXuid(const std::string& name) {
  if (name.size() != 16) return false;
  for (char c : name)
    if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  return true;
}

bool HasSaves(const fs::path& user) {
  std::error_code ec;
  if (fs::exists(user / kTitle / "profile", ec)) return true;
  for (const auto& e : fs::directory_iterator(user, ec))
    if (IsXuid(e.path().filename().string()) && fs::exists(e.path() / kTitle / "00000001", ec)) return true;
  return false;
}

void MigrateFromV1() {
  if (const char* rl = std::getenv("RECOMPLAUNCHER"); rl && *rl) return;
  fs::path v1, game;
#if defined(_WIN32)
  wchar_t exe[MAX_PATH];
  if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
  v1 = fs::path(exe).parent_path();
  game = v1 / "games" / "south_park_td";
#else
  const char* appimage = std::getenv("APPIMAGE");
  if (!appimage || !*appimage) return;  // only the AppImage had a v0.1.0
  v1 = fs::path(appimage).parent_path();
  game = v1 / "SouthParkTD" / "games" / "south_park_td";
#endif
  std::error_code ec;
  const fs::path report = game / "v1-import.txt";
  if (fs::exists(report, ec)) return;
  std::string done;
  // The installed game and the settings.
  if (fs::exists(v1 / "game" / "default.xex", ec) && !fs::exists(game / "game", ec)) {
    fs::create_directories(game, ec);
    fs::rename(v1 / "game", game / "game", ec);
    if (!ec) done += "game files moved from " + (v1 / "game").u8string() + "\n";
  }
  if (fs::exists(v1 / "south_park_td.toml", ec) && !fs::exists(game / "south_park_td.toml", ec)) {
    fs::create_directories(game, ec);
    std::ifstream in(v1 / "south_park_td.toml", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::ofstream(game / "south_park_td.toml", std::ios::binary) << RenameV1Keys(text);
    if (fs::remove(v1 / "south_park_td.toml", ec))
      done += "settings moved from " + (v1 / "south_park_td.toml").u8string() + "\n";
  }
  // Saves and options: copied, the v0.1.0 folder is left as it is.
  const fs::path from = V1UserFolder(), user = game / "user";
  if (!from.empty() && fs::exists(from / kTitle, ec) && !HasSaves(user)) {
    std::vector<std::pair<fs::path, fs::path>> parts = {{from / kTitle, user / kTitle}};
    for (const auto& e : fs::directory_iterator(from, ec)) {
      const std::string name = e.path().filename().string();
      if (IsXuid(name) && name != "0000000000000000" && fs::exists(e.path() / kTitle, ec))
        parts.push_back({e.path() / kTitle, user / name / kTitle});
    }
    for (const auto& [a, b] : parts) {
      if (!fs::exists(a, ec)) continue;
      fs::create_directories(b, ec);
      fs::copy(a, b, fs::copy_options::recursive | fs::copy_options::skip_existing, ec);
      done += (ec ? "could not copy " : "saves copied from ") + a.u8string() + "\n";
    }
  }
#if defined(_WIN32)
  // v0.1.0's program files, only where v0.1.0's runtime shows it was there. Its updater kept every file it
  // replaced as <name>.old; all of them go.
  if (fs::exists(v1 / "rexruntime.dll", ec) || fs::exists(v1 / "rexruntime.dll.old", ec)) {
    for (const char* f : {"rexruntime.dll", "rexgpu-xenos.dll", "README.txt", "fpe.log"})
      if (fs::remove(v1 / f, ec)) done += std::string("removed v0.1.0's ") + f + "\n";
    std::vector<fs::path> old;
    for (const auto& e : fs::directory_iterator(v1, ec))
      if (e.is_regular_file(ec) && e.path().extension() == ".old") old.push_back(e.path());
    for (const fs::path& f : old)
      if (fs::remove(f, ec)) done += "removed v0.1.0's " + f.filename().u8string() + "\n";
  }
#endif
  if (done.empty() && !fs::exists(game, ec)) return;  // nothing from v0.1.0, and nothing set up yet: look again later
  fs::create_directories(game, ec);
  std::ofstream(report) << "South Park: Let's Go Tower Defense Play! Recompiled " PROJECT_VERSION
                        << ": moving in from v0.1.0\n"
                        << (done.empty() ? std::string("nothing from v0.1.0 found\n") : done);
}

trg::launcher3::ProjectConfig SouthParkTd() {
  trg::launcher3::ProjectConfig p;
  p.name = "South Park: Let's Go Tower Defense Play! Recompiled";
  p.id = "south_park_td_recompiled";
  p.version = PROJECT_VERSION;  // from CMake
  p.window_title = "South Park: Let's Go Tower Defense Play! Recompiled " PROJECT_VERSION;
  p.home_line = "Defend South Park, one snowball at a time";
  p.about =
      "South Park: Let's Go Tower Defense Play! for PC, a native recompilation of the Xbox Live Arcade game made with "
      "the ReXGlue SDK. It needs your own copy of the game. Both add-on packs work, in any mix.";
  p.made_by = "Doublesix and South Park Digital Studios, 2009";
  p.region = "World";
  // No built in logo: the single game Home draws the game's logo art (game.art_logo), and pictures packed inside the
  // exe count against it with antivirus scores.

  // Art: this repo's own docs/steam pictures (made from the game's own screens). steamgriddb_id only names the cache.
  static const std::string art = std::string(kRaw) + "south-park-tower-defense-recompiled/master/docs/steam/";
  static const std::string cover = art + "cover.png", hero = art + "hero.png", logo = art + "logo.png";
  GameInfo game = {
      "south_park_td", "South Park: Let's Go Tower Defense Play!", "south_park_td_game.exe", "SouthParkTDGame",
      0x58410931, ImVec4(0.95f, 0.62f, 0.12f, 1.0f), "Stan, Kyle, Cartman and Kenny defend South Park.",
      InstallSource::kPackage, 58410931, cover.c_str(), hero.c_str(), logo.c_str(),
      "0.0.1.2", "A7603793FD5268F4CDA9EC80D1921F0F2F8392D558", "924,758,016 bytes",
      "DC671E6E83FCD1CA2548110ED84409A9CE7E1CE4", "2D60CD2032E8E45B669CD073723A72D9", "727844AF", "7F1BDFA7",
      "about 930 MB"};

  // No title update. The two add-on packs: none, one or both.
  game.dlc = {
      DlcInfo{"bonus_levels", "Bonus Levels", "Bonus Levels", "7A56F969503EB6FC3B7D98866AFC10FDACB6738058", false,
              "Unlocks the bonus challenge levels (Special Promotion)."},
      DlcInfo{"professor_chaos", "Professor Chaos", "Professor Chaos", "6C2A0E1B0548F49C695D4692D4F462E70DCCB3A058",
              false, "Unlocks Professor Chaos (Pre Order)."},
  };
  // The package's six languages, as the Xbox 360 system language that picks them (v0.1.0's Gameplay page). The
  // launcher's font has no Japanese letters, so that one is named in English.
  game.languages = {{"1", "English"},  {"3", "Deutsch"},  {"5", "Espa\xC3\xB1ol"},
                    {"4", "Fran\xC3\xA7" "ais"}, {"6", "Italiano"}, {"2", "Japanese"}};
  // Online co-op, the game's Xbox LIVE mode (sptd/src/online, README "Playing online").
  using Kind = trg::launcher3::GameSetting::Kind;
  game.sections = {{"Online", {
      {Kind::kChoice, "sptd_online", "Online play",
       "How the game's Xbox LIVE menu plays online. Auto uses Steam when Steam is running, else direct (IP) games. "
       "Steam players only meet Steam players, and direct players direct ones. Off: offline only. Used from the "
       "next start.",
       "auto", {{"auto", "Auto"}, {"steam", "Steam"}, {"direct", "Direct IP"}, {"off", "Off"}}},
      {Kind::kText, "sptd_online_name", "Name in direct games",
       "Your name in direct (IP) games, up to 15 letters. Empty: your Windows user name. Steam games use your Steam "
       "name.", "", {}, 0, 15, "Your Windows user name"},
      {Kind::kNumber, "sptd_online_port", "Port",
       "The UDP port this PC uses for direct games. A host playing over the internet forwards it on their router.",
       "27090", {}, 1024, 65535},
      {Kind::kToggle, "sptd_online_lan", "Games on this network",
       "Shows direct games on your own network in the game's Quick Match and Search for Game.", "true"},
      {Kind::kLaunch, "sptd_join_address", "Join a game by address",
       "Type the host's address (add :port for another port) and the game starts, then takes you to their lobby as "
       "if you had accepted an invite. The host plays with Online play set to Direct IP (or Auto without Steam), "
       "waits in their lobby, and over the internet forwards their UDP port.", "", {}, 0, 100, "",
       "--sptd_online_join="},
  }}};
  game.prepares_shaders = true;
  // Built on the player's PC (nothing of the game ships): the game plays a short walk through its menus into the
  // first level with a throwaway save folder in a small window, then writes a manifest the launcher checks before
  // every Play (sptd/src/shader_prepare.cpp).
  game.verifies_shaders = true;
  game.shader_args = {"--app.user_root={dir}/cache/shader-warmup", "--ui.fullscreen=false", "--ui.window_width=640",
                      "--ui.window_height=360"};
  p.games = {game};

  // Releases: vX holds the launcher, packages-vX the files it installs (launcher2/README.md).
  p.repo = "TekRantGaming/south-park-tower-defense-recompiled";
  p.packages_tag_prefix = "packages-v";
  p.launcher_zip = "SouthParkTD";
  p.launcher_exe = "south_park_td";  // the name v0.1.0 had (launcher/CMakeLists.txt)
  p.linux_data_folder = "SouthParkTD";

  // The game side (sptd/src): settings start with sptd_, --sptd_from_launcher=true turns on return to launcher.
  p.setting_prefix = "sptd_";
  p.from_launcher_flag = "--sptd_from_launcher=true";
  p.test_background_env = "SPTD_TEST_BACKGROUND";
  p.release_server_env = "SPTD_RELEASE_SERVER";
  p.features.frame_rate = false;          // the game paces itself to the console's 60 Hz (sptd/src/settings.cpp)
  p.features.render_quality = false;      // no upscaler modes in this port
  p.features.achievement_toasts = false;  // the SDK's own achievement pop up...
  p.features.achievement_chime = true;    // ...with the TRG chime (sptd/src/achievement_chime.cpp)
  p.features.output_resolution = false;   // Window size and Render resolution rows

  p.discord_url = "https://discord.gg/8eakYSvBZS";
  p.steam_art_base = art;
  p.other_projects = OtherProjects();
  p.other_projects_pinned = 2;

  p.portable = true;
  p.recomplauncher = true;
  return p;
}

}  // namespace

int main(int argc, char** argv) {
  MigrateFromV1();
  return trg::launcher3::Run(SouthParkTd(), argc, argv);
}
