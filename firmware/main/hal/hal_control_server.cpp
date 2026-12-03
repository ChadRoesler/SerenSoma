/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
/*
 * LAN control API.
 *
 * A small REST surface over the same robot primitives hal_mcp.cpp exposes to
 * the assistant backend, so tools on your own network can drive the device
 * without going through the cloud. Modelled on
 * xiaozhi-esp32/main/boards/otto-robot/websocket_control_server.cc, but REST
 * rather than websocket because it is far easier to call from a script.
 *
 *   GET  /api/status            battery, wifi, heap, head angles, face name
 *   POST /api/head    {"yaw":0,"pitch":20,"speed":150}
 *   POST /api/led     {"r":0,"g":120,"b":80}
 *   POST /api/leds    {"frame":[[r,g,b],...]} from LED 0 up, or {"index":3,"r":0,"g":50,"b":0} for one
 *   POST /api/settings {} reads them; any of "dimmer", "volume", "brightness" (0~100) saves it on the robot;
 *                     "night": {"dimmer","volume","brightness"} caps them until "night": null. Never saved.
 *   POST /api/emotion {"name":"sleepy","rest":true} also makes it the pose to return to in place of neutral,
 *                     until the next /api/emotion without "rest"
 *   POST /api/emotion {"name":"happy","hold":true} shows it and holds it: until {"hold":false} arrives, no
 *                     touch, react, stroke, reply or neutral changes the pose, and the tries below stay
 *                     on it. While one is held an /api/emotion with no "hold" is refused (409), so a
 *                     hold is only ever let go on purpose. {"name":"neutral","hold":false} lets go.
 *                     /api/status says "held": the pose. Never saved: a reboot lets go.
 *   POST /api/emotion {"name":"happy"} and optionally, to try things out without sending a face:
 *                     "lights":[r,g,b], "lightsPulse":ms, "mouthCycle":ms, "roll":ms,
 *                     "look":{"left":[x,y],"right":[x,y]}, "brow":{"left":[y,tilt],"right":[y,tilt]}
 *   POST /api/say     {"text":"hello"}
 *   GET  /api/photo   a JPEG; the camera is on only for this, red on both sides while it is.
 *                     ?probe=1 runs the same thing and answers with sizes, no picture leaves.
 *   GET  /api/touch-raw?since=<ms>  head sensor readings, lines of "ms zone0 zone1 zone2 gesture"
 *   POST /api/face    a face bundle, X-Face-Crc32: <hex>; it installs on the next boot (face_push.h)
 *   POST /api/face-restore  on the next boot, put the previous face back
 *   POST /api/reboot
 *   POST /api/wake    open the voice channel, the same as a tap, if it's idle
 *   GET  /api/touch-spots  the current face's touch spot names, in order, and what its head touches show
 *   POST /api/react   {"name":"laughing","ms":2000}: show a pose for a moment, then go back
 *   POST /api/twitch  {"eye":"right","lid":"closed","every":[2500,6000],"flutters":3}, or {"off":true}
 *                     tries a twitch on the current pose, until the next emotion
 *   GET/POST /api/touch-probe, GET/POST /api/servo, GET /api/screen-touch: the bench, described
 *                     where they're defined
 *
 * Anything touching the avatar or motion runs under LvglLockGuard: the
 * StackChan update task owns those on core 1 and will corrupt without it.
 *
 * SECURITY: this is an unauthenticated control surface on your LAN unless
 * CONFIG_STACKCHAN_CONTROL_TOKEN is set, in which case every request must
 * carry it in an X-StackChan-Token header.
 */
#include <atomic>
#include <cstdio>
#include <sdkconfig.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/queue.h>
#include "board/hal_bridge.h"
#include "board/stackchan_camera.h"
#include <jpg/image_to_jpeg.h>
#ifdef CONFIG_STACKCHAN_CAMERA
#endif
#include "ram_map.h"
#include "face_push.h"
#include "touch_log.h"
#include "soma_config.h"
#include "hal_appendages.h"
#include "sd_assets.h"
#include "hal.h"
#include <wifi_manager.h>
#include <mooncake_log.h>
#include <sdkconfig.h>

static const std::string_view _tag = "HAL-Control";

#ifdef CONFIG_STACKCHAN_CONTROL_SERVER

#include <esp_http_server.h>
#include <esp_wifi.h>
#include <esp_err.h>
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <driver/gpio.h>
#include <driver/ledc.h>
#include <driver/uart.h>
#include <cJSON.h>
#include <board.h>
#include <display/display.h>
#include <stackchan/stackchan.h>
#include <apps/common/common.h>
#include <cstring>
#include <cstdlib>
#include <string>
#include <set>
#include <mutex>
#include <vector>

using namespace stackchan;

namespace {

httpd_handle_t _server = nullptr;

bool token_ok(httpd_req_t* req)
{
    // soma.yaml's token, else the build's. See soma_config.h.
    const std::string& expected = soma_config::control_token();
    if (expected.empty()) {
        return true;  // no token configured, open on the LAN
    }

    char got[96] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-StackChan-Token", got, sizeof(got)) != ESP_OK) {
        return false;
    }
    return expected == got;
}

esp_err_t send_json(httpd_req_t* req, cJSON* root, const char* status = "200 OK")
{
    char* text = cJSON_PrintUnformatted(root);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, text ? text : "{}");
    cJSON_free(text);
    cJSON_Delete(root);
    return ESP_OK;
}

// Plain text from a PSRAM buffer: cJSON's small nodes would come out of the very
// internal heap this reports on, and at 5 KB free it would fail to report at all.
esp_err_t send_text_and_free(httpd_req_t* req, char* text, size_t length)
{
    httpd_resp_set_type(req, "text/plain");
    esp_err_t err = text ? httpd_resp_send(req, text, length) : httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
    heap_caps_free(text);
    return err;
}

// Head touch, for /api/touch. Atomics: the head touch task writes, the server task reads.
std::atomic<uint32_t> _touch_pats{0};
std::atomic<uint32_t> _touch_presses{0};
std::atomic<uint32_t> _touch_last_ms{0};

esp_err_t send_error(httpd_req_t* req, const char* status, const char* message)
{
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", false);
    cJSON_AddStringToObject(root, "error", message);
    return send_json(req, root, status);
}

/** @brief Read a JSON body. Caller owns the returned cJSON. */
cJSON* read_body(httpd_req_t* req)
{
    if (req->content_len <= 0 || req->content_len > 1024) {
        return nullptr;
    }

    std::string buffer(req->content_len, '\0');
    int received = httpd_req_recv(req, &buffer[0], req->content_len);
    if (received <= 0) {
        return nullptr;
    }
    buffer.resize(received);
    return cJSON_Parse(buffer.c_str());
}

int json_int(cJSON* root, const char* key, int fallback)
{
    cJSON* item = cJSON_GetObjectItem(root, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}

/* ---------------------------------- Routes --------------------------------- */

const char* reset_reason_name()
{
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON:  return "power on";
        case ESP_RST_EXT:      return "external pin";
        case ESP_RST_SW:       return "software";
        case ESP_RST_PANIC:    return "panic";
        case ESP_RST_INT_WDT:  return "interrupt watchdog";
        case ESP_RST_TASK_WDT: return "task watchdog";
        case ESP_RST_WDT:      return "other watchdog";
        case ESP_RST_DEEPSLEEP: return "deep sleep";
        case ESP_RST_BROWNOUT: return "brownout";
        case ESP_RST_SDIO:     return "sdio";
        case ESP_RST_USB:      return "usb";
        case ESP_RST_JTAG:     return "jtag";
        default:               return "unknown";
    }
}

// Night caps are never saved: the voice server sends them again every minute, so a reboot at night
// stays dim, and the day setting is back the moment they're cleared.
struct NightCap_t {
    bool on        = false;
    int dimmer     = 100;
    int volume     = 100;
    int brightness = 100;
    int light      = 100;  // appendage lights (a flashlight's level); 100 when the sender doesn't say
    int fan        = 100;  // an appendage fan's speed (2 Dec 2026); 100 when the sender doesn't say
};
NightCap_t _night;
int _applied_volume     = -1;
int _applied_brightness = -1;

int capped(int mine, int cap)
{
    return _night.on ? std::min(mine, cap) : mine;
}

void apply_settings()
{
    GetHAL().setRgbDimmer(capped(hal_bridge::soma_setting("dimmer", 100), _night.dimmer));
    // only when it changes: setting the speaker writes flash
    const int volume = capped(hal_bridge::board_get_speaker_volume(), _night.volume);
    if (volume != _applied_volume) {
        hal_bridge::board_set_speaker_volume(volume, false);
        _applied_volume = volume;
    }
    const int brightness = capped(hal_bridge::board_saved_backlight_brightness(), _night.brightness);
    if (brightness != _applied_brightness) {
        hal_bridge::board_set_backlight_brightness(brightness, false);
        _applied_brightness = brightness;
    }
}

void add_settings(cJSON* root)
{
    // Where the per-body settings came from (soma.yaml or the build), never their values.
    cJSON* c = cJSON_AddObjectToObject(root, "config");
    cJSON_AddStringToObject(c, "token", soma_config::control_token_source());
    cJSON_AddStringToObject(c, "voice", soma_config::voice_source());

    cJSON* s = cJSON_AddObjectToObject(root, "settings");
    cJSON_AddNumberToObject(s, "dimmer", hal_bridge::soma_setting("dimmer", 100));
    cJSON_AddNumberToObject(s, "volume", hal_bridge::board_get_speaker_volume());
    cJSON_AddNumberToObject(s, "brightness", hal_bridge::board_saved_backlight_brightness());
    if (_night.on) {
        cJSON* n = cJSON_AddObjectToObject(s, "night");
        cJSON_AddNumberToObject(n, "dimmer", _night.dimmer);
        cJSON_AddNumberToObject(n, "volume", _night.volume);
        cJSON_AddNumberToObject(n, "brightness", _night.brightness);
        cJSON_AddNumberToObject(n, "light", _night.light);
        cJSON_AddNumberToObject(n, "fan", _night.fan);
    } else {
        cJSON_AddNullToObject(s, "night");
    }
    cJSON* a = cJSON_AddObjectToObject(s, "applied");
    cJSON_AddNumberToObject(a, "dimmer", GetHAL().rgbDimmer());
    cJSON_AddNumberToObject(a, "volume", hal_bridge::board_live_speaker_volume());
    cJSON_AddNumberToObject(a, "brightness", hal_bridge::board_get_backlight_brightness());
}

