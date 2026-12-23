// gamelogic/ui/update_prompt.cpp
// Copyright Rien Gupta <rgupta9@scu.edu>
// BSD 3-Clause

#include "gamelogic/ui/update_prompt.h"

#include <chrono>
#include <cstdio>

#include <rex/hook.h>

#include "core/export.h"
#include "core/logging.h"
#include "core/memory_helpers.h"
#include "core/quit_client.h"
#include "gamelogic/ui/hud_api.h"
#include "gamelogic/ui/menu_common.h"
#include "goliath/ui/name_crc.h"
#include "platform/update_api.h"

REX_EXTERN(__imp__eot_HUDSavegameSelect_UpdateActive); // (this r3, dt f1)

namespace eot::ui::update {
namespace {

using clock = std::chrono::steady_clock;

constexpr uint32_t kConfigSize = 320;
constexpr uint32_t kTextSize = 96;
constexpr uint32_t kYesNoVtable = 0x8808840C;
constexpr uint32_t kYesNoChoice = 100;
constexpr uint32_t kYesNoYes = 1;
constexpr uint32_t kTitleOff = 32;
constexpr uint32_t kBodyOff = 84;
// The save screen has finished opening before a window goes over it.
constexpr uint32_t kSettleFrames = 30;
constexpr float kFailedSeconds = 8.0f;

enum class Popup { kNone, kOffer, kRestart };

Popup g_popup = Popup::kNone;
uint32_t g_block = 0;
uint32_t g_frames = 0;
clock::time_point g_menu_seen{};
bool g_offered = false;
bool g_restart_offered = false;
bool g_failed_seen = false;
clock::time_point g_failed_at{};
bool g_noticed = false;

eot_update_info Poll() {
  static const auto poll = reinterpret_cast<void (*)(eot_update_info *)>(HostEntryPoint("eot_update_poll"));
  eot_update_info info{};
  if (poll)
    poll(&info);
  return info;
}

void Accept() {
  static const auto accept = reinterpret_cast<void (*)()>(HostEntryPoint("eot_update_accept"));
  if (accept)
    accept();
}

bool Block(const PPCContext &ctx, uint8_t *base) {
  if (!g_block)
    g_block = AllocGuest(ctx, base, kConfigSize + kTextSize);
  return g_block != 0;
}

bool Open(const PPCContext &ctx, uint8_t *base, Popup which, const char *title, const char *body) {
  const uint32_t title_string = hud::FindString(ctx, base, NameCrc(title));
  const uint32_t body_string = hud::FindString(ctx, base, NameCrc(body));
  if (!title_string || !body_string || !Block(ctx, base))
    return false;
  for (uint32_t off = 0; off < kConfigSize; off += 4)
    eot::mem::store<uint32_t>(g_block + off, 0);
  PPCContext call = ctx;
  call.r3.u32 = g_block;
  __imp__eot_YesNoWindow_InitConfig(call, base);
  eot::mem::store<uint32_t>(g_block, kYesNoVtable);
  eot::mem::store<uint32_t>(g_block + kTitleOff, title_string);
  eot::mem::store<uint32_t>(g_block + kBodyOff, body_string);
  eot::mem::store<uint32_t>(g_block + kYesNoCfgWindow, hud::Find(ctx, base, NameCrc("Reeot_LeaveWindow")));
  eot::mem::store<uint32_t>(g_block + kYesNoCfgYes, hud::Find(ctx, base, NameCrc("Reeot_LeaveYes")));
  eot::mem::store<uint32_t>(g_block + kYesNoCfgNo, hud::Find(ctx, base, NameCrc("Reeot_LeaveNo")));
  call = ctx;
  call.r3.u32 = g_block;
  __imp__eot_YesNoWindow_Open(call, base);
  if (call.r3.u32 == 0xFFFFFFFFu)
    return false;
  g_popup = which;
  EOT_INFO("[update] asked: {}", title);
  return true;
}

void Menu(const PPCContext &ctx, uint8_t *base) {
  const auto now = clock::now();
  if (now - g_menu_seen > std::chrono::milliseconds(500))
    g_frames = 0;
  g_menu_seen = now;
  if (++g_frames < kSettleFrames || g_popup != Popup::kNone)
    return;
  const eot_update_info info = Poll();
  if (info.state == EOT_UPDATE_AVAILABLE && !g_offered) {
    const bool app = (info.flags & EOT_UPDATE_APP) != 0;
    g_offered = Open(ctx, base, Popup::kOffer, app ? "REEOT_UPDATE_TITLE" : "REEOT_CONTENT_TITLE",
                     app ? "REEOT_UPDATE_BODY" : "REEOT_CONTENT_BODY");
  } else if (info.state == EOT_UPDATE_READY && !g_restart_offered) {
    g_restart_offered = Open(ctx, base, Popup::kRestart, "REEOT_READY_TITLE", "REEOT_READY_BODY");
  }
}

}

void Tick(const PPCContext &ctx, uint8_t *base) {
  const eot_update_info info = Poll();
  char line[kTextSize] = {};
  if (info.state == EOT_UPDATE_DOWNLOADING) {
    std::snprintf(line, sizeof(line), "Downloading update   %d%% of %d MB", info.percent, info.megabytes);
  } else if (info.state == EOT_UPDATE_READY && g_popup == Popup::kNone) {
    std::snprintf(line, sizeof(line), "Update installed. Restart the game to finish.");
  } else if (info.state == EOT_UPDATE_FAILED) {
    if (!g_failed_seen) {
      g_failed_seen = true;
      g_failed_at = clock::now();
    }
    if (std::chrono::duration<float>(clock::now() - g_failed_at).count() < kFailedSeconds)
      std::snprintf(line, sizeof(line), "The update could not be installed.");
  }
  if (!line[0] && !g_noticed)
    return;
  const uint32_t root = hud::Find(ctx, base, NameCrc("Reeot_UpdateNotice"));
  if (root == hud::kNoWindow || !Block(ctx, base))
    return;
  if ((line[0] != 0) != g_noticed) {
    g_noticed = line[0] != 0;
    hud::Activate(ctx, base, root, g_noticed);
  }
  if (!line[0])
    return;
  const uint32_t text = g_block + kConfigSize;
  uint32_t n = 0;
  for (uint32_t i = 0; line[i] && n < kTextSize - 1; ++i)
    eot::mem::store<uint8_t>(text + n++, static_cast<uint8_t>(line[i]));
  eot::mem::store<uint8_t>(text + n, 0);
  const uint32_t window = hud::Find(ctx, base, NameCrc("Reeot_UpdateText"));
  if (window != hud::kNoWindow)
    hud::Call(ctx, base, hud::kTextWndSetString, window, text);
}

bool Asking() { return g_popup != Popup::kNone; }

bool PopupClosed(uint32_t config, uint32_t choice) {
  if (!g_block || config != g_block || g_popup == Popup::kNone)
    return false;
  const Popup which = g_popup;
  g_popup = Popup::kNone;
  const bool yes = choice == kYesNoYes;
  EOT_INFO("[update] answered {}", yes ? "yes" : "no");
  if (yes && which == Popup::kOffer)
    Accept();
  else if (yes && which == Popup::kRestart)
    RestartProcessFromModule();
  return true;
}

}

REX_HOOK_RAW(eot_HUDSavegameSelect_UpdateActive) {
  __imp__eot_HUDSavegameSelect_UpdateActive(ctx, base);
  eot::ui::update::Menu(ctx, base);
}
