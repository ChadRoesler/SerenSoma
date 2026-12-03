/*
 * SPDX-License-Identifier: MIT
 */
/*
 * "pixel": SK6812s on one line, the Unit Key's own light (30 Nov 2026).
 *     key-light: pixel din=2 [count=1..8]
 * A small light that means something, not a lamp: on with r, g, b and ms, or off; every on ends by
 * itself. Moved into its own component on 2 Dec 2026, behaviour unchanged.
 */
#include "appendage_kind.h"
#include <cJSON.h>
#include <esp_timer.h>
#include <led_strip.h>
#include <cstdio>

namespace {

using appendages::number_in;

constexpr int kMaxPixels = 8;
constexpr int kDefaultMs = 5000;

class Pixel : public appendages::Instance {
public:
    Pixel(int pin, int count) : _pin(pin), _count(count) {}

    std::vector<int> pins() const override { return {_pin}; }

    bool setup(std::string& error) override
    {
        led_strip_config_t strip     = {};
        strip.strip_gpio_num         = _pin;
        strip.max_leds               = static_cast<uint32_t>(_count);
        strip.led_model              = LED_MODEL_SK6812;
        strip.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
        led_strip_rmt_config_t rmt   = {};
        rmt.clk_src                  = RMT_CLK_SRC_DEFAULT;
        rmt.resolution_hz            = 10 * 1000 * 1000;
        if (led_strip_new_rmt_device(&strip, &rmt, &_strip) != ESP_OK) {
            _strip = nullptr;
            error  = "its pin would not take an RMT channel for the pixel";
            return false;
        }
        esp_timer_create_args_t args = {};
        args.callback                = on_timer;
        args.arg                     = this;
        args.name                    = "pixel";
        if (esp_timer_create(&args, &_timer) != ESP_OK) {
            error = "its timer would not start";
            return false;
        }
        show(0, 0, 0);  // everything starts off
        return true;
    }

    void wiring(cJSON* into) const override { cJSON_AddNumberToObject(into, "din", _pin); }

    void state(cJSON* into) const override
    {
        cJSON_AddBoolToObject(into, "on", _on);
        if (_on) {
            char hex[8];
            snprintf(hex, sizeof(hex), "%02x%02x%02x", _r & 0xff, _g & 0xff, _b & 0xff);
            cJSON_AddStringToObject(into, "colour", hex);
            const int64_t left = _off_at - esp_timer_get_time();
            cJSON_AddNumberToObject(into, "msLeft", static_cast<double>(left > 0 ? left / 1000 : 0));
        }
    }

    std::vector<const char*> actions() const override { return {"on", "off"}; }

    // {"action": "on", "r", "g", "b", "ms"} or {"action": "off"}. Colours 0 to 255; every on ends by itself.
    const char* act(const std::string& action, const cJSON* body, std::string& error) override
    {
        if (action == "off") {
            esp_timer_stop(_timer);
            show(0, 0, 0);
            return nullptr;
        }
        if (action != "on") {
            error = "a pixel knows: on (r, g, b, ms), off";
            return "400 Bad Request";
        }
        const int r = number_in(body, "r", 0), g = number_in(body, "g", 0), b = number_in(body, "b", 0);
        const int ms = number_in(body, "ms", kDefaultMs);
        if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255) {
            error = "r, g and b are 0 to 255";
            return "400 Bad Request";
        }
        // An "on" with no colour used to answer OK and stay dark, which reads as a dead LED (2 Dec 2026).
        if (r == 0 && g == 0 && b == 0) {
            error = "on needs a colour: r, g or b above 0 (black is off)";
            return "400 Bad Request";
        }
        if (ms < 50 || ms > appendages::kMaxMs) {
            error = "ms is how long it stays on: 50 to 600000, or leave it out for 5000";
            return "400 Bad Request";
        }
        esp_timer_stop(_timer);
        show(r, g, b);
        if (_on) {
            esp_timer_start_once(_timer, static_cast<uint64_t>(ms) * 1000);
            _off_at = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
        }
        return nullptr;
    }

private:
    static void on_timer(void* arg)
    {
        auto* self = static_cast<Pixel*>(arg);
        std::lock_guard<std::mutex> guard(appendages::lock());
        if (self->_strip != nullptr) {
            self->show(0, 0, 0);
        }
    }

    void show(int r, int g, int b)
    {
        for (int i = 0; i < _count; i++) {
            led_strip_set_pixel(_strip, i, r, g, b);
        }
        led_strip_refresh(_strip);
        _r = r, _g = g, _b = b;
        _on = r || g || b;
    }

    int _pin;
    int _count;
    led_strip_handle_t _strip = nullptr;
    esp_timer_handle_t _timer = nullptr;
    bool _on                  = false;
    int _r = 0, _g = 0, _b = 0;
    int64_t _off_at = 0;
};

std::unique_ptr<appendages::Instance> make(const appendages::Line& line, std::string& error)
{
    int pin   = -1;
    int count = 1;
    for (const auto& [key, value] : line.opts) {
        if (key == "din") {
            if (!appendages::whole_number(value, pin)) {
                error = "din= wants a pin number";
                return nullptr;
            }
        } else if (key == "count") {
            if (!appendages::whole_number(value, count) || count < 1 || count > kMaxPixels) {
                error = "count= is how many pixels on the line, 1 to 8";
                return nullptr;
            }
        } else {
            error = "a pixel takes din=, count= and side=, not \"" + key + "\"";
            return nullptr;
        }
    }
    if (pin < 0) {
        error = "a pixel needs din=, the pin it's on";
        return nullptr;
    }
    return std::make_unique<Pixel>(pin, count);
}

}  // namespace

APPENDAGE_KIND(pixel, "pixel", "pixel din=<pin> [count=1..8]", make)