esp_err_t handle_settings(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = req->content_len > 0 ? read_body(req) : nullptr;
    if (body != nullptr) {
        if (cJSON_IsNumber(cJSON_GetObjectItem(body, "dimmer"))) {
            hal_bridge::soma_set_setting("dimmer", uitk::clamp(json_int(body, "dimmer", 100), 0, 100));
        }
        if (cJSON_IsNumber(cJSON_GetObjectItem(body, "volume"))) {
            hal_bridge::board_set_speaker_volume(uitk::clamp(json_int(body, "volume", 70), 0, 100), true);
            _applied_volume = -1;
        }
        if (cJSON_IsNumber(cJSON_GetObjectItem(body, "brightness"))) {
            // 5, not 0: a dark screen in the day looks like a dead robot
            hal_bridge::board_set_backlight_brightness(uitk::clamp(json_int(body, "brightness", 75), 5, 100), true);
            _applied_brightness = -1;
        }
        cJSON* night = cJSON_GetObjectItem(body, "night");
        if (cJSON_IsObject(night)) {
            _night.on         = true;
            _night.dimmer     = uitk::clamp(json_int(night, "dimmer", 100), 0, 100);
            _night.volume     = uitk::clamp(json_int(night, "volume", 100), 0, 100);
            _night.brightness = uitk::clamp(json_int(night, "brightness", 100), 0, 100);
            _night.light      = uitk::clamp(json_int(night, "light", 100), 0, 100);
            _night.fan        = uitk::clamp(json_int(night, "fan", 100), 0, 100);
        } else if (cJSON_IsNull(night) || cJSON_IsFalse(night)) {
            _night.on = false;
        }
        appendages::set_light_cap(_night.on ? _night.light : 100);
        appendages::set_fan_cap(_night.on ? _night.fan : 100);
        cJSON_Delete(body);
    }
    apply_settings();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    add_settings(root);
    return send_json(req, root);
}

esp_err_t handle_status(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "firmware", FIRMWARE_VERSION);
    cJSON_AddNumberToObject(root, "uptimeMs", static_cast<double>(esp_timer_get_time() / 1000));
    cJSON_AddStringToObject(root, "resetReason", reset_reason_name());
    {
        // The network it's on, and how well it hears it (2 Dec 2026: the Status card showed "-" for Wi-Fi).
        // rssi is the same reading the signal icon uses (hal_network.cpp: -65 and up good, -75 and up ok).
        auto& wifi = WifiManager::GetInstance();
        if (!wifi.IsConfigMode() && wifi.IsConnected()) {
            cJSON* w = cJSON_AddObjectToObject(root, "wifi");
            cJSON_AddStringToObject(w, "ssid", wifi.GetSsid().c_str());
            cJSON_AddNumberToObject(w, "rssi", wifi.GetRssi());
        }
    }
    {
        // what each LED was last told to show, rrggbb from LED 0: lets a test read the rails
        char leds[12 * 6 + 1] = {0};
        for (int i = 0; i < 12; i++) {
            uint8_t r, g, b;
            GetHAL().shownRgb(i, r, g, b);
            snprintf(leds + i * 6, 7, "%02x%02x%02x", r, g, b);
        }
        cJSON_AddStringToObject(root, "leds", leds);
    }
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                char rig[72] = {0};
                custom->rigState(rig, sizeof(rig));
                cJSON_AddStringToObject(root, "rig", rig);
                cJSON_AddStringToObject(root, "resting", custom->resting().c_str());
                cJSON_AddStringToObject(root, "held", custom->heldPose().c_str());
            }
        }
    }
    if (*face_push::last_result() != '\0') {
        cJSON_AddStringToObject(root, "facePush", face_push::last_result());
    }
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                cJSON_AddNumberToObject(root, "twitches", custom->twitchCount());
            }
        }
    }
    add_settings(root);
    cJSON_AddNumberToObject(root, "batteryLevel", GetHAL().getBatteryLevel());
    cJSON_AddBoolToObject(root, "charging", GetHAL().isBatteryCharging());
    {
        // What the power chip measures, at this moment. Absent if the chip did not answer.
        hal_bridge::PowerDetail detail;
        if (hal_bridge::board_read_power_detail(detail)) {
            static const char* const kDirections[] = {"standby", "charging", "discharging", "unknown"};
            static const char* const kPhases[]     = {"trickle",          "pre-charge", "constant current",
                                                      "constant voltage", "done",       "not charging",
                                                      "unknown",          "unknown"};
            cJSON* power = cJSON_AddObjectToObject(root, "power");
            cJSON_AddNumberToObject(power, "batteryMv", detail.battery_mv);
            cJSON_AddNumberToObject(power, "usbMv", detail.usb_mv);
            cJSON_AddNumberToObject(power, "systemMv", detail.system_mv);
            cJSON_AddNumberToObject(power, "chipTempC", detail.chip_temp_dc / 10.0);
            cJSON_AddBoolToObject(power, "usbGood", detail.usb_good);
            cJSON_AddBoolToObject(power, "batteryPresent", detail.battery_present);
            cJSON_AddBoolToObject(power, "inputLimited", detail.input_limited);
            cJSON_AddStringToObject(power, "direction", kDirections[detail.direction & 3]);
            cJSON_AddStringToObject(power, "phase", kPhases[detail.phase & 7]);
            char raw[2 * sizeof(detail.raw) + 1];
            for (size_t i = 0; i < sizeof(detail.raw); i++) {
                std::snprintf(raw + 2 * i, 3, "%02x", detail.raw[i]);
            }
            cJSON_AddStringToObject(power, "raw", raw);
            if (detail.monitor_ok) {
                // The sign is the chip's own, and on this body negative is into the battery: settled on
                // the robot on 19 Nov 2026 (-680 mA with the battery climbing). Do not check it against
                // `direction`, which said "charging" that night while the battery was losing 170 mA.
                cJSON_AddNumberToObject(power, "monitorMv", detail.monitor_mv);
                cJSON_AddNumberToObject(power, "monitorMa", detail.monitor_qma / 4.0);
            }
        }
    }
    cJSON_AddNumberToObject(root, "freeInternalHeap",
                            static_cast<double>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
    cJSON_AddNumberToObject(root, "freePsram",
                            static_cast<double>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));

    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            cJSON_AddNumberToObject(root, "yaw", stackchan.motion().yawServo().getCurrentAngle() / 10);
            cJSON_AddNumberToObject(root, "pitch", stackchan.motion().pitchServo().getCurrentAngle() / 10);

            auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar());
            cJSON_AddStringToObject(root, "face", custom ? custom->faceName().c_str() : "default");
        }
    }

    return send_json(req, root);
}

esp_err_t handle_head(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }

    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected a JSON body");
    }

    // Same ranges hal_mcp.cpp advertises to the assistant.
    const int yaw   = json_int(body, "yaw", -9999);
    const int pitch = json_int(body, "pitch", -9999);
    const int speed = uitk::clamp(json_int(body, "speed", 150), 100, 1000);
    cJSON_Delete(body);

    {
        LvglLockGuard lock;
        auto& motion = GetStackChan().motion();
        if (pitch != -9999) {
            motion.pitchServo().moveWithSpeed(uitk::clamp(pitch, 0, 90) * 10, speed);
        }
        if (yaw != -9999) {
            motion.yawServo().moveWithSpeed(uitk::clamp(yaw, -128, 128) * 10, speed);
        }
    }

    mclog::tagInfo(_tag, "head: yaw={} pitch={} speed={}", yaw, pitch, speed);

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

// One rail is LEDs 0-5, the other 6-11. Values stop at 168, the same limit /api/led has.
esp_err_t handle_leds(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected a JSON body");
    }
    constexpr int kLeds = 12;
    cJSON* frame = cJSON_GetObjectItem(body, "frame");
    if (cJSON_IsArray(frame)) {
        const int count = std::min(cJSON_GetArraySize(frame), kLeds);
        for (int i = 0; i < count; i++) {
            cJSON* c = cJSON_GetArrayItem(frame, i);
            if (cJSON_IsArray(c) && cJSON_GetArraySize(c) == 3) {
                GetHAL().setRgbColor(i, uitk::clamp(cJSON_GetArrayItem(c, 0)->valueint, 0, 168),
                                     uitk::clamp(cJSON_GetArrayItem(c, 1)->valueint, 0, 168),
                                     uitk::clamp(cJSON_GetArrayItem(c, 2)->valueint, 0, 168));
            }
        }
    } else {
        const int index = json_int(body, "index", -1);
        if (index < 0 || index >= kLeds) {
            cJSON_Delete(body);
            return send_error(req, "400 Bad Request", "expected a frame, or an index from 0 to 11");
        }
        GetHAL().setRgbColor(index, uitk::clamp(json_int(body, "r", 0), 0, 168), uitk::clamp(json_int(body, "g", 0), 0, 168),
                             uitk::clamp(json_int(body, "b", 0), 0, 168));
    }
    cJSON_Delete(body);
    GetHAL().refreshRgb();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

