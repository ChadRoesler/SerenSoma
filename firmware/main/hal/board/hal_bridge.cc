/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
#include "hal_bridge.h"
#include "stackchan_display.h"
#include <esp_log.h>
#include <esp_err.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <driver/gpio.h>
#include <esp_event.h>
#include <application.h>
#include <board.h>
#include <display.h>
#include <mutex>
#include <assets.h>
#include <settings.h>
#include <esp_random.h>
#include <string>
#include <string_view>
#include <vector>
#include <hal/sd_assets.h>
#include <hal/soma_config.h>

static const char* _tag = "HAL_BRIDGE";

static constexpr std::string_view _xiaozhi_config_nvs_ns                           = "xiaozhi";
static constexpr std::string_view _xiaozhi_config_idle_shutdown_time_key           = "idle_sec";
static constexpr std::string_view _xiaozhi_config_allow_shutdown_when_charging_key = "ext_pwr";
static constexpr std::string_view _xiaozhi_config_idle_random_movement_key         = "idle_lv";
static constexpr std::string_view _xiaozhi_config_start_ai_agent_on_boot_key       = "boot_ai";

namespace hal_bridge {

/* -------------------------------------------------------------------------- */
/*                            State and touch point                           */
/* -------------------------------------------------------------------------- */

static std::mutex _mutex;
static Data_t _data;

void lock()
{
    _mutex.lock();
}

void unlock()
{
    _mutex.unlock();
}

Data_t& get_data()
{
    return _data;
}

void set_touch_point(int num, int x, int y)
{
    std::lock_guard<std::mutex> lock(_mutex);
    _data.touchPoint.num = num;
    _data.touchPoint.x   = x;
    _data.touchPoint.y   = y;
}

TouchPoint_t get_touch_point()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _data.touchPoint;
}

bool is_xiaozhi_mode()
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _data.isXiaozhiMode;
}

void set_xiaozhi_mode(bool mode)
{
    std::lock_guard<std::mutex> lock(_mutex);
    _data.isXiaozhiMode = mode;
}

/* -------------------------------------------------------------------------- */
/*                                   Display                                  */
/* -------------------------------------------------------------------------- */
#define DISPLAY_TYPE StackChanAvatarDisplay

lv_disp_t* display_get_lvgl_display()
{
    auto display = static_cast<DISPLAY_TYPE*>(Board::GetInstance().GetDisplay());
    return display->GetLvglDisplay();
}

void disply_lvgl_lock()
{
    auto display = static_cast<DISPLAY_TYPE*>(Board::GetInstance().GetDisplay());
    display->LvglLock();
}

void disply_lvgl_unlock()
{
    auto display = static_cast<DISPLAY_TYPE*>(Board::GetInstance().GetDisplay());
    display->LvglUnlock();
}

/* -------------------------------------------------------------------------- */
/*                                 Application                                */
/* -------------------------------------------------------------------------- */

void xiaozhi_board_init()
{
    // Init board
    auto& board = Board::GetInstance();
}

void setup_display_ui()
{
    Board::GetInstance().GetDisplay()->SetupUI();
}

void start_xiaozhi_app()
{
    set_xiaozhi_mode(true);

    // Initialize and run the application
    auto& app = Application::GetInstance();
    app.Initialize();
    app.Run();  // This function runs the main event loop and never returns
}

XiaozhiConfig_t get_xiaozhi_config()
{
    XiaozhiConfig_t config;

    Settings settings(_xiaozhi_config_nvs_ns.data(), false);
    config.idleShutdownTimeSeconds = settings.GetInt(_xiaozhi_config_idle_shutdown_time_key.data(),
                                                     static_cast<int>(config.idleShutdownTimeSeconds));
    config.allowShutdownWhenCharging =
        settings.GetBool(_xiaozhi_config_allow_shutdown_when_charging_key.data(), config.allowShutdownWhenCharging);
    config.idleRandomMovementLevel =
        settings.GetInt(_xiaozhi_config_idle_random_movement_key.data(), config.idleRandomMovementLevel);
    config.startAiAgentOnBoot =
        settings.GetBool(_xiaozhi_config_start_ai_agent_on_boot_key.data(), config.startAiAgentOnBoot);

    return config;
}

void set_xiaozhi_config(const XiaozhiConfig_t& config)
{
    Settings settings(_xiaozhi_config_nvs_ns.data(), true);
    settings.SetInt(_xiaozhi_config_idle_shutdown_time_key.data(), config.idleShutdownTimeSeconds);
    settings.SetBool(_xiaozhi_config_allow_shutdown_when_charging_key.data(), config.allowShutdownWhenCharging);
    settings.SetInt(_xiaozhi_config_idle_random_movement_key.data(), config.idleRandomMovementLevel);
    settings.SetBool(_xiaozhi_config_start_ai_agent_on_boot_key.data(), config.startAiAgentOnBoot);
}

void app_play_sound(const std::string_view& sound)
{
    auto& app = Application::GetInstance();
    app.PlaySound(sound);
}

}  // namespace hal_bridge

/*
 * The robot's stock prompts ("upgrading the system") are clips built into the firmware. A face can
 * bring its own: snd_<name>.ogg on the card plays in place of the stock one, and when the card has
 * several (snd_<name>_1.ogg, snd_<name>_2.ogg, ...) one is picked at random each time. No card, or no
 * such file, and the stock clip plays as it always did. So no voice is built into the firmware, and
 * what the robot says travels with the face. Today the one name is "upgrade".
 *
 * Declared in Xiaozhi's application.cc, which is why it sits outside the namespace.
 */
std::string_view soma_card_prompt(const char* name)
{
    const std::string prefix = std::string("snd_") + name;
    std::vector<std::string> mine;
    for (const auto& file : sd_assets::names_with_prefix(prefix)) {
        // snd_upgrade.ogg or snd_upgrade_<anything>.ogg, and not snd_upgraded.ogg
        const std::string rest = file.substr(prefix.size());
        if (rest == ".ogg" || (rest.size() > 5 && rest[0] == '_' && rest.compare(rest.size() - 4, 4, ".ogg") == 0)) {
            mine.push_back(file);
        }
    }
    if (mine.empty()) {
        return {};
    }
    void* data  = nullptr;
    size_t size = 0;
    const std::string& pick = mine[esp_random() % mine.size()];
    if (!sd_assets::get(pick, data, size) || data == nullptr || size == 0) {
        return {};
    }
    ESP_LOGI("SomaPrompt", "%s: playing %s from the card (1 of %u)", name, pick.c_str(), (unsigned)mine.size());
    return std::string_view(static_cast<const char*>(data), size);  // the card's assets stay in PSRAM for the session
}

namespace hal_bridge {

bool app_is_speaking()
{
    return Application::GetInstance().GetDeviceState() == kDeviceStateSpeaking;
}

}  // namespace hal_bridge

/**
 * The robot's own token, for the check-in (25 Nov 2026, docs/bodies.md step 2): Xiaozhi's ota.cc sends
 * it as X-StackChan-Token, so a voice server with several bodies knows which one is checking in by
 * what it holds, not by its address. Empty (no token saved or built in) sends nothing, as before.
 * Declared in Xiaozhi's ota.cc, which is why it sits outside the namespace.
 */
const char* soma_body_token()
{
    return soma_config::control_token().c_str();
}


