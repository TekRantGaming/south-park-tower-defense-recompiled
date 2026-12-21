// Online notices in the game's window: a wide box with the heading, the text wrapped to fit and an OK button. The
// SDK's own prompt sizes itself to the title, too narrow for a paragraph. While it shows the pad is the box's (the
// game's input hooks ask OnlineNoticeSwallowsPad): A, B or Start closes it, as do OK, Enter, Escape and a click.

#include "online_notice.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>

#include <imgui.h>

#include <rex/ui/ui_system.h>

namespace sptd {
namespace {

using Clock = std::chrono::steady_clock;

std::atomic<int> g_open{0};          // notices showing
std::atomic<bool> g_close{false};    // a pad press asked the front one to close
std::atomic<bool> g_swallow{false};  // the game gets no pad until every button is up
std::atomic<int64_t> g_closed_at{0};  // Clock ticks when the last notice closed
std::atomic<int> g_current{0};        // the notice that shows: a newer one replaces it

class NoticeDialog final : public rex::ui::DialogBase {
 public:
  NoticeDialog(std::string heading, std::string body, int id)
      : heading_(std::move(heading)), body_(std::move(body)), id_(id) {
    ++g_open;
    g_close = false;  // a press meant for an earlier notice
    g_swallow = true;
  }
  ~NoticeDialog() override {
    g_closed_at = Clock::now().time_since_epoch().count();
    --g_open;
  }

  bool Draw(ImGuiIO& io) override {
    if (id_ != g_current) return false;
    if (g_close.exchange(false)) return false;
    const float width = io.DisplaySize.x * 0.82f;
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, io.DisplaySize.y * 0.9f));
    ImGui::SetNextWindowFocus();
    const std::string title = heading_ + "###sptd_online_notice" + std::to_string(id_);
    bool open = true;
    ImGui::Begin(title.c_str(), nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoMove);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(body_.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Button("OK (A)", ImVec2(ImGui::GetFontSize() * 7, 0))) open = false;
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) ||
        ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
        ImGui::IsKeyPressed(ImGuiKey_Escape, false))
      open = false;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsWindowHovered()) open = false;
    ImGui::End();
    return open;
  }

 private:
  std::string heading_, body_;
  int id_;
};

}  // namespace

bool OnlineNoticeSwallowsPad() {
  if (!g_swallow) return false;
  if (g_open > 0) return true;
  // Closed (OK, Enter, a click...) and no pad state read since: let go after half a second all the same.
  if (Clock::now().time_since_epoch().count() - g_closed_at.load() >
      std::chrono::duration_cast<Clock::duration>(std::chrono::milliseconds(500)).count())
    g_swallow = false;
  return g_swallow;
}

void OnlineNoticeKey(uint16_t vk, bool down) {
  if (down && g_open > 0 && (vk == 0x5800 || vk == 0x5801 || vk == 0x5814)) g_close = true;  // VK_PAD_A, B, START
}

void OnlineNoticePad(uint16_t buttons) {
  static uint16_t last = 0;
  const uint16_t pressed = buttons & ~last;
  last = buttons;
  if (g_open > 0 && (pressed & (0x1000 | 0x2000 | 0x0010))) g_close = true;
  if (g_open == 0 && buttons == 0) g_swallow = false;
}

void ShowOnlineNotice(rex::ui::IUISystem& ui, const std::string& heading, const std::string& body) {
  rex::ui::IUISystem* system = &ui;
  ui.PostTask([system, heading, body] {
    static int next_id = 0;
    g_current = ++next_id;  // the one showing closes on its next frame
    if (!heading.empty()) system->AddDialog(std::make_unique<NoticeDialog>(heading, body, next_id));
  });
}

}  // namespace sptd