esp_err_t handle_led(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }

    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected a JSON body");
    }

    const int r = uitk::clamp(json_int(body, "r", 0), 0, 168);
    const int g = uitk::clamp(json_int(body, "g", 0), 0, 168);
    const int b = uitk::clamp(json_int(body, "b", 0), 0, 168);
    cJSON_Delete(body);

    {
        LvglLockGuard lock;
        GetStackChan().leftNeonLight().setColor(r, g, b);
        GetStackChan().rightNeonLight().setColor(r, g, b);
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

esp_err_t handle_emotion(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }

    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected a JSON body");
    }

    cJSON* name = cJSON_GetObjectItem(body, "name");
    if (!cJSON_IsString(name)) {
        cJSON_Delete(body);
        return send_error(req, "400 Bad Request", "expected {\"name\": \"...\"}");
    }

    const std::string emotion = name->valuestring;
    cJSON* lights             = cJSON_GetObjectItem(body, "lights");
    const bool hasLights      = cJSON_IsArray(lights) && cJSON_GetArraySize(lights) == 3;
    int rgb[3]                = {0, 0, 0};
    for (int i = 0; hasLights && i < 3; i++) {
        rgb[i] = uitk::clamp(cJSON_GetArrayItem(lights, i)->valueint, 0, 168);
    }
    const int asked = json_int(body, "lightsPulse", 0);
    const int pulse = asked > 0 ? uitk::clamp(asked, 300, 10000) : 0;

    auto pairOf = [](cJSON* node, const char* side, int lo, int hi, int& a, int& b) {
        cJSON* pair = cJSON_GetObjectItem(node, side);
        if (cJSON_IsArray(pair) && cJSON_GetArraySize(pair) == 2) {
            a = uitk::clamp(cJSON_GetArrayItem(pair, 0)->valueint, lo, hi);
            b = uitk::clamp(cJSON_GetArrayItem(pair, 1)->valueint, lo, hi);
        }
    };
    cJSON* look         = cJSON_GetObjectItem(body, "look");
    cJSON* brow         = cJSON_GetObjectItem(body, "brow");
    const bool hasRig   = cJSON_IsObject(look) || cJSON_IsObject(brow);
    int lookL[2] = {0, 0}, lookR[2] = {0, 0}, browL[2] = {0, 0}, browR[2] = {0, 0};
    if (cJSON_IsObject(look)) {
        pairOf(look, "left", -100, 100, lookL[0], lookL[1]);
        pairOf(look, "right", -100, 100, lookR[0], lookR[1]);
    }
    if (cJSON_IsObject(brow)) {
        pairOf(brow, "left", -3600, 3600, browL[0], browL[1]);
        pairOf(brow, "right", -3600, 3600, browR[0], browR[1]);
    }
    const bool rest      = cJSON_IsTrue(cJSON_GetObjectItem(body, "rest"));
    const cJSON* holdKey = cJSON_GetObjectItem(body, "hold");
    const bool holdSaid  = cJSON_IsBool(holdKey);
    const bool hold      = cJSON_IsTrue(holdKey);
    const int askedCycle = json_int(body, "mouthCycle", 0);
    const int mouthCycle = askedCycle > 0 ? uitk::clamp(askedCycle, 300, 20000) : 0;
    const int askedRoll  = json_int(body, "roll", 0);
    const int roll       = askedRoll > 0 ? uitk::clamp(askedRoll, 300, 5000) : 0;
    cJSON_Delete(body);

    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                if (custom->held() && !holdSaid) {
                    cJSON* refused = cJSON_CreateObject();
                    cJSON_AddBoolToObject(refused, "ok", false);
                    cJSON_AddStringToObject(refused, "error",
                                            "a pose is held; send \"hold\": false to let go, or \"hold\": true to hold this one instead");
                    cJSON_AddStringToObject(refused, "held", custom->heldPose().c_str());
                    return send_json(req, refused, "409 Conflict");
                }
                custom->setHeld(false);  // so the pose below can be set; held again after, if asked
                custom->setResting(rest ? emotion : "");
            }
        }
    }

    // Routed through the display so the sleepy side effects (servo park, idle
    // teardown) still happen, rather than poking the avatar directly.
    auto* display = Board::GetInstance().GetDisplay();
    if (display != nullptr) {
        display->SetEmotion(emotion.c_str());
    }
    if (hasLights || hasRig) {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                if (hasLights) {
                    custom->showLights(rgb[0], rgb[1], rgb[2], pulse);
                }
                if (hasRig) {
                    custom->tryRig({lookL[0], lookL[1]}, {lookR[0], lookR[1]}, {browL[0], browL[1]}, {browR[0], browR[1]}, mouthCycle, roll);
                }
            }
        }
    }

    bool held = false;
    if (hold) {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                custom->setHeld(true);
                held = true;
            }
        }
    }

    mclog::tagInfo(_tag, "emotion: {}{}", emotion, held ? " (held)" : "");

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddStringToObject(root, "emotion", emotion.c_str());
    cJSON_AddBoolToObject(root, "held", held);
    return send_json(req, root);
}

esp_err_t handle_twitch(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }

    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected a JSON body");
    }

    avatar::PoseTwitch_t twitch;
    twitch.on = !cJSON_IsTrue(cJSON_GetObjectItem(body, "off"));
    cJSON* eye = cJSON_GetObjectItem(body, "eye");
    cJSON* lid = cJSON_GetObjectItem(body, "lid");
    if (cJSON_IsString(eye)) {
        twitch.eye = eye->valuestring;
    }
    if (cJSON_IsString(lid)) {
        twitch.lid = lid->valuestring;
    }
    cJSON* every = cJSON_GetObjectItem(body, "every");
    if (cJSON_IsArray(every) && cJSON_GetArraySize(every) == 2) {
        twitch.everyMinMs = uitk::clamp(cJSON_GetArrayItem(every, 0)->valueint, 100, 120000);
        twitch.everyMaxMs = uitk::clamp(cJSON_GetArrayItem(every, 1)->valueint, twitch.everyMinMs, 120000);
    }
    twitch.flutters = uitk::clamp(json_int(body, "flutters", twitch.flutters), 1, 10);
    cJSON_Delete(body);

    uint32_t count = 0;
    bool done      = false;
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                custom->setTwitch(twitch);
                count = custom->twitchCount();
                done  = true;
            }
        }
    }
    if (!done) {
        return send_error(req, "409 Conflict", "the current face has no lids to twitch");
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "on", twitch.on);
    cJSON_AddNumberToObject(root, "twitches", count);
    return send_json(req, root);
}

esp_err_t handle_react(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected a JSON body");
    }
    cJSON* name = cJSON_GetObjectItem(body, "name");
    if (!cJSON_IsString(name)) {
        cJSON_Delete(body);
        return send_error(req, "400 Bad Request", "expected {\"name\": \"...\"}");
    }
    const std::string pose = name->valuestring;
    const int ms           = uitk::clamp(json_int(body, "ms", 2000), 200, 15000);
    cJSON_Delete(body);
    bool held = false;
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                held = custom->held();
                custom->react(pose, ms);  // does nothing while a pose is held
            }
        }
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "held", held);  // true: a pose is held, so this one wasn't shown
    return send_json(req, root);
}

esp_err_t handle_touch_spots(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* root  = cJSON_CreateObject();
    cJSON* names = cJSON_AddArrayToObject(root, "spots");
    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            if (auto* custom = dynamic_cast<avatar::CustomAvatar*>(&stackchan.avatar())) {
                for (const auto& spot : custom->touchSpots()) {
                    cJSON_AddItemToArray(names, cJSON_CreateString(spot.name.c_str()));
                }
                if (!custom->buildups().empty()) {
                    if (cJSON* b = cJSON_Parse(custom->buildups().c_str())) {
                        cJSON_AddItemToObject(root, "buildups", b);
                    }
                }
                if (custom->headDeclared()) {
                    cJSON* head = cJSON_AddObjectToObject(root, "head");
                    for (const auto& kv : custom->headTouches()) {
                        cJSON* one = cJSON_AddObjectToObject(head, kv.first.c_str());
                        cJSON_AddStringToObject(one, "pose", kv.second.pose.c_str());
                        cJSON_AddNumberToObject(one, "ms", kv.second.ms);
                    }
                }
            }
        }
    }
    // The face's own sounds (snd_<name>.ogg on the card), by name: what POST /api/sound plays.
    cJSON* sounds = cJSON_AddArrayToObject(root, "sounds");
    for (const auto& file : sd_assets::names_with_prefix("snd_")) {
        if (file.size() > 8 && file.compare(file.size() - 4, 4, ".ogg") == 0) {
            cJSON_AddItemToArray(sounds, cJSON_CreateString(file.substr(4, file.size() - 8).c_str()));
        }
    }
    return send_json(req, root);
}

/*
 * POST /api/sound {"name": "gasp"}: play one of the face's sounds, snd_<name>.ogg from the card,
 * on the robot itself. No voice channel, no voice server: the clip is already in PSRAM.
 *
 * Its own task, its stack in PSRAM: the player blocks until all but the last second or so is
 * queued, and this server is one task, so playing it here would stall every other call for the
 * length of the clip. One task for the life of the robot, made on the first sound and fed through
 * a one-slot queue: a task that deleted itself after each sound would need a clean-up task out of
 * internal RAM every time. One at a time, and not over a reply being spoken.
 */
std::atomic<bool> _sound_playing{false};
QueueHandle_t _sound_queue = nullptr;

struct SoundJob_t {
    const char* data;
    size_t size;
};

void sound_task(void*)
{
    SoundJob_t job;
    while (true) {
        if (xQueueReceive(_sound_queue, &job, portMAX_DELAY) == pdTRUE) {
            hal_bridge::app_play_sound(std::string_view(job.data, job.size));
            _sound_playing = false;
        }
    }
}

bool sound_player_ready()
{
    if (_sound_queue != nullptr) {
        return true;
    }
    _sound_queue = xQueueCreate(1, sizeof(SoundJob_t));
    if (_sound_queue == nullptr) {
        return false;
    }
    if (xTaskCreatePinnedToCoreWithCaps(sound_task, "sound", 4 * 1024, nullptr, 3, nullptr, 1, MALLOC_CAP_SPIRAM) != pdPASS) {
        vQueueDelete(_sound_queue);
        _sound_queue = nullptr;
        return false;
    }
    return true;
}

