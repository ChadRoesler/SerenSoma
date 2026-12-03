/*
 * SPDX-License-Identifier: MIT
 */
/*
 * The registry: reads the saved list (WHERE each appendage is plugged), hands each line to its kind,
 * checks the claims, and sets them up. WHAT kinds there are is the build's: each one is a component
 * under firmware/appendages/ (2 Dec 2026), and a line of a kind this build doesn't carry is refused
 * at boot, by name, with the kinds it does carry. The kinds' own code (flashlight, button, pixel,
 * fan) lives with them; this file only checks and routes.
 */
#include "hal_appendages.h"
#include "appendage_kind.h"
#include "board/hal_bridge.h"
#include "soma_config.h"
#include <cJSON.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr const char* kTag = "APPENDAGES";

constexpr size_t kMaxAppendages = 8;
constexpr size_t kMaxName       = 24;

// The pins nothing in the body uses (docs/appendages.md, the audit and the schematics, 18 Nov 2026):
// Port A (G1, G2) and Port B (G8, G9). G17 and G18 (Port C) came off on 30 Nov 2026: they are the
// LLM module's serial link, and a Unit Key plugged in there would short that line to ground on a press.
constexpr int kFreePins[] = {1, 2, 8, 9};
constexpr const char* kFreePinWords = "the body leaves 1, 2 (Port A) and 8, 9 (Port B)";

// Polled kinds (buttons) are read every 10 ms by one task.
constexpr int kPollMs = 10;

struct Appendage_t {
    std::string name;
    std::string kind;
    std::string side;
    bool ok = false;
    std::string error;
    std::unique_ptr<appendages::Instance> one;  // null when refused before its kind made it
};

// Filled once in start(), never resized after.
std::vector<Appendage_t> _all;

std::string trim(const std::string& s)
{
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) {
        ++a;
    }
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) {
        --b;
    }
    return s.substr(a, b - a);
}

bool is_free_pin(int pin)
{
    return std::find(std::begin(kFreePins), std::end(kFreePins), pin) != std::end(kFreePins);
}

void refuse(Appendage_t& a, const std::string& why)
{
    if (a.ok || a.error.empty()) {
        a.error = why;
    }
    a.ok = false;
}

std::string carried_words()
{
    std::string out;
    for (const appendages::Kind& k : appendages::kinds()) {
        out += (out.empty() ? "" : ", ") + std::string(k.name);
    }
    return out.empty() ? "none" : out;
}

/** @brief One saved line, "name: kind key=value ...", made by its kind but not set up. */
Appendage_t read_line(const std::string& line)
{
    Appendage_t a;
    const size_t colon = line.find(':');
    a.name             = trim(line.substr(0, colon));
    std::string rest   = colon == std::string::npos ? "" : trim(line.substr(colon + 1));
    a.ok               = true;

    if (a.name.empty() || a.name.size() > kMaxName ||
        a.name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos) {
        refuse(a, "a name is 1 to 24 of a-z, 0-9, _ and -");
    }

    std::vector<std::string> words;
    size_t at = 0;
    while (at < rest.size()) {
        const size_t space = rest.find_first_of(" \t", at);
        const size_t end   = space == std::string::npos ? rest.size() : space;
        if (end > at) {
            words.push_back(rest.substr(at, end - at));
        }
        at = end + 1;
    }
    if (words.empty()) {
        refuse(a, "no kind: a line is \"name: kind key=value ...\"");
        return a;
    }
    a.kind                        = words[0];
    const appendages::Kind* kind = appendages::find_kind(a.kind);
    if (kind == nullptr) {
        refuse(a, "this build has no kind \"" + a.kind + "\"; it carries: " + carried_words() +
                      ". Build one with it from Soma's Firmware tab");
        return a;
    }

    appendages::Line parsed;
    parsed.name = a.name;
    parsed.kind = a.kind;
    for (size_t i = 1; i < words.size(); i++) {
        const size_t eq         = words[i].find('=');
        const std::string key   = words[i].substr(0, eq);
        const std::string value = eq == std::string::npos ? "" : words[i].substr(eq + 1);
        if (key == "side") {
            a.side = value;
        } else {
            parsed.opts.emplace_back(key, value);
        }
    }
    std::string error;
    a.one = kind->make(parsed, error);
    if (a.one == nullptr) {
        refuse(a, error.empty() ? std::string("a ") + kind->usage : error);
        return a;
    }
    a.one->name = a.name;
    for (int pin : a.one->pins()) {
        if (!is_free_pin(pin)) {
            refuse(a, "pin " + std::to_string(pin) + " is not free: " + kFreePinWords);
        }
    }
    return a;
}

std::vector<appendages::Instance*> working()
{
    std::vector<appendages::Instance*> out;
    for (Appendage_t& a : _all) {
        if (a.ok && a.one) {
            out.push_back(a.one.get());
        }
    }
    return out;
}

// One task reads every polled appendage, so a press never waits on a request and a request never waits on a press.
void poll_task(void*)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(kPollMs));
        std::lock_guard<std::mutex> guard(appendages::lock());
        const int64_t now = esp_timer_get_time();
        for (Appendage_t& a : _all) {
            if (a.ok && a.one && a.one->polled()) {
                a.one->poll(now);
            }
        }
    }
}

}  // namespace

