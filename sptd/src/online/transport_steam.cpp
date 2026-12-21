// Steam: the Spacewar app (480), as King Kong Recompiled does it. steam_api64.dll / libsteam_api.so next to the game
// is loaded at run time through the flat API (no link dependency: without Steam the game runs and uses direct UDP).
//
//   - SteamAppId and SteamGameId are set to 480 before SteamAPI_InitFlat (no steam_appid.txt to ship);
//   - a host's session is a public lobby (4 members) holding the encoded advert and this build's fingerprint, and the
//     host's rich presence "connect" is "+connect_lobby <id>", so friends can Join Game and the overlay can invite;
//   - the game's match lists are the lobby list, filtered to this port and build (Spacewar lobbies of other games
//     never show);
//   - an invite (GameLobbyJoinRequested), Join Game (GameRichPresenceJoinRequested) and a cold start with
//     "+connect_lobby <id>" all become the game's own "invite accepted" (sessions.cpp);
//   - the game's datagrams go over ISteamNetworkingMessages (Valve's relay, ICE off), channel 0.

#include "transport.h"

#if SPTD_HAS_STEAM

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <dlfcn.h>
#include <fstream>
#include <unistd.h>
#endif

#include <steam/steam_api.h>
#include <steam/steam_api_flat.h>

#include <rex/logging/logger.h>

namespace sptd::online {
namespace {

using Clock = std::chrono::steady_clock;

constexpr const char* kProductKey = "sptd_product";
constexpr const char* kProductValue = "south-park-td-recompiled";
constexpr const char* kBuildKey = "sptd_build";
constexpr const char* kAdvertCountKey = "sptd_an";
constexpr size_t kAdvertChunk = 4000;  // hex characters per lobby key
constexpr int kMaxPlayers = 4;

#define SPTD_STEAM_EXPORTS(X)                                                                                    \
  X(SteamAPI_InitFlat) X(SteamAPI_Shutdown) X(SteamAPI_GetHSteamPipe) X(SteamAPI_ManualDispatch_Init)              \
  X(SteamAPI_ManualDispatch_RunFrame) X(SteamAPI_ManualDispatch_GetNextCallback)                                   \
  X(SteamAPI_ManualDispatch_FreeLastCallback) X(SteamAPI_ManualDispatch_GetAPICallResult)                          \
  X(SteamAPI_SteamUser_v023) X(SteamAPI_SteamFriends_v018) X(SteamAPI_SteamUtils_v011)                             \
  X(SteamAPI_SteamMatchmaking_v009) X(SteamAPI_SteamNetworkingMessages_SteamAPI_v002)                              \
  X(SteamAPI_SteamNetworkingUtils_SteamAPI_v004) X(SteamAPI_ISteamUser_GetSteamID) X(SteamAPI_ISteamUser_BLoggedOn) \
  X(SteamAPI_ISteamUtils_GetAppID) X(SteamAPI_ISteamUtils_IsOverlayEnabled) X(SteamAPI_ISteamFriends_GetPersonaName)                                        \
  X(SteamAPI_ISteamFriends_SetRichPresence) X(SteamAPI_ISteamFriends_ClearRichPresence)                            \
  X(SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog) X(SteamAPI_ISteamMatchmaking_CreateLobby)              \
  X(SteamAPI_ISteamMatchmaking_LeaveLobby) X(SteamAPI_ISteamMatchmaking_RequestLobbyData)                          \
  X(SteamAPI_ISteamMatchmaking_GetLobbyData) X(SteamAPI_ISteamMatchmaking_SetLobbyData)                            \
  X(SteamAPI_ISteamMatchmaking_SetLobbyJoinable) X(SteamAPI_ISteamMatchmaking_RequestLobbyList)                    \
  X(SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter)                                                    \
  X(SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter)                                                  \
  X(SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter) X(SteamAPI_ISteamMatchmaking_GetLobbyByIndex)  \
  X(SteamAPI_ISteamNetworkingMessages_SendMessageToUser) X(SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel) \
  X(SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser) X(SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser) \
  X(SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo)                                                    \
  X(SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess) X(SteamAPI_ISteamNetworkingUtils_SetConfigValue)

struct Api {
#define DECLARE(name) decltype(&::name) name = nullptr;
  SPTD_STEAM_EXPORTS(DECLARE)
#undef DECLARE
  void* module = nullptr;  // kept until the process ends: the overlay stays hooked after SteamAPI_Shutdown