esp_err_t handle_sound(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = read_body(req);
    const cJSON* name = cJSON_GetObjectItem(body, "name");
    std::string file;
    if (cJSON_IsString(name) && name->valuestring != nullptr && std::strlen(name->valuestring) <= 24) {
        file = std::string("snd_") + name->valuestring + ".ogg";
    }
    cJSON_Delete(body);
    if (file.empty()) {
        return send_error(req, "400 Bad Request", "expected {\"name\": one of the face's sounds}");
    }
    void* data  = nullptr;
    size_t size = 0;
    if (!sd_assets::get(file, data, size)) {
        return send_error(req, "404 Not Found", "this face has no sound by that name");
    }
    if (hal_bridge::app_is_speaking()) {
        return send_error(req, "409 Conflict", "it's speaking; a sound would talk over it");
    }
    bool idle = false;
    if (!_sound_playing.compare_exchange_strong(idle, true)) {
        return send_error(req, "409 Conflict", "a sound is already playing");
    }
    const SoundJob_t job{static_cast<const char*>(data), size};
    if (!sound_player_ready() || xQueueSend(_sound_queue, &job, 0) != pdTRUE) {
        _sound_playing = false;
        return send_error(req, "503 Service Unavailable", "couldn't start the player");
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "bytes", static_cast<double>(size));
    return send_json(req, root);
}

esp_err_t handle_touch_raw(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    uint32_t since = 0;
    char query[32] = {0}, value[16] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "since", value, sizeof(value)) == ESP_OK) {
        since = std::strtoul(value, nullptr, 10);
    }
    constexpr size_t kCapacity = 48 * 1024;
    char* text                 = static_cast<char*>(heap_caps_malloc(kCapacity, MALLOC_CAP_SPIRAM));
    if (text == nullptr) {
        return send_error(req, "500 Internal Server Error", "out of memory");
    }
    const size_t used = touch_log::read(since, text, kCapacity);
    httpd_resp_set_type(req, "text/plain");
    const esp_err_t err = httpd_resp_send(req, text, used);
    heap_caps_free(text);
    return err;
}

/*
 * The bench: the touch chip and the servos as they are, for charting the pads and testing the neck.
 *
 * GET  /api/touch-probe  every one of the chip's 12 channels right now (the head's gestures read
 *                        three), and the sensitivity, control and channel-hold registers as it holds them
 * POST /api/touch-probe  {"type":"low"|"high","level":0..7} changes the sensitivity until the next
 *                        boot, then answers as GET does
 * GET  /api/servo        each servo's own account: raw position, load, current, voltage, temperature,
 *                        torque, its zero and the limits in force
 * POST /api/servo        any of "lock": true (nothing else moves the head: no idle motion, no nod
 *                        when petted), "hold": true (torque stays on at rest), "torque": false (let go
 *                        now, to turn the head by hand and read where it is). Then answers as GET.
 *                        None of that is saved. Picking the robot up clears "lock": the IMU owns it too.
 *                        {"servo":"yaw"|"pitch","zero":"here"|"default"} is the one thing that IS saved:
 *                        where that servo is now becomes its 0 degrees (or the build's default does),
 *                        the same as the setup menu's home position, one servo at a time.
 */
esp_err_t send_touch_probe(httpd_req_t* req)
{
    touch_bench::Probe_t p{};
    if (!touch_bench::probe(p)) {
        return send_error(req, "503 Service Unavailable", "the touch chip didn't answer");
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "uptimeMs", static_cast<double>(esp_timer_get_time() / 1000));
    cJSON* channels = cJSON_AddArrayToObject(root, "channels");
    for (uint8_t c : p.channels) {
        cJSON_AddItemToArray(channels, cJSON_CreateNumber(c));
    }
    cJSON* s = cJSON_AddObjectToObject(root, "sensitivity");
    cJSON_AddStringToObject(s, "type", p.high ? "high" : "low");
    cJSON_AddNumberToObject(s, "level", p.level);
    cJSON* regs = cJSON_AddArrayToObject(s, "registers");
    for (uint8_t r : p.sensitivity) {
        cJSON_AddItemToArray(regs, cJSON_CreateNumber(r));
    }
    cJSON_AddNumberToObject(root, "ctrl1", p.ctrl1);
    cJSON_AddNumberToObject(root, "ctrl2", p.ctrl2);
    cJSON* hold = cJSON_AddArrayToObject(root, "hold");
    cJSON_AddItemToArray(hold, cJSON_CreateNumber(p.hold[0]));
    cJSON_AddItemToArray(hold, cJSON_CreateNumber(p.hold[1]));
    return send_json(req, root);
}

esp_err_t handle_touch_probe(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    return send_touch_probe(req);
}

esp_err_t handle_touch_tune(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected {\"type\":\"low\"|\"high\",\"level\":0..7}");
    }
    const cJSON* type = cJSON_GetObjectItem(body, "type");
    const bool high   = cJSON_IsString(type) && std::strcmp(type->valuestring, "high") == 0;
    const bool low    = cJSON_IsString(type) && std::strcmp(type->valuestring, "low") == 0;
    const int level   = json_int(body, "level", -1);
    cJSON_Delete(body);
    if (!(high || low) || level < 0 || level > 7) {
        return send_error(req, "400 Bad Request", "expected {\"type\":\"low\"|\"high\",\"level\":0..7}");
    }
    if (!touch_bench::set_sensitivity(high, level)) {
        return send_error(req, "503 Service Unavailable", "the touch chip didn't take it");
    }
    return send_touch_probe(req);
}

/*
 * GET /api/screen-touch  the finger on the screen right now, as the touch driver reports it, and the
 *                        last 16 touches the face saw: where each began and ended and what it was
 *                        read as. For checking the screen against where a finger really is.
 */
esp_err_t handle_screen_touch(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "uptimeMs", static_cast<double>(esp_timer_get_time() / 1000));
    bool down = false;
    lv_point_t at{};
    int width = 0, height = 0;
    {
        LvglLockGuard lock;
        if (lv_display_t* display = lv_display_get_default()) {
            width  = lv_display_get_horizontal_resolution(display);
            height = lv_display_get_vertical_resolution(display);
        }
        for (lv_indev_t* indev = lv_indev_get_next(nullptr); indev != nullptr; indev = lv_indev_get_next(indev)) {
            if (lv_indev_get_type(indev) == LV_INDEV_TYPE_POINTER && lv_indev_get_state(indev) == LV_INDEV_STATE_PRESSED) {
                lv_indev_get_point(indev, &at);
                down = true;
                break;
            }
        }
    }
    cJSON_AddNumberToObject(root, "width", width);
    cJSON_AddNumberToObject(root, "height", height);
    cJSON_AddBoolToObject(root, "down", down);
    if (down) {
        cJSON_AddNumberToObject(root, "x", at.x);
        cJSON_AddNumberToObject(root, "y", at.y);
    }
    screen_touch::Touch_t kept[screen_touch::kKept];
    const int n    = screen_touch::recent(kept);
    cJSON* touches = cJSON_AddArrayToObject(root, "touches");
    for (int i = 0; i < n; i++) {
        cJSON* t = cJSON_CreateObject();
        cJSON_AddNumberToObject(t, "ms", kept[i].ms);
        cJSON_AddNumberToObject(t, "x", kept[i].x0);
        cJSON_AddNumberToObject(t, "y", kept[i].y0);
        cJSON_AddNumberToObject(t, "x1", kept[i].x1);
        cJSON_AddNumberToObject(t, "y1", kept[i].y1);
        cJSON_AddStringToObject(t, "gesture", kept[i].gesture);
        cJSON_AddItemToArray(touches, t);
    }
    return send_json(req, root);
}

// Call under LvglLockGuard: the servo bus belongs to the update task.
void add_servo(cJSON* root, const char* name, motion::Servo& servo)
{
    cJSON* s = cJSON_AddObjectToObject(root, name);
    motion::ServoFeedback_t f;
    const bool ok = servo.readFeedback(f);
    cJSON_AddBoolToObject(s, "ok", ok);
    const auto limit = servo.getAngleLimit();
    cJSON_AddNumberToObject(s, "angle", servo.getCurrentAngle() / 10.0);
    cJSON_AddNumberToObject(s, "angleMin", limit.x / 10.0);
    cJSON_AddNumberToObject(s, "angleMax", limit.y / 10.0);
    cJSON_AddBoolToObject(s, "autoRelease", servo.getAutoTorqueReleaseEnabled());
    if (!ok) {
        return;
    }
    cJSON_AddNumberToObject(s, "raw", f.rawPos);
    cJSON_AddNumberToObject(s, "zero", f.zeroPos);
    cJSON_AddNumberToObject(s, "rawMin", f.rawMin);
    cJSON_AddNumberToObject(s, "rawMax", f.rawMax);
    cJSON_AddNumberToObject(s, "servoMin", f.servoMin);
    cJSON_AddNumberToObject(s, "servoMax", f.servoMax);
    // where the raw position says it is, not held to the limits: what a hand-turned head reads
    cJSON_AddNumberToObject(s, "rawAngle", (f.rawPos - f.zeroPos) * 5.0 / 16.0);
    cJSON_AddNumberToObject(s, "speed", f.speed);
    cJSON_AddNumberToObject(s, "load", f.load);
    cJSON_AddNumberToObject(s, "current", f.current);
    cJSON_AddNumberToObject(s, "voltage", f.voltage / 10.0);
    cJSON_AddNumberToObject(s, "temperature", f.temperature);
    cJSON_AddBoolToObject(s, "moving", f.moving);
    cJSON_AddBoolToObject(s, "torque", f.torque);
}

esp_err_t send_servo(httpd_req_t* req)
{
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "uptimeMs", static_cast<double>(esp_timer_get_time() / 1000));
    {
        LvglLockGuard lock;
        auto& motion = GetStackChan().motion();
        cJSON_AddBoolToObject(root, "locked", motion.isModifyLocked());
        add_servo(root, "yaw", motion.yawServo());
        add_servo(root, "pitch", motion.pitchServo());
    }
    return send_json(req, root);
}

esp_err_t handle_servo(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    return send_servo(req);
}