void appendages::start()
{
    std::lock_guard<std::mutex> guard(lock());
    if (!_all.empty()) {
        return;
    }
    set_i2c_bus_getter(hal_bridge::board_get_i2c_bus);
    for (const Kind& k : kinds()) {
        ESP_LOGI(kTag, "built in: %s %s", k.name, k.version);
    }
    const std::string saved = soma_config::appendages();
    size_t at               = 0;
    while (at < saved.size() && _all.size() < kMaxAppendages) {
        const size_t nl        = saved.find('\n', at);
        const size_t end       = nl == std::string::npos ? saved.size() : nl;
        const std::string line = trim(saved.substr(at, end - at));
        at                     = end + 1;
        if (!line.empty()) {
            _all.push_back(read_line(line));
        }
    }
    if (_all.empty()) {
        ESP_LOGI(kTag, "none configured");
        return;
    }

    // A name, a pin or a bus address belongs to one appendage. Two claiming it means both are refused.
    for (size_t i = 0; i < _all.size(); i++) {
        for (size_t j = 0; j < _all.size(); j++) {
            if (i == j) {
                continue;
            }
            if (_all[i].name == _all[j].name) {
                refuse(_all[i], "the name \"" + _all[i].name + "\" is used twice");
            }
            if (!_all[i].one || !_all[j].one) {
                continue;
            }
            const auto their_pins = _all[j].one->pins();
            for (int pin : _all[i].one->pins()) {
                if (std::find(their_pins.begin(), their_pins.end(), pin) != their_pins.end()) {
                    refuse(_all[i], "pin " + std::to_string(pin) + " is also claimed by \"" + _all[j].name + "\"");
                }
            }
            const auto their_addrs = _all[j].one->i2c_addrs();
            for (int addr : _all[i].one->i2c_addrs()) {
                if (std::find(their_addrs.begin(), their_addrs.end(), addr) != their_addrs.end()) {
                    char hex[8];
                    snprintf(hex, sizeof(hex), "0x%02x", addr);
                    refuse(_all[i], std::string("bus address ") + hex + " is also claimed by \"" + _all[j].name + "\"");
                }
            }
        }
    }

    for (Appendage_t& a : _all) {
        if (a.ok) {
            std::string error;
            if (!a.one->setup(error)) {
                refuse(a, error.empty() ? "it would not set up" : error);
            }
        }
        if (a.ok) {
            ESP_LOGI(kTag, "%s: %s, ready", a.name.c_str(), a.kind.c_str());
        } else {
            ESP_LOGW(kTag, "%s: refused: %s", a.name.c_str(), a.error.c_str());
        }
    }

    // The polled kinds' reader: its stack in PSRAM, because internal RAM is what the camera needs.
    const bool any_polled = std::any_of(_all.begin(), _all.end(),
                                        [](const Appendage_t& a) { return a.ok && a.one && a.one->polled(); });
    if (any_polled &&
        xTaskCreatePinnedToCoreWithCaps(poll_task, "buttons", 3072, nullptr, 2, nullptr, 1, MALLOC_CAP_SPIRAM) != pdPASS) {
        for (Appendage_t& a : _all) {
            if (a.ok && a.one && a.one->polled()) {
                refuse(a, "the task that reads buttons would not start");
            }
        }
    }
}

cJSON* appendages::list()
{
    std::lock_guard<std::mutex> guard(lock());
    cJSON* array = cJSON_CreateArray();
    for (const Appendage_t& a : _all) {
        cJSON* one = cJSON_CreateObject();
        cJSON_AddStringToObject(one, "name", a.name.c_str());
        cJSON_AddStringToObject(one, "kind", a.kind.c_str());
        cJSON* pins = cJSON_AddObjectToObject(one, "pins");
        if (a.one) {
            a.one->wiring(pins);
        }
        if (!a.side.empty()) {
            cJSON_AddStringToObject(one, "side", a.side.c_str());
        }
        cJSON_AddBoolToObject(one, "ok", a.ok);
        if (a.ok) {
            a.one->state(cJSON_AddObjectToObject(one, "state"));
            cJSON* actions = cJSON_AddArrayToObject(one, "actions");
            for (const char* name : a.one->actions()) {
                cJSON_AddItemToArray(actions, cJSON_CreateString(name));
            }
        } else {
            cJSON_AddStringToObject(one, "error", a.error.c_str());
        }
        cJSON_AddItemToArray(array, one);
    }
    return array;
}

cJSON* appendages::built_in()
{
    cJSON* array = cJSON_CreateArray();
    for (const Kind& k : kinds()) {
        cJSON* one = cJSON_CreateObject();
        cJSON_AddStringToObject(one, "kind", k.name);
        cJSON_AddStringToObject(one, "version", k.version);
        cJSON_AddStringToObject(one, "usage", k.usage);
        cJSON_AddItemToArray(array, one);
    }
    return array;
}

const char* appendages::act(const std::string& name, const cJSON* body, cJSON* answer, std::string& error)
{
    std::lock_guard<std::mutex> guard(lock());
    for (Appendage_t& a : _all) {
        if (a.name != name) {
            continue;
        }
        if (!a.ok) {
            error = "\"" + name + "\" was refused at boot: " + a.error;
            return "409 Conflict";
        }
        const cJSON* action = cJSON_GetObjectItemCaseSensitive(body, "action");
        if (!cJSON_IsString(action)) {
            error = "expected {\"action\": \"...\"}";
            return "400 Bad Request";
        }
        const char* status = a.one->act(action->valuestring, body, error);
        if (status == nullptr) {
            cJSON_AddStringToObject(answer, "name", a.name.c_str());
            a.one->state(cJSON_AddObjectToObject(answer, "state"));
        }
        return status;
    }
    error = "no appendage is called \"" + name + "\"";
    return "404 Not Found";
}

cJSON* appendages::events(uint32_t after)
{
    return events_json(after);
}

void appendages::set_light_cap(int level)
{
    std::lock_guard<std::mutex> guard(lock());
    set_cap("light", level, working());
}

void appendages::set_fan_cap(int level)
{
    std::lock_guard<std::mutex> guard(lock());
    set_cap("fan", level, working());
}