  bool Load(const std::filesystem::path& folder, std::string& why) {
#ifdef _WIN32
    const auto file = folder / "steam_api64.dll";
    module = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto symbol = [&](const char* name) { return reinterpret_cast<void*>(GetProcAddress(HMODULE(module), name)); };
#else
    const auto file = folder / "libsteam_api.so";
    module = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
    auto symbol = [&](const char* name) { return dlsym(module, name); };
#endif
    if (!module) return why = file.filename().string() + " is not next to the game", false;
#define RESOLVE(name)                                                    \
  name = reinterpret_cast<decltype(name)>(symbol(#name));               \
  if (!name) return why = "steam_api has no " #name, false;
    SPTD_STEAM_EXPORTS(RESOLVE)
#undef RESOLVE
    return true;
  }
};

std::filesystem::path ProgramFolder() {
#ifdef _WIN32
  wchar_t path[MAX_PATH * 4];
  const DWORD n = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
  return n ? std::filesystem::path(std::wstring(path, n)).parent_path() : std::filesystem::path{};
#else
  std::error_code ec;
  return std::filesystem::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

std::vector<std::string> Arguments() {
  std::vector<std::string> args;
#ifdef _WIN32
  int count = 0;
  if (wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &count)) {
    for (int i = 1; i < count; ++i) {
      std::string s;
      for (const wchar_t* p = argv[i]; *p && s.size() < 128; ++p) s += *p < 128 ? char(*p) : '?';
      args.push_back(std::move(s));
    }
    LocalFree(argv);
  }
#else
  std::ifstream in("/proc/self/cmdline", std::ios::binary);
  std::string s;
  std::getline(in, s, '\0');
  while (args.size() < 256 && std::getline(in, s, '\0')) args.push_back(s);
#endif
  return args;
}

// "+connect_lobby <id>" (one argument or two) to the lobby id; 0 when absent.
uint64_t LobbyArgument(const std::vector<std::string>& args) {
  for (size_t i = 0; i < args.size(); ++i) {
    std::string value;
    if (args[i] == "+connect_lobby" && i + 1 < args.size()) value = args[i + 1];
    else if (args[i].rfind("+connect_lobby ", 0) == 0) value = args[i].substr(15);
    if (!value.empty()) return std::strtoull(value.c_str(), nullptr, 10);
  }
  return 0;
}

std::string Hex(const std::vector<uint8_t>& bytes) {
  static const char* digits = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2);
  for (uint8_t b : bytes) out += digits[b >> 4], out += digits[b & 15];
  return out;
}

bool Unhex(const std::string& text, std::vector<uint8_t>& out) {
  if (text.size() % 2) return false;
  auto nibble = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
  out.resize(text.size() / 2);
  for (size_t i = 0; i < out.size(); ++i) {
    const int hi = nibble(text[2 * i]), lo = nibble(text[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = uint8_t(hi << 4 | lo);
  }
  return true;
}

template <class T>
bool Callback(const CallbackMsg_t& m, T& out) {
  if (m.m_iCallback != T::k_iCallback || m.m_cubParam != int(sizeof(T)) || !m.m_pubParam) return false;
  std::memcpy(&out, m.m_pubParam, sizeof(T));
  return true;
}

class Steam final : public Transport {
 public:
  explicit Steam(const TransportSinks& sinks) : sinks_(sinks) {}
  ~Steam() override { Shutdown(); }

  bool Open(Identity& self, std::string& why) {
#ifdef _WIN32
    SetEnvironmentVariableW(L"SteamAppId", L"480");
    SetEnvironmentVariableW(L"SteamGameId", L"480");
#else
    setenv("SteamAppId", "480", 1);
    setenv("SteamGameId", "480", 1);
#endif
    if (!api_.Load(ProgramFolder(), why)) return false;
    SteamErrMsg error{};
    if (api_.SteamAPI_InitFlat(&error) != k_ESteamAPIInitResult_OK) {
      why = std::string("Steam did not start: ") + error;
      return false;
    }
    initialized_ = true;
    api_.SteamAPI_ManualDispatch_Init();
    pipe_ = api_.SteamAPI_GetHSteamPipe();
    user_ = api_.SteamAPI_SteamUser_v023();
    friends_ = api_.SteamAPI_SteamFriends_v018();
    utils_ = api_.SteamAPI_SteamUtils_v011();
    matchmaking_ = api_.SteamAPI_SteamMatchmaking_v009();
    messages_ = api_.SteamAPI_SteamNetworkingMessages_SteamAPI_v002();
    networking_ = api_.SteamAPI_SteamNetworkingUtils_SteamAPI_v004();
    if (!pipe_ || !user_ || !friends_ || !utils_ || !matchmaking_ || !messages_ || !networking_)
      return why = "Steam's interfaces are missing", false;
    if (api_.SteamAPI_ISteamUtils_GetAppID(utils_) != 480) return why = "Steam did not start as app 480", false;
    if (!api_.SteamAPI_ISteamUser_BLoggedOn(user_)) return why = "Steam is offline", false;
    self_ = api_.SteamAPI_ISteamUser_GetSteamID(user_);
    if (!self_) return why = "no Steam user", false;
    const int32_t no_ice = 0;  // Valve's relay only: no player's address is shown to the others
    api_.SteamAPI_ISteamNetworkingUtils_SetConfigValue(networking_, k_ESteamNetworkingConfig_P2P_Transport_ICE_Enable,
                                                       k_ESteamNetworkingConfig_Global, 0,
                                                       k_ESteamNetworkingConfig_Int32, &no_ice);
    api_.SteamAPI_ISteamNetworkingUtils_InitRelayNetworkAccess(networking_);
    api_.SteamAPI_ISteamFriends_SetRichPresence(friends_, kProductKey, kProductValue);
    api_.SteamAPI_ISteamFriends_SetRichPresence(friends_, "status", "South Park: Let's Go Tower Defense Play!");
    self.peer = self_;
    self.name = CleanName(api_.SteamAPI_ISteamFriends_GetPersonaName(friends_), self_);
    REXLOG_INFO("SPTD online: Steam (app 480) as {} ({})", self.name, self_);
    if (const uint64_t lobby = LobbyArgument(Arguments())) {
      REXLOG_INFO("SPTD online: started to join Steam lobby {}", lobby);
      RequestJoin(lobby);
    }
    thread_ = std::thread([this] { Run(); });
    return true;
  }

  Network Kind() const override { return Network::Steam; }

  bool Send(uint64_t peer, const uint8_t* data, size_t size, bool reliable) override {
    if (stop_) return false;
    SteamNetworkingIdentity id{};
    id.SetSteamID64(peer);
    const int flags = (reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle) |
                      k_nSteamNetworkingSend_AutoRestartBrokenSession;
    return api_.SteamAPI_ISteamNetworkingMessages_SendMessageToUser(messages_, id, data, uint32(size), flags, 0) ==
           k_EResultOK;
  }

  void Connect(uint64_t peer) override {
    std::lock_guard lock(mutex_);
    if (lost_.erase(peer)) REXLOG_INFO("SPTD online: connecting to {} again", peer);
  }

  void Disconnect(uint64_t peer) override {
    if (stop_) return;
    SteamNetworkingIdentity id{};
    id.SetSteamID64(peer);
    api_.SteamAPI_ISteamNetworkingMessages_CloseSessionWithUser(messages_, id);
  }

  PeerState State(uint64_t peer) const override {
    std::lock_guard lock(mutex_);
    return lost_.count(peer) ? PeerState::Lost : PeerState::Connected;
  }

  int PingMs(uint64_t peer) const override {
    if (stop_) return 0;
    SteamNetworkingIdentity id{};
    id.SetSteamID64(peer);
    SteamNetConnectionRealTimeStatus_t quick{};
    api_.SteamAPI_ISteamNetworkingMessages_GetSessionConnectionInfo(messages_, id, nullptr, &quick);
    return std::max(0, quick.m_nPing);
  }

  void Advertise(const Advert& advert) override {
    Post([this, advert] {
      advert_ = advert;
      advertising_ = true;
      if (lobby_) return PublishAdvert();
      if (!create_call_) create_call_ = api_.SteamAPI_ISteamMatchmaking_CreateLobby(matchmaking_, k_ELobbyTypePublic,
                                                                                     kMaxPlayers);
    });
  }

  void Unadvertise() override {
    Post([this] {
      advertising_ = false;
      if (lobby_) {
        api_.SteamAPI_ISteamMatchmaking_LeaveLobby(matchmaking_, lobby_);
        REXLOG_INFO("SPTD online: Steam lobby {} closed", lobby_);
      }
      lobby_ = 0;
      api_.SteamAPI_ISteamFriends_SetRichPresence(friends_, "connect", nullptr);
    });
  }

  std::vector<Advert> Find(int timeout_ms) override {
    std::unique_lock lock(mutex_);
    found_.clear();
    list_done_ = false;
    lock.unlock();
    Post([this] {
      api_.SteamAPI_ISteamMatchmaking_AddRequestLobbyListStringFilter(matchmaking_, kProductKey, kProductValue,
                                                                      k_ELobbyComparisonEqual);
      api_.SteamAPI_ISteamMatchmaking_AddRequestLobbyListDistanceFilter(matchmaking_,
                                                                        k_ELobbyDistanceFilterWorldwide);
      api_.SteamAPI_ISteamMatchmaking_AddRequestLobbyListResultCountFilter(matchmaking_, 50);
      list_call_ = api_.SteamAPI_ISteamMatchmaking_RequestLobbyList(matchmaking_);
    });
    lock.lock();
    changed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [&] { return list_done_ || stop_.load(); });
    return found_;
  }

  bool Query(uint64_t, Advert&, int) override { return false; }

  void ShowInviteUi() override {
    Post([this] {
      // The overlay is only there when Steam could hook the game's window (not always when the game was started
      // outside Steam, and seldom on Linux): then the player is told the friends list way.
      if (lobby_ && api_.SteamAPI_ISteamUtils_IsOverlayEnabled(utils_)) {
        api_.SteamAPI_ISteamFriends_ActivateGameOverlayInviteDialog(friends_, lobby_);
        return;
      }
      Notice("Invite from your Steam friends list",
             lobby_ ? "The Steam overlay is not available in this window. Open your Steam friends list, right-click "
                      "a friend and choose Invite to Game; or your friend starts the game, right-clicks your name "
                      "and chooses Join Game."
                    : "Your game is not open on Steam yet. Wait a moment in the lobby and try again, or invite from "
                      "your Steam friends list (right-click a friend, Invite to Game).");
    });
  }

  void Shutdown() override {
    if (stop_.exchange(true)) return;
    changed_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (initialized_) {
      if (lobby_) api_.SteamAPI_ISteamMatchmaking_LeaveLobby(matchmaking_, lobby_);
      api_.SteamAPI_ISteamFriends_ClearRichPresence(friends_);
      api_.SteamAPI_Shutdown();
      initialized_ = false;
    }
  }

 private:
  void Post(std::function<void()> task) {
    std::lock_guard lock(mutex_);
    tasks_.push_back(std::move(task));
  }

  // On the Steam thread from here on.

  void RequestJoin(uint64_t lobby) {
    join_lobby_ = lobby;
    api_.SteamAPI_ISteamMatchmaking_RequestLobbyData(matchmaking_, lobby);
  }

  void PublishAdvert() {
    const std::string hex = Hex(EncodeAdvert(advert_));
    const size_t parts = (hex.size() + kAdvertChunk - 1) / kAdvertChunk;
    auto set = [&](const std::string& key, const std::string& value) {
      api_.SteamAPI_ISteamMatchmaking_SetLobbyData(matchmaking_, lobby_, key.c_str(), value.c_str());
    };
    set(kProductKey, kProductValue);
    set(kBuildKey, Fingerprint());
    set("sptd_name", advert_.host_name);
    for (size_t i = 0; i < parts; ++i) set("sptd_a" + std::to_string(i), hex.substr(i * kAdvertChunk, kAdvertChunk));
    set(kAdvertCountKey, std::to_string(parts));
    api_.SteamAPI_ISteamMatchmaking_SetLobbyJoinable(matchmaking_, lobby_, true);
    const std::string connect = "+connect_lobby " + std::to_string(lobby_);
    api_.SteamAPI_ISteamFriends_SetRichPresence(friends_, "connect", connect.c_str());
  }

  // A lobby's advert, when it is this game and build.
  bool ReadAdvert(uint64_t lobby, Advert& out, bool log) {
    auto get = [&](const std::string& key) {
      const char* v = api_.SteamAPI_ISteamMatchmaking_GetLobbyData(matchmaking_, lobby, key.c_str());
      return std::string(v ? v : "");
    };
    if (get(kProductKey) != kProductValue) return false;
    const std::string build = get(kBuildKey);
    other_version_.clear();
    if (build != Fingerprint()) {
      other_version_ = build;
      if (log)
        REXLOG_WARN("SPTD online: {}'s game is another version ({}; this is {})", get("sptd_name"), build,
                    Fingerprint());
      return false;
    }
    const int parts = std::atoi(get(kAdvertCountKey).c_str());
    std::string hex;
    for (int i = 0; i < parts && i < 16; ++i) hex += get("sptd_a" + std::to_string(i));
    std::vector<uint8_t> bytes;
    if (!Unhex(hex, bytes) || !DecodeAdvert(bytes.data(), bytes.size(), out)) return false;
    out.where = lobby;
    return true;
  }

  void Dispatch(const CallbackMsg_t& m) {
    SteamAPICallCompleted_t completed{};
    if (Callback(m, completed)) {
      bool failed = true;
      if (create_call_ && completed.m_hAsyncCall == create_call_) {
        create_call_ = 0;
        LobbyCreated_t created{};
        if (api_.SteamAPI_ManualDispatch_GetAPICallResult(pipe_, completed.m_hAsyncCall, &created, sizeof(created),
                                                          LobbyCreated_t::k_iCallback, &failed) &&
            !failed && created.m_eResult == k_EResultOK) {
          lobby_ = created.m_ulSteamIDLobby;
          REXLOG_INFO("SPTD online: Steam lobby {} open for this game", lobby_);
          if (advertising_) PublishAdvert();
          else Unadvertise();
        } else {
          REXLOG_WARN("SPTD online: Steam could not create a lobby ({}); trying again in 5 seconds",
                      int(created.m_eResult));
          if (advertising_) retry_lobby_ = Clock::now() + std::chrono::seconds(5);
        }
      } else if (list_call_ && completed.m_hAsyncCall == list_call_) {
        list_call_ = 0;
        LobbyMatchList_t list{};
        std::vector<Advert> found;
        if (api_.SteamAPI_ManualDispatch_GetAPICallResult(pipe_, completed.m_hAsyncCall, &list, sizeof(list),
                                                          LobbyMatchList_t::k_iCallback, &failed) &&
            !failed) {
          for (uint32 i = 0; i < list.m_nLobbiesMatching; ++i) {
            Advert a;
            const uint64_t lobby = api_.SteamAPI_ISteamMatchmaking_GetLobbyByIndex(matchmaking_, int(i));
            if (ReadAdvert(lobby, a, false)) found.push_back(std::move(a));
          }
          REXLOG_INFO("SPTD online: Steam lobby list: {} of this game, {} of this build", list.m_nLobbiesMatching,
                      found.size());
        }
        std::lock_guard lock(mutex_);
        found_ = std::move(found);
        list_done_ = true;
        changed_.notify_all();
      }
      return;
    }
    LobbyDataUpdate_t data{};
    if (Callback(m, data)) {
      if (data.m_ulSteamIDLobby == join_lobby_ && data.m_ulSteamIDMember == join_lobby_) {
        join_lobby_ = 0;
        Advert a;
        if (data.m_bSuccess && ReadAdvert(data.m_ulSteamIDLobby, a, true)) {
          sinks_.join(a);
        } else if (!data.m_bSuccess || other_version_.empty()) {
          REXLOG_WARN("SPTD online: Steam lobby {} is not an open game", data.m_ulSteamIDLobby);
          Notice("That game is not open any more",
                 "The game you were invited to has closed or started without you. Ask your friend to host again "
                 "(Xbox LIVE Game, Create New Game) and send a new invite.");
        } else {
          Notice("This game is a different version",
                 "Your friend's game runs a version of South Park: Let's Go Tower Defense Play! Recompiled that "
                 "cannot play with this one (" + other_version_ + ", this is " + Fingerprint() +
                 "). Both players need the latest version: update the port, then try again.");
        }
      }
      return;
    }
    GameLobbyJoinRequested_t join{};
    if (Callback(m, join)) {
      REXLOG_INFO("SPTD online: Steam invite or Join Game for lobby {}", join.m_steamIDLobby.ConvertToUint64());
      return RequestJoin(join.m_steamIDLobby.ConvertToUint64());
    }
    GameRichPresenceJoinRequested_t rich{};
    if (Callback(m, rich)) {
      std::string connect(rich.m_rgchConnect, strnlen(rich.m_rgchConnect, sizeof(rich.m_rgchConnect)));
      if (const uint64_t lobby = LobbyArgument({connect})) RequestJoin(lobby);
      return;
    }
    SteamNetworkingMessagesSessionRequest_t request{};
    if (Callback(m, request)) {  // a player who joined this game's session (the game decides who stays)
      api_.SteamAPI_ISteamNetworkingMessages_AcceptSessionWithUser(messages_, request.m_identityRemote);
      return;
    }
    SteamServersDisconnected_t offline{};
    if (Callback(m, offline)) {
      REXLOG_WARN("SPTD online: lost the connection to Steam ({})", int(offline.m_eResult));
      if (!told_offline_) {
        told_offline_ = true;
        Notice("Steam is offline", "Steam lost its connection, so online games over Steam stop until it is back. "
                                   "Restart the game once Steam is online again.");
      }
      return;
    }
    SteamServersConnected_t online{};
    if (Callback(m, online)) {
      REXLOG_INFO("SPTD online: connected to Steam again");
      told_offline_ = false;
      return;
    }
    SteamShutdown_t closing{};
    if (Callback(m, closing)) {
      REXLOG_WARN("SPTD online: Steam is closing");
      Notice("Steam closed", "Steam was closed, so online games over Steam end. Start Steam, then restart the game.");
      return;
    }
    SteamNetworkingMessagesSessionFailed_t failure{};
    if (Callback(m, failure)) {
      const uint64_t peer = failure.m_info.m_identityRemote.GetSteamID64();
      REXLOG_WARN("SPTD online: Steam connection to {} ended ({} {})", peer, failure.m_info.m_eEndReason,
                  failure.m_info.m_szEndDebug);
      {
        std::lock_guard lock(mutex_);
        lost_.insert(peer);
      }
      sinks_.lost(peer);
    }
  }

  void Run() {
    std::vector<SteamNetworkingMessage_t*> batch(64);
    const auto overlay_check = Clock::now() + std::chrono::seconds(30);
    bool overlay_logged = false;
    while (!stop_) {
      if (!overlay_logged && Clock::now() >= overlay_check) {  // once the window is up: can invites use it?
        overlay_logged = true;
        REXLOG_INFO("SPTD online: Steam overlay {}", api_.SteamAPI_ISteamUtils_IsOverlayEnabled(utils_)
                                                         ? "on (invites open in the game)"
                                                         : "not in this window (invites from the friends list)");
      }
      std::deque<std::function<void()>> tasks;
      {
        std::lock_guard lock(mutex_);
        tasks.swap(tasks_);
      }
      for (auto& t : tasks) t();
      if (retry_lobby_ != Clock::time_point{} && Clock::now() >= retry_lobby_) {
        retry_lobby_ = {};
        if (advertising_ && !lobby_ && !create_call_)
          create_call_ = api_.SteamAPI_ISteamMatchmaking_CreateLobby(matchmaking_, k_ELobbyTypePublic, kMaxPlayers);
      }
      api_.SteamAPI_ManualDispatch_RunFrame(pipe_);
      CallbackMsg_t m{};
      while (api_.SteamAPI_ManualDispatch_GetNextCallback(pipe_, &m)) {
        Dispatch(m);
        api_.SteamAPI_ManualDispatch_FreeLastCallback(pipe_);
      }
      int n;
      bool any = false;
      while ((n = api_.SteamAPI_ISteamNetworkingMessages_ReceiveMessagesOnChannel(messages_, 0, batch.data(),
                                                                                  int(batch.size()))) > 0) {
        any = true;
        for (int i = 0; i < n; ++i) {
          SteamNetworkingMessage_t* msg = batch[i];
          const uint64_t from = msg->m_identityPeer.GetSteamID64();
          {
            std::lock_guard lock(mutex_);
            if (!lost_.empty() && lost_.erase(from))  // the session came back (AutoRestartBrokenSession)
              REXLOG_INFO("SPTD online: {} is back", from);
          }
          if (msg->m_cbSize > 0 && msg->m_pData)
            sinks_.receive(from, static_cast<const uint8_t*>(msg->m_pData), size_t(msg->m_cbSize));
          msg->Release();
        }
      }
      if (sinks_.tick) sinks_.tick();
      if (!any) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  }

  Api api_;
  TransportSinks sinks_;
  bool initialized_ = false;
  HSteamPipe pipe_ = 0;
  ISteamUser* user_ = nullptr;
  ISteamFriends* friends_ = nullptr;
  ISteamUtils* utils_ = nullptr;
  ISteamMatchmaking* matchmaking_ = nullptr;
  ISteamNetworkingMessages* messages_ = nullptr;
  ISteamNetworkingUtils* networking_ = nullptr;
  uint64_t self_ = 0;

  std::thread thread_;
  std::atomic<bool> stop_{false};
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  std::deque<std::function<void()>> tasks_;
  std::vector<Advert> found_;
  bool list_done_ = false;
  std::set<uint64_t> lost_;

  // The Steam thread's own.
  Advert advert_;
  bool advertising_ = false;
  uint64_t lobby_ = 0, join_lobby_ = 0;
  SteamAPICall_t create_call_ = 0, list_call_ = 0;
  Clock::time_point retry_lobby_{};
  std::string other_version_;  // the last ReadAdvert's other build, when that is why it failed
  bool told_offline_ = false;
};

}  // namespace

std::unique_ptr<Transport> StartSteam(const TransportSinks& sinks, Identity& self, std::string& why) {
  auto t = std::make_unique<Steam>(sinks);
  if (!t->Open(self, why)) return nullptr;  // the destructor shuts Steam down again
  return t;
}

}  // namespace sptd::online

#else

namespace sptd::online {
std::unique_ptr<Transport> StartSteam(const TransportSinks&, Identity&, std::string& why) {
  why = "this build has no Steamworks SDK";
  return nullptr;
}
}  // namespace sptd::online

#endif