esp_err_t handle_servo_set(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected any of \"lock\", \"hold\", \"torque\" as true or false");
    }
    const cJSON* lock_it = cJSON_GetObjectItem(body, "lock");
    const cJSON* hold    = cJSON_GetObjectItem(body, "hold");
    const cJSON* torque  = cJSON_GetObjectItem(body, "torque");
    const cJSON* which   = cJSON_GetObjectItem(body, "servo");
    const cJSON* zero    = cJSON_GetObjectItem(body, "zero");
    if (cJSON_IsString(zero)) {
        const bool yaw     = cJSON_IsString(which) && std::strcmp(which->valuestring, "yaw") == 0;
        const bool pitch   = cJSON_IsString(which) && std::strcmp(which->valuestring, "pitch") == 0;
        const bool here    = std::strcmp(zero->valuestring, "here") == 0;
        const bool initial = std::strcmp(zero->valuestring, "default") == 0;
        if (!(yaw || pitch) || !(here || initial)) {
            cJSON_Delete(body);
            return send_error(req, "400 Bad Request", "expected {\"servo\":\"yaw\"|\"pitch\",\"zero\":\"here\"|\"default\"}");
        }
        LvglLockGuard lock;
        auto& motion = GetStackChan().motion();
        auto& servo  = yaw ? motion.yawServo() : motion.pitchServo();
        if (here) {
            servo.setCurrentAngleAsZero();
        } else {
            servo.resetZeroCalibration();
        }
        mclog::tagInfo(_tag, "servo bench: {} zero set to {}", yaw ? "yaw" : "pitch", here ? "where it is" : "the default");
    }
    {
        LvglLockGuard lock;
        auto& motion = GetStackChan().motion();
        if (cJSON_IsBool(lock_it)) {
            motion.setModifyLock(cJSON_IsTrue(lock_it));
        }
        if (cJSON_IsBool(hold)) {
            motion.setAutoTorqueReleaseEnabled(!cJSON_IsTrue(hold));
        }
        if (cJSON_IsBool(torque)) {
            motion.setTorqueEnabled(cJSON_IsTrue(torque));
        }
    }
    mclog::tagInfo(_tag, "servo bench: lock={} hold={} torque={}", cJSON_IsBool(lock_it) ? cJSON_IsTrue(lock_it) : -1,
                   cJSON_IsBool(hold) ? cJSON_IsTrue(hold) : -1, cJSON_IsBool(torque) ? cJSON_IsTrue(torque) : -1);
    cJSON_Delete(body);
    return send_servo(req);
}

struct PhotoJob_t {
    SemaphoreHandle_t done = nullptr;
    uint8_t* jpeg          = nullptr;
    size_t size            = 0;
    int width              = 0;
    int height             = 0;
    size_t heap_while_on   = 0;
    const char* error      = nullptr;
};

// The camera art, up for as long as the sensor is on. The red light lives with the sensor itself.
int show_camera_art()
{
    LvglLockGuard lock;
    auto& stackchan = GetStackChan();
    return stackchan.hasAvatar() ? stackchan.avatar().addNamedDecorator("camera", 0) : -1;
}

void hide_camera_art(int id)
{
    if (id < 0) {
        return;
    }
    LvglLockGuard lock;
    auto& stackchan = GetStackChan();
    if (stackchan.hasAvatar()) {
        stackchan.avatar().removeDecorator(id);
    }
}

// Runs on a PSRAM stack: the JPEG encoder wants more stack than internal RAM should give.
void photo_task(void* arg)
{
    auto* job = static_cast<PhotoJob_t*>(arg);
    const int art = show_camera_art();

    uint8_t* frame = nullptr;
    size_t length  = 0;
    int format     = 0;
    auto* camera   = hal_bridge::camera_open();
    if (camera == nullptr) {
        job->error = "the camera didn't start";
    } else {
        job->heap_while_on = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        auto lock          = camera->TryLockFrame();
        bool captured      = false;
        // a sensor just woken needs a moment to find its exposure
        constexpr int kSettleFrames = 12;
        for (int i = 0; i < kSettleFrames; i++) {
            captured = camera->StreamCaptures();
        }
        if (!captured || camera->GetFrameData() == nullptr) {
            job->error = "the capture failed";
        } else {
            length      = camera->GetFrameSize();
            format      = camera->GetFrameFormat();
            job->width  = camera->GetFrameWidth();
            job->height = camera->GetFrameHeight();
            frame       = static_cast<uint8_t*>(heap_caps_malloc(length, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (frame == nullptr) {
                job->error = "out of memory";
            } else {
                std::memcpy(frame, camera->GetFrameData(), length);
            }
        }
        lock.unlock();
    }
    hal_bridge::camera_close();  // off before encoding: the picture's taken, and the RAM comes back
    hide_camera_art(art);

    if (frame != nullptr) {
        if (!image_to_jpeg(frame, length, job->width, job->height, (v4l2_pix_fmt_t)format, 60, &job->jpeg, &job->size) ||
            job->jpeg == nullptr) {
            job->error = "the jpeg failed";
        }
        heap_caps_free(frame);
    }

    xSemaphoreGive(job->done);
    vTaskSuspend(nullptr);  // the handler deletes this task, which frees its stack
}

esp_err_t handle_photo(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    // the mic channel holds the RAM the camera needs
    if (!hal_bridge::is_xiaozhi_idle()) {
        return send_error(req, "409 Conflict", "busy talking: the mic channel has to close first");
    }
    constexpr size_t kNeedFree = 42 * 1024;
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < kNeedFree) {
        return send_error(req, "503 Service Unavailable", "not enough memory for the camera right now");
    }

    char query[32] = {0};
    bool probe     = false;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        probe = std::strstr(query, "probe=1") != nullptr;
    }

    PhotoJob_t job;
    job.done = xSemaphoreCreateBinary();
    if (job.done == nullptr) {
        return send_error(req, "500 Internal Server Error", "out of memory");
    }
    TaskHandle_t task = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(photo_task, "photo", 16 * 1024, &job, 3, &task, 1, MALLOC_CAP_SPIRAM) != pdPASS) {
        vSemaphoreDelete(job.done);
        return send_error(req, "500 Internal Server Error", "could not start the photo task");
    }
    if (xSemaphoreTake(job.done, pdMS_TO_TICKS(30000)) != pdTRUE) {
        // the task still holds job, which lives on this stack: this is not recoverable in place
        ESP_LOGE("HAL-Control", "photo task hung, rebooting");
        esp_restart();
    }
    vTaskDeleteWithCaps(task);
    vSemaphoreDelete(job.done);

    if (job.error != nullptr) {
        free(job.jpeg);
        return send_error(req, "500 Internal Server Error", job.error);
    }

    if (probe) {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddBoolToObject(root, "ok", true);
        cJSON_AddNumberToObject(root, "width", job.width);
        cJSON_AddNumberToObject(root, "height", job.height);
        cJSON_AddNumberToObject(root, "jpegBytes", job.size);
        cJSON_AddNumberToObject(root, "heapWhileOn", job.heap_while_on);
        cJSON_AddNumberToObject(root, "heapAfter", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        free(job.jpeg);
        return send_json(req, root);
    }

    httpd_resp_set_type(req, "image/jpeg");
    esp_err_t err = httpd_resp_send(req, reinterpret_cast<const char*>(job.jpeg), job.size);
    free(job.jpeg);
    return err;
}

/**
 * Wi-Fi fully awake while it lives, then back to what it was. Idle, the firmware keeps the radio in
 * its deepest power save (it wakes only for beacons), which is fine for a status call and hopeless
 * for a 1.5 MB upload: the sender's TCP backs off and the receive times out (8 Nov 2026). Restores
 * the level it found, so a voice call's own setting survives a face sent in the middle of it.
 */
struct WifiAwake_t {
    wifi_ps_type_t was = WIFI_PS_NONE;
    bool got           = false;
    WifiAwake_t()
    {
        got = esp_wifi_get_ps(&was) == ESP_OK;
        esp_wifi_set_ps(WIFI_PS_NONE);
    }
    ~WifiAwake_t()
    {
        if (got) {
            esp_wifi_set_ps(was);
        }
    }
};

/*
 * Taking a face is its own task. This server is one task, and a bundle takes it a good twelve
 * seconds at full speed; meanwhile the voice server polls once a second and Psycheion every five,
 * and those requests piled up in a network stack with very little RAM until the upload itself
 * starved (8 Nov 2026: 15 KB/s and a reset with them running, 120 KB/s with them paused). Handed
 * to a worker (IDF's async requests), the server answers everyone else at once while it runs.
 *
 * The worker's stack is internal RAM, not PSRAM: the flash can't be erased or written from a task
 * whose stack is in PSRAM. It's made for one upload and gone after (6 KB, for those seconds).
 */
std::atomic<bool> _face_busy{false};

struct FaceJob_t {
    httpd_req_t* req;
    uint32_t crc;
};

