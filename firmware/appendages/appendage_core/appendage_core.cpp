/*
 * SPDX-License-Identifier: MIT
 */
#include "appendage_kind.h"
#include <cJSON.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {

constexpr const char* kTag = "APPENDAGES";
constexpr size_t kMaxEvents = 32;  // the newest presses, releases and holds, for Soma to read after a seq

struct Event_t {
    uint32_t seq;
    int64_t ms;  // the robot's clock, milliseconds since boot
    std::string name;
    const char* what;  // "press", "release", "hold"
    int held_ms;       // on a release or a hold: how long it had been down
};

// Function-local, so a kind registering itself at static init never finds it unbuilt.
std::vector<appendages::Kind>& registry()
{
    static std::vector<appendages::Kind> all;
    return all;
}

std::vector<Event_t> _events;  // a ring of the newest kMaxEvents
uint32_t _next_seq                         = 1;
int _light_cap                             = 100;
int _fan_cap                               = 100;
i2c_master_bus_handle_t (*_bus_getter)()   = nullptr;

}  // namespace

bool appendages::register_kind(const Kind& kind)
{
    auto& all = registry();
    for (const Kind& k : all) {
        if (std::strcmp(k.name, kind.name) == 0) {
            return false;
        }
    }
    all.push_back(kind);
    return true;
}

std::vector<appendages::Kind> appendages::kinds()
{
    std::vector<Kind> out = registry();
    std::sort(out.begin(), out.end(), [](const Kind& a, const Kind& b) { return std::strcmp(a.name, b.name) < 0; });
    return out;
}

const appendages::Kind* appendages::find_kind(const std::string& name)
{
    for (const Kind& k : registry()) {
        if (name == k.name) {
            return &k;
        }
    }
    return nullptr;
}

std::mutex& appendages::lock()
{
    static std::mutex m;
    return m;
}

void appendages::emit(const std::string& name, const char* what, int held_ms)
{
    Event_t e{_next_seq++, esp_timer_get_time() / 1000, name, what, held_ms};
    if (_events.size() >= kMaxEvents) {
        _events.erase(_events.begin());
    }
    _events.push_back(e);
    // In the robot's own log too, so a press can be seen without asking for the events.
    if (held_ms > 0) {
        ESP_LOGI(kTag, "%s: %s (%d ms)", name.c_str(), what, held_ms);
    } else {
        ESP_LOGI(kTag, "%s: %s", name.c_str(), what);
    }
}

cJSON* appendages::events_json(uint32_t after)
{
    std::lock_guard<std::mutex> guard(lock());
    cJSON* root   = cJSON_CreateObject();
    cJSON* events = cJSON_AddArrayToObject(root, "events");
    for (const Event_t& e : _events) {
        if (e.seq <= after) {
            continue;
        }
        cJSON* one = cJSON_CreateObject();
        cJSON_AddNumberToObject(one, "seq", e.seq);
        cJSON_AddNumberToObject(one, "ms", static_cast<double>(e.ms));
        cJSON_AddStringToObject(one, "name", e.name.c_str());
        cJSON_AddStringToObject(one, "event", e.what);
        if (e.held_ms > 0) {
            cJSON_AddNumberToObject(one, "heldMs", e.held_ms);
        }
        cJSON_AddItemToArray(events, one);
    }
    cJSON_AddNumberToObject(root, "last", _next_seq - 1);
    cJSON_AddNumberToObject(root, "nowMs", static_cast<double>(esp_timer_get_time() / 1000));
    return root;
}

int appendages::cap_of(const char* what)
{
    return std::strcmp(what, "fan") == 0 ? _fan_cap : _light_cap;
}

void appendages::set_cap(const char* what, int level, std::vector<Instance*> const& all)
{
    level    = std::max(0, std::min(level, 100));
    int& cap = std::strcmp(what, "fan") == 0 ? _fan_cap : _light_cap;
    if (level == cap) {
        return;
    }
    cap = level;
    for (Instance* one : all) {
        one->cap(what, level);
    }
}

i2c_master_bus_handle_t appendages::i2c_bus()
{
    return _bus_getter != nullptr ? _bus_getter() : nullptr;
}

void appendages::set_i2c_bus_getter(i2c_master_bus_handle_t (*getter)())
{
    _bus_getter = getter;
}

bool appendages::whole_number(const std::string& text, int& out)
{
    if (text.empty()) {
        return false;
    }
    char* end        = nullptr;
    const bool hex   = text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    const long value = std::strtol(text.c_str(), &end, hex ? 16 : 10);  // 0x18 or 24; "08" stays eight
    if (end == nullptr || *end != '\0' || value < 0 || value > 255) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

int appendages::number_in(const cJSON* body, const char* key, int fallback)
{
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(body, key);
    return cJSON_IsNumber(item) ? item->valueint : fallback;
}