esp_err_t receive_face(httpd_req_t* req, uint32_t crc)
{
    WifiAwake_t awake;

    if (!face_push::begin(req->content_len)) {
        return send_error(req, "400 Bad Request", "no room for a bundle that size");
    }

    constexpr size_t kBuffer = 4096;
    char* buffer             = static_cast<char*>(heap_caps_malloc(kBuffer, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (buffer == nullptr) {
        return send_error(req, "500 Internal Server Error", "out of memory");
    }

    size_t remaining = req->content_len;
    int timeouts     = 0;
    bool ok          = true;
    while (ok && remaining > 0) {
        const int got = httpd_req_recv(req, buffer, std::min(remaining, kBuffer));
        if (got == HTTPD_SOCK_ERR_TIMEOUT) {
            ok = ++timeouts <= 5;
            continue;
        }
        ok = got > 0 && face_push::write(buffer, got);
        if (ok) {
            timeouts = 0;
            remaining -= got;
        }
    }
    heap_caps_free(buffer);

    if (!ok || !face_push::commit(crc)) {
        return send_error(req, "400 Bad Request", "the upload was cut short or failed its checksum");
    }
    mclog::tagInfo(_tag, "face bundle waiting: {} bytes", req->content_len);

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "bytes", req->content_len);
    return send_json(req, root);
}

void face_task(void* arg)
{
    auto* job = static_cast<FaceJob_t*>(arg);
    receive_face(job->req, job->crc);
    httpd_req_async_handler_complete(job->req);
    delete job;
    _face_busy = false;
    vTaskDelete(nullptr);   // an internal-RAM task: the idle task frees it
}

esp_err_t handle_face(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    char crc_text[12] = {0};
    if (req->content_len <= 0 || httpd_req_get_hdr_value_str(req, "X-Face-Crc32", crc_text, sizeof(crc_text)) != ESP_OK) {
        return send_error(req, "400 Bad Request", "expected a bundle and an X-Face-Crc32 header");
    }
    const uint32_t crc = std::strtoul(crc_text, nullptr, 16);

    bool idle = false;
    if (!_face_busy.compare_exchange_strong(idle, true)) {
        return send_error(req, "409 Conflict", "a face is already on its way in");
    }
    httpd_req_t* copy = nullptr;
    if (httpd_req_async_handler_begin(req, &copy) != ESP_OK) {
        _face_busy = false;
        return send_error(req, "503 Service Unavailable", "couldn't take it on just now");
    }
    auto* job = new FaceJob_t{copy, crc};
    if (xTaskCreatePinnedToCore(face_task, "face_rx", 6 * 1024, job, 4, nullptr, 1) != pdPASS) {
        delete job;
        send_error(copy, "503 Service Unavailable", "not enough memory to take a face just now");
        httpd_req_async_handler_complete(copy);
        _face_busy = false;
    }
    return ESP_OK;
}

esp_err_t handle_face_restore(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    if (!face_push::request_restore()) {
        return send_error(req, "500 Internal Server Error", "could not mark it");
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

esp_err_t handle_wake(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    if (!hal_bridge::is_xiaozhi_ready() || !hal_bridge::is_xiaozhi_idle()) {
        return send_error(req, "409 Conflict", "the channel isn't idle");
    }
    hal_bridge::toggle_xiaozhi_chat_state();
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

// A moment later, so the answer gets out first.
bool schedule_reboot()
{
    static esp_timer_handle_t timer = nullptr;
    if (timer == nullptr) {
        esp_timer_create_args_t args = {};
        args.callback                = [](void*) { esp_restart(); };
        args.name                    = "reboot";
        if (esp_timer_create(&args, &timer) != ESP_OK) {
            return false;
        }
    }
    esp_timer_stop(timer);  // a second ask restarts the countdown rather than failing
    return esp_timer_start_once(timer, 500 * 1000) == ESP_OK;
}

esp_err_t handle_reboot(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    if (!schedule_reboot()) {
        return send_error(req, "500 Internal Server Error", "could not schedule it");
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

/**
 * The appendages (docs/appendages.md, hal_appendages.cpp). GET /api/appendages lists them;
 * POST /api/appendages/<name> runs one of that kind's actions: {"action": "...", ...}.
 */
esp_err_t handle_appendages(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddItemToObject(root, "appendages", appendages::list());
    // The kinds this build carries and their versions (2 Dec 2026): what Soma checks a list against.
    cJSON_AddItemToObject(root, "builtIn", appendages::built_in());
    return send_json(req, root);
}

/** GET /api/appendages/events?after=N: the buttons' presses, releases and holds since seq N (30 Nov 2026). */
esp_err_t handle_appendage_events(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    char query[32] = {0};
    char value[12] = {0};
    uint32_t after = 0;
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "after", value, sizeof(value)) == ESP_OK) {
        after = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
    }
    cJSON* root = appendages::events(after);
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

esp_err_t handle_appendage_act(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    constexpr const char* kPrefix = "/api/appendages/";
    std::string name              = req->uri + std::strlen(kPrefix);
    name                          = name.substr(0, name.find('?'));
    cJSON* body                   = read_body(req);
    if (!cJSON_IsObject(body)) {
        cJSON_Delete(body);
        return send_error(req, "400 Bad Request", "expected {\"action\": \"...\"}");
    }
    cJSON* root = cJSON_CreateObject();
    std::string error;
    const char* status = appendages::act(name, body, root, error);
    cJSON_Delete(body);
    if (status != nullptr) {
        cJSON_Delete(root);
        return send_error(req, status, error.c_str());
    }
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

/**
 * BENCH ONLY, 18 Nov 2026: who is on the internal I2C bus, for a stack being put together
 * (the core's own chips, the body's, the fan module's). With no body it scans and lists every
 * address that answers. {"addr", "reg", "len": 1..16} reads registers. The only thing it will
 * write is the fan module's on/off and speed (0x18, registers 0x00 and 0x20, 0..100): the
 * power chip is on this bus too, and a stray write there can switch the robot's rails off.
 */
esp_err_t handle_bench_i2c(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body     = req->content_len > 0 ? read_body(req) : nullptr;
    const int addr  = json_int(body, "addr", -1);
    const int reg   = json_int(body, "reg", -1);
    const int len   = uitk::clamp(json_int(body, "len", 1), 1, 16);
    const int write = json_int(body, "write", -1);
    cJSON_Delete(body);

    i2c_master_bus_handle_t bus = hal_bridge::board_get_i2c_bus();
    if (bus == nullptr) {
        return send_error(req, "500 Internal Server Error", "no I2C bus");
    }

    if (addr < 0) {
        cJSON* root  = cJSON_CreateObject();
        cJSON* found = cJSON_AddArrayToObject(root, "found");
        for (int a = 0x08; a <= 0x77; a++) {
            if (i2c_master_probe(bus, a, 20) == ESP_OK) {
                char hex[8];
                std::snprintf(hex, sizeof(hex), "0x%02x", a);
                cJSON_AddItemToArray(found, cJSON_CreateString(hex));
            }
        }
        cJSON_AddBoolToObject(root, "ok", true);
        return send_json(req, root);
    }

    if (addr < 0x08 || addr > 0x77 || reg < 0 || reg > 0xFF) {
        return send_error(req, "400 Bad Request", "addr 0x08..0x77 and reg 0..255, as numbers");
    }
    if (write >= 0 && !(addr == 0x18 && (reg == 0x00 || reg == 0x20) && write <= 100)) {
        return send_error(req, "403 Forbidden", "this writes only the fan: addr 24, reg 0 (on/off) or 32 (speed), 0..100");
    }

    i2c_device_config_t cfg     = {};
    cfg.dev_addr_length         = I2C_ADDR_BIT_LEN_7;
    cfg.device_address          = static_cast<uint16_t>(addr);
    cfg.scl_speed_hz            = 100000;
    i2c_master_dev_handle_t dev = nullptr;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "could not open that address");
    }
    uint8_t data[16]  = {0};
    const uint8_t r   = static_cast<uint8_t>(reg);
    esp_err_t err     = ESP_OK;
    if (write >= 0) {
        const uint8_t out[2] = {r, static_cast<uint8_t>(write)};
        err                  = i2c_master_transmit(dev, out, sizeof(out), 100);
    } else {
        err = i2c_master_transmit_receive(dev, &r, 1, data, len, 100);
    }
    i2c_master_bus_rm_device(dev);
    if (err != ESP_OK) {
        return send_error(req, "502 Bad Gateway", "nothing at that address answered");
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    if (write >= 0) {
        cJSON_AddNumberToObject(root, "wrote", write);
    } else {
        char hex[2 * sizeof(data) + 1] = {0};
        cJSON* bytes                   = cJSON_AddArrayToObject(root, "bytes");
        for (int i = 0; i < len; i++) {
            std::snprintf(hex + 2 * i, 3, "%02x", data[i]);
            cJSON_AddItemToArray(bytes, cJSON_CreateNumber(data[i]));
        }
        cJSON_AddStringToObject(root, "hex", hex);
    }
    return send_json(req, root);
}

/**
 * The CoreS3's ambient light sensor (LTR-553ALS, 0x23 on the internal bus). Nothing in this
 * firmware read it before 19 Nov 2026; it sits in standby from power-on. Added to measure how
 * bright the flashlight really is at each level: the sensor adds up light over 100 ms, so a
 * chopped light reads as its average, which is what an eye sees.
 *
 * GET /api/ambient[?gain=1|2|4|8|48|96] wakes it on first use (or changes its gain) and answers
 * with the two raw counts: ch0 is visible plus infrared, ch1 infrared alone, 0 to 65535 each.
 * Counts, not lux: for comparing one light against itself the count is the honest number, and
 * the lux formula depends on the window over the sensor. saturated means lower the gain or
 * back the light off.
 */
esp_err_t handle_ambient(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    i2c_master_bus_handle_t bus = hal_bridge::board_get_i2c_bus();
    if (bus == nullptr) {
        return send_error(req, "500 Internal Server Error", "no I2C bus");
    }

    static int active_gain = 0;  // 0: still in standby
    int gain               = active_gain > 0 ? active_gain : 1;
    char query[32]         = {0};
    char value[8]          = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
        httpd_query_key_value(query, "gain", value, sizeof(value)) == ESP_OK) {
        gain = std::atoi(value);
    }
    int code = -1;
    switch (gain) {
        case 1:  code = 0; break;
        case 2:  code = 1; break;
        case 4:  code = 2; break;
        case 8:  code = 3; break;
        case 48: code = 6; break;
        case 96: code = 7; break;
        default: break;
    }
    if (code < 0) {
        return send_error(req, "400 Bad Request", "gain is 1, 2, 4, 8, 48 or 96");
    }

    i2c_device_config_t cfg     = {};
    cfg.dev_addr_length         = I2C_ADDR_BIT_LEN_7;
    cfg.device_address          = 0x23;
    cfg.scl_speed_hz            = 100000;
    i2c_master_dev_handle_t dev = nullptr;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "could not open the sensor's address");
    }
    esp_err_t err = ESP_OK;
    if (gain != active_gain) {
        const uint8_t rate[2] = {0x85, 0x01};  // add up for 100 ms, a new reading every 100 ms
        const uint8_t on[2]   = {0x80, static_cast<uint8_t>((code << 2) | 0x01)};
        err                   = i2c_master_transmit(dev, rate, sizeof(rate), 100);
        if (err == ESP_OK) {
            err = i2c_master_transmit(dev, on, sizeof(on), 100);
        }
        if (err == ESP_OK) {
            active_gain = gain;
            vTaskDelay(pdMS_TO_TICKS(250));  // its wake-up, then two whole readings, so the first answer is real
        }
    }
    // CH1 then CH0, low byte first, then the status byte: the chip holds a reading still while
    // it is read in this order.
    uint8_t data[5]   = {0};
    const uint8_t reg = 0x88;
    if (err == ESP_OK) {
        err = i2c_master_transmit_receive(dev, &reg, 1, data, sizeof(data), 100);
    }
    i2c_master_bus_rm_device(dev);
    if (err != ESP_OK) {
        active_gain = 0;
        return send_error(req, "502 Bad Gateway", "the light sensor did not answer");
    }

    const int ch1 = data[0] | (data[1] << 8);
    const int ch0 = data[2] | (data[3] << 8);
    cJSON* root   = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "ch0", ch0);
    cJSON_AddNumberToObject(root, "ch1", ch1);
    cJSON_AddNumberToObject(root, "gain", gain);
    cJSON_AddBoolToObject(root, "valid", (data[4] & 0x80) == 0);
    cJSON_AddBoolToObject(root, "saturated", ch0 >= 65535 || ch1 >= 65535);
    cJSON_AddNumberToObject(root, "status", data[4]);
    return send_json(req, root);
}

/**
 * BENCH ONLY, 18 Nov 2026: one line to the LLM module and whatever comes back, to prove the
 * serial link before the ears get a real driver (appendages.md, step 7). The module's own
 * silkscreen puts its TX on G18 and its RX on G17 for a CoreS3, so this side receives on 18
 * and sends on 17, 115200 8N1, a line of JSON each way.
 * {"line": "...", "ms": 200..5000}; with no line it sends the module's ping.
 */
// Which of the module's units the robot's API may reach (Psycheion, 21 Nov 2026: the first lock only
// fenced sys, so any other unit, M5's ears included, went through). A unit not named here is refused,
// so one nobody has thought about yet stays out. camera and vlm read a camera on the module and stay
// out until the red light knows about them.
static const char* const kModuleUnits[] = {"sys", "ganglion", "audio", "kws", "vad", "asr", "whisper",
                                           "llm", "tts", "melotts", "yolo"};
// The ones that capture sound. A setup forwarded to one opens the module's mic, so the status light
// shows it until that task's exit. The ganglion joins when it listens: its objects "ganglion.listen...".
static const char* const kCaptureUnits[] = {"audio", "kws", "vad", "asr", "whisper"};

namespace {
std::mutex _mic_tasks_lock;
std::set<std::string> _mic_tasks;   // capture tasks set up through here: "kws.1001", or "kws" if no id came back

bool named_in(const char* const* list, size_t n, const std::string& name)
{
    for (size_t i = 0; i < n; i++) {
        if (name == list[i]) {
            return true;
        }
    }
    return false;
}

std::string unit_of(const std::string& work_id)
{
    return work_id.substr(0, work_id.find('.'));
}

// After a line went out: a capture setup adds its task (from the answer's work_id, or the bare unit if
// none came back, which only an exit on that unit clears); an exit takes it away. Fails toward lit.
void follow_mic(const std::string& work_id, const std::string& action, const std::string& object,
                const std::string& answer)
{
    const std::string unit = unit_of(work_id);
    const bool capture     = named_in(kCaptureUnits, sizeof(kCaptureUnits) / sizeof(kCaptureUnits[0]), unit) ||
                         (unit == "ganglion" && object.rfind("ganglion.listen", 0) == 0);
    std::lock_guard<std::mutex> guard(_mic_tasks_lock);
    if (action == "setup" && capture) {
        std::string task = unit;
        size_t at = 0;
        while (at < answer.size()) {
            const size_t end = answer.find('\n', at);
            const std::string one = answer.substr(at, end == std::string::npos ? std::string::npos : end - at);
            at = end == std::string::npos ? answer.size() : end + 1;
            cJSON* reply = cJSON_Parse(one.c_str());
            const cJSON* wid = cJSON_GetObjectItem(reply, "work_id");
            if (cJSON_IsString(wid) && unit_of(wid->valuestring) == unit && std::strchr(wid->valuestring, '.')) {
                task = wid->valuestring;
            }
            cJSON_Delete(reply);
        }
        _mic_tasks.insert(task);
    } else if (action == "exit" && !_mic_tasks.empty()) {
        _mic_tasks.erase(work_id);
        _mic_tasks.erase(unit);
    }
    hal_bridge::set_module_mic(!_mic_tasks.empty());
}
}  // namespace

esp_err_t handle_bench_llm(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = req->content_len > 0 ? read_body(req) : nullptr;
    std::string line = R"({"request_id":"bench","work_id":"sys","action":"ping","object":"None","data":"None"})";
    cJSON* asked     = cJSON_GetObjectItem(body, "line");
    if (cJSON_IsString(asked) && asked->valuestring[0] != '\0') {
        line = asked->valuestring;
    }
    const int ms = uitk::clamp(json_int(body, "ms", 1500), 200, 5000);
    cJSON_Delete(body);

    std::string sent_work, sent_action, sent_object;

    // The module's sys unit runs shell commands as root (sys.bashexec) and writes files
    // (sys.push). Forwarded blind, that made the robot's token a root shell on the module
    // (found 19 Nov 2026). So a line is one JSON object, alone, and the sys unit gets only the
    // actions that read; the rest need a bench build made with SOMA_LLM_BENCH_ROOT.
    {
        const char* why = nullptr;
        if (line.find_first_of("\r\n") != std::string::npos) {
            why = "one line: a line break would let a second command ride along";
        }
        cJSON* cmd = why ? nullptr : cJSON_ParseWithOpts(line.c_str(), nullptr, true);
        if (!why && !cJSON_IsObject(cmd)) {
            why = "a line is one JSON object and nothing after it";
        }
        if (!why) {
            const cJSON* work   = cJSON_GetObjectItem(cmd, "work_id");
            const cJSON* action = cJSON_GetObjectItem(cmd, "action");
            if (!cJSON_IsString(work) || !cJSON_IsString(action)) {
                why = "a line needs a work_id and an action";
            } else if (!named_in(kModuleUnits, sizeof(kModuleUnits) / sizeof(kModuleUnits[0]), unit_of(work->valuestring))) {
                why = "not a unit the robot's API reaches: sys, ganglion, audio, kws, vad, asr, whisper, llm, tts, melotts, yolo";
            } else if (std::string(work->valuestring) == "sys") {
                static const char* kReads[] = {"ping", "hwinfo", "lsmode", "lstask", "version"};
                bool allowed = false;
                for (const char* a : kReads) {
                    allowed = allowed || std::string(action->valuestring) == a;
                }
#ifndef SOMA_LLM_BENCH_ROOT
                if (!allowed) {
                    why = "the sys unit takes only ping, hwinfo, lsmode, lstask and version from here";
                }
#endif
            }
        }
        if (!why) {
            const cJSON* object = cJSON_GetObjectItem(cmd, "object");
            sent_work   = cJSON_GetObjectItem(cmd, "work_id")->valuestring;
            sent_action = cJSON_GetObjectItem(cmd, "action")->valuestring;
            sent_object = cJSON_IsString(object) ? object->valuestring : "";
        }
        cJSON_Delete(cmd);
        if (why) {
            return send_error(req, "403 Forbidden", why);
        }
    }

    // Opened for this one call and closed after it: left open, the driver holds about 5.5 KB of
    // internal RAM, which is more than the camera has to spare (measured 19 Nov 2026).
    {
        uart_config_t cfg = {};
        cfg.baud_rate     = 115200;
        cfg.data_bits     = UART_DATA_8_BITS;
        cfg.parity        = UART_PARITY_DISABLE;
        cfg.stop_bits     = UART_STOP_BITS_1;
        cfg.flow_ctrl     = UART_HW_FLOWCTRL_DISABLE;
        cfg.source_clk    = UART_SCLK_DEFAULT;
        if (uart_driver_install(UART_NUM_2, 4096, 0, 0, nullptr, 0) != ESP_OK || uart_param_config(UART_NUM_2, &cfg) != ESP_OK ||
            uart_set_pin(UART_NUM_2, GPIO_NUM_17, GPIO_NUM_18, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
            uart_driver_delete(UART_NUM_2);
            return send_error(req, "500 Internal Server Error", "the serial port to the module would not open");
        }
    }

    // What was already waiting says as much as the answer: a module that is booting talks unasked.
    std::string waiting;
    std::string answer;
    char chunk[256];
    int got = 0;
    while (waiting.size() < 2048 && (got = uart_read_bytes(UART_NUM_2, chunk, sizeof(chunk), pdMS_TO_TICKS(20))) > 0) {
        waiting.append(chunk, got);
    }
    line += "\n";
    uart_write_bytes(UART_NUM_2, line.data(), line.size());
    const int64_t until = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
    while (esp_timer_get_time() < until && answer.size() < 4096) {
        got = uart_read_bytes(UART_NUM_2, chunk, sizeof(chunk), pdMS_TO_TICKS(50));
        if (got > 0) {
            answer.append(chunk, got);
        } else if (!answer.empty() && answer.back() == '\n') {
            break;  // a whole line, and then quiet
        }
    }
    uart_driver_delete(UART_NUM_2);
    follow_mic(sent_work, sent_action, sent_object, answer);

    // Bytes that are not text would break the JSON this goes out in; a wrong baud rate looks like that.
    auto printable = [](std::string& text) {
        int odd = 0;
        for (char& c : text) {
            const unsigned char u = static_cast<unsigned char>(c);
            if ((u < 0x20 && c != '\n' && c != '\r' && c != '\t') || u >= 0x7F) {
                c = '?';
                odd++;
            }
        }
        return odd;
    };
    const int odd_waiting = printable(waiting);
    const int odd_answer  = printable(answer);

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddNumberToObject(root, "waitedMs", ms);
    cJSON_AddNumberToObject(root, "bytes", static_cast<double>(answer.size()));
    cJSON_AddNumberToObject(root, "notText", odd_answer);
    cJSON_AddStringToObject(root, "received", answer.c_str());
    cJSON_AddNumberToObject(root, "waitingBytes", static_cast<double>(waiting.size()));
    cJSON_AddNumberToObject(root, "waitingNotText", odd_waiting);
    cJSON_AddStringToObject(root, "waiting", waiting.c_str());
    {
        // What the status light is following: the module's capture tasks set up through here.
        std::lock_guard<std::mutex> guard(_mic_tasks_lock);
        cJSON* mic = cJSON_AddArrayToObject(root, "micTasks");
        for (const std::string& task : _mic_tasks) {
            cJSON_AddItemToArray(mic, cJSON_CreateString(task.c_str()));
        }
        cJSON_AddBoolToObject(root, "micOpen", !_mic_tasks.empty());
    }
    return send_json(req, root);
}

/**
 * soma.yaml over the network: what seren-soma uses to set up a robot that is
 * already on Wi-Fi. Same keys, same rules (see soma_config.h). Answers with the
 * names of what was saved, never the values. Everything here is read at boot,
 * so "reboot": true is how it takes effect; a new token is only asked for after.
 */
esp_err_t handle_config(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }
    cJSON* body = read_body(req);
    if (!cJSON_IsObject(body)) {
        cJSON_Delete(body);
        return send_error(req, "400 Bad Request", "expected a JSON object of soma.yaml keys");
    }
    std::vector<std::string> changed;
    soma_config::apply_json(body, changed);
    const bool reboot = cJSON_IsTrue(cJSON_GetObjectItem(body, "reboot"));
    cJSON_Delete(body);

    cJSON* root  = cJSON_CreateObject();
    cJSON* names = cJSON_AddArrayToObject(root, "changed");
    for (const auto& name : changed) {
        cJSON_AddItemToArray(names, cJSON_CreateString(name.c_str()));
    }
    const bool rebooting = reboot && schedule_reboot();
    cJSON_AddBoolToObject(root, "ok", true);
    cJSON_AddBoolToObject(root, "rebooting", rebooting);
    return send_json(req, root);
}

esp_err_t handle_say(httpd_req_t* req)
{
    if (!token_ok(req)) {
        return send_error(req, "401 Unauthorized", "bad or missing token");
    }

    cJSON* body = read_body(req);
    if (body == nullptr) {
        return send_error(req, "400 Bad Request", "expected a JSON body");
    }

    cJSON* text = cJSON_GetObjectItem(body, "text");
    if (!cJSON_IsString(text)) {
        cJSON_Delete(body);
        return send_error(req, "400 Bad Request", "expected {\"text\": \"...\"}");
    }

    const std::string message = text->valuestring;
    cJSON_Delete(body);

    {
        LvglLockGuard lock;
        auto& stackchan = GetStackChan();
        if (stackchan.hasAvatar()) {
            stackchan.avatar().setSpeech(message);
        }
    }

    cJSON* root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    return send_json(req, root);
}

}  // namespace

namespace {

void start_httpd();

/** @brief WiFi can come up via mooncake's setup app or via xiaozhi's
 *  WifiBoard. Binding to the IP event covers both. */
void on_got_ip(void* arg, esp_event_base_t base, int32_t id, void* data)
{
    (void)arg;
    (void)base;
    (void)id;
    auto* event = static_cast<ip_event_got_ip_t*>(data);
    mclog::tagInfo(_tag, "got ip " IPSTR ", starting control server", IP2STR(&event->ip_info.ip));
    start_httpd();
}

void start_httpd()
{
    if (_server != nullptr) {
        return;
    }

    httpd_config_t config   = HTTPD_DEFAULT_CONFIG();
    config.server_port      = CONFIG_STACKCHAN_CONTROL_PORT;
    config.ctrl_port        = CONFIG_STACKCHAN_CONTROL_PORT + 1;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.max_uri_handlers = 36;  // 32 routes (30 Nov 2026); past the cap a route silently fails to register
    // For /api/appendages/<name>. A route with no * in it still matches only itself.
    config.uri_match_fn = httpd_uri_match_wildcard;
#ifdef CONFIG_STACKCHAN_CAMERA
    config.stack_size = 8192;  // the JPEG encoder runs on this task
#else
    config.stack_size = 5120;
#endif

    if (httpd_start(&_server, &config) != ESP_OK) {
        mclog::tagError(_tag, "failed to start control server");
        _server = nullptr;
        return;
    }

    static const auto handle_ram = [](httpd_req_t* req) -> esp_err_t {
        if (!token_ok(req)) {
            return send_error(req, "401 Unauthorized", "bad or missing token");
        }
        size_t length = 0;
        char* text    = ram_map::report(length);
        return send_text_and_free(req, text, length);
    };
    static const auto handle_log = [](httpd_req_t* req) -> esp_err_t {
        if (!token_ok(req)) {
            return send_error(req, "401 Unauthorized", "bad or missing token");
        }
        size_t length = 0;
        char* text    = ram_map::recent_log(length);
        return send_text_and_free(req, text, length);
    };

    static const auto handle_touch = [](httpd_req_t* req) -> esp_err_t {
        if (!token_ok(req)) {
            return send_error(req, "401 Unauthorized", "bad or missing token");
        }
        char text[96];
        const uint32_t last = _touch_last_ms.load();
        const uint32_t ago  = last ? GetHAL().millis() - last : 0;
        int n = std::snprintf(text, sizeof(text), "{\"ok\":true,\"pats\":%u,\"presses\":%u,\"ms_ago\":%u}",
                              (unsigned)_touch_pats.load(), (unsigned)_touch_presses.load(), (unsigned)ago);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_send(req, text, n);
    };

    static const httpd_uri_t routes[] = {
        {"/api/touch", HTTP_GET, handle_touch, nullptr},
        {"/api/photo", HTTP_GET, handle_photo, nullptr},
        {"/api/touch-raw", HTTP_GET, handle_touch_raw, nullptr},
        {"/api/react", HTTP_POST, handle_react, nullptr},
        {"/api/touch-spots", HTTP_GET, handle_touch_spots, nullptr},
        {"/api/status", HTTP_GET, handle_status, nullptr},
        {"/api/ram", HTTP_GET, handle_ram, nullptr},
        {"/api/log", HTTP_GET, handle_log, nullptr},
        {"/api/head", HTTP_POST, handle_head, nullptr},
        {"/api/led", HTTP_POST, handle_led, nullptr},
        {"/api/leds", HTTP_POST, handle_leds, nullptr},
        {"/api/emotion", HTTP_POST, handle_emotion, nullptr},
        {"/api/say", HTTP_POST, handle_say, nullptr},
        {"/api/twitch", HTTP_POST, handle_twitch, nullptr},
        {"/api/face", HTTP_POST, handle_face, nullptr},
        {"/api/face-restore", HTTP_POST, handle_face_restore, nullptr},
        {"/api/reboot", HTTP_POST, handle_reboot, nullptr},
        {"/api/wake", HTTP_POST, handle_wake, nullptr},
        {"/api/settings", HTTP_POST, handle_settings, nullptr},
        {"/api/config", HTTP_POST, handle_config, nullptr},
        {"/api/sound", HTTP_POST, handle_sound, nullptr},
        {"/api/touch-probe", HTTP_GET, handle_touch_probe, nullptr},
        {"/api/touch-probe", HTTP_POST, handle_touch_tune, nullptr},
        {"/api/servo", HTTP_GET, handle_servo, nullptr},
        {"/api/servo", HTTP_POST, handle_servo_set, nullptr},
        {"/api/screen-touch", HTTP_GET, handle_screen_touch, nullptr},
        {"/api/appendages", HTTP_GET, handle_appendages, nullptr},
        {"/api/appendages/events", HTTP_GET, handle_appendage_events, nullptr},
        {"/api/ambient", HTTP_GET, handle_ambient, nullptr},
        {"/api/appendages/*", HTTP_POST, handle_appendage_act, nullptr},
        {"/api/bench-llm", HTTP_POST, handle_bench_llm, nullptr},
        {"/api/bench-i2c", HTTP_POST, handle_bench_i2c, nullptr},
    };
    for (const auto& route : routes) {
        httpd_register_uri_handler(_server, &route);
    }

    mclog::tagInfo(_tag, "control server on port {} ({})", CONFIG_STACKCHAN_CONTROL_PORT,
                   soma_config::control_token().empty() ? "NO AUTH - LAN open" : "token required");
}

}  // namespace

void Hal::startControlServer()
{
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;

    // the saved light level, from the first frame
    setRgbDimmer(hal_bridge::soma_setting("dimmer", 100));

    // every appendage pin low, before the network can ask for anything
    appendages::start();

    onHeadPetGesture.connect([this](HeadPetGesture gesture) {
        if (gesture == HeadPetGesture::SwipeForward || gesture == HeadPetGesture::SwipeBackward) {
            _touch_pats++;
            _touch_last_ms = millis();
        } else if (gesture == HeadPetGesture::Press) {
            _touch_presses++;
            _touch_last_ms = millis();
        }
    });

    // The default loop may not exist this early. Creating it is idempotent --
    // ESP_ERR_INVALID_STATE just means somebody got there first.
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        mclog::tagError(_tag, "esp_event_loop_create_default failed: {}", esp_err_to_name(err));
        return;
    }

    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_got_ip, nullptr, nullptr);
    if (err != ESP_OK) {
        mclog::tagError(_tag, "could not bind IP_EVENT_STA_GOT_IP: {}", esp_err_to_name(err));
        return;
    }
    mclog::tagInfo(_tag, "waiting for an IP to start the control server");

    // Already online (a warm reboot, or this ran late) -- do not wait.
    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t info = {};
    if (netif != nullptr && esp_netif_get_ip_info(netif, &info) == ESP_OK && info.ip.addr != 0) {
        start_httpd();
    }
}

void Hal::stopControlServer()
{
    if (_server != nullptr) {
        httpd_stop(_server);
        _server = nullptr;
        mclog::tagInfo(_tag, "control server stopped");
    }
}

#else /* CONFIG_STACKCHAN_CONTROL_SERVER */

void Hal::startControlServer()
{
}

void Hal::stopControlServer()
{
}

#endif
