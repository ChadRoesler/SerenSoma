/*
 * SPDX-License-Identifier: MIT
 */
/*
 * "button": a switch to ground, M5's Unit Key and Unit Dual Button (30 Nov 2026).
 *     key:  button pin=1
 *     red:  button pin=9        (the Dual Button: red on the yellow wire, blue on the white)
 *     blue: button pin=8
 * Debounced; press, release and hold events, read after a seq at GET /api/appendages/events, and
 * written to the robot's log. Nothing drives it. Moved into its own component on 2 Dec 2026.
 */
#include "appendage_kind.h"
#include <cJSON.h>
#include <driver/gpio.h>
#include <esp_timer.h>

namespace {

// A button is read every 10 ms by the registry; a change has to hold 30 ms to count, and a press
// held 600 ms is a hold.
constexpr int kDebounceMs = 30;
constexpr int kHoldMs     = 600;

class Button : public appendages::Instance {
public:
    Button(int pin, bool active_low) : _pin(pin), _active_low(active_low) {}

    std::vector<int> pins() const override { return {_pin}; }

    bool setup(std::string& error) override
    {
        gpio_config_t io = {};
        io.pin_bit_mask  = 1ULL << _pin;
        io.mode          = GPIO_MODE_INPUT;
        io.pull_up_en    = _active_low ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
        io.pull_down_en  = _active_low ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE;
        io.intr_type     = GPIO_INTR_DISABLE;
        if (gpio_config(&io) != ESP_OK) {
            error = "its pin would not set up as an input";
            return false;
        }
        _raw_level = false;
        _raw_since = esp_timer_get_time();
        return true;
    }

    void wiring(cJSON* into) const override { cJSON_AddNumberToObject(into, "pin", _pin); }

    void state(cJSON* into) const override
    {
        cJSON_AddBoolToObject(into, "pressed", _pressed);
        cJSON_AddNumberToObject(into, "presses", _presses);
        if (_last_change > 0) {
            cJSON_AddNumberToObject(into, "lastChangeMs", static_cast<double>(_last_change / 1000));
        }
    }

    std::vector<const char*> actions() const override { return {}; }

    const char* act(const std::string&, const cJSON*, std::string& error) override
    {
        error = "a button is read, not driven: GET /api/appendages/events for its presses";
        return "400 Bad Request";
    }

    bool polled() const override { return true; }

    void poll(int64_t now) override
    {
        const bool down = (gpio_get_level(static_cast<gpio_num_t>(_pin)) == 0) == _active_low;
        if (down != _raw_level) {
            _raw_level = down;
            _raw_since = now;
        }
        if (down != _pressed && now - _raw_since >= kDebounceMs * 1000) {
            _pressed     = down;
            _last_change = now;
            if (down) {
                _pressed_at = now;
                _hold_sent  = false;
                _presses++;
                appendages::emit(name, "press", 0);
            } else {
                appendages::emit(name, "release", static_cast<int>((now - _pressed_at) / 1000));
            }
        }
        if (_pressed && !_hold_sent && now - _pressed_at >= kHoldMs * 1000) {
            _hold_sent = true;
            appendages::emit(name, "hold", static_cast<int>((now - _pressed_at) / 1000));
        }
    }

private:
    int _pin;
    bool _active_low;  // active low with the pull-up on unless the line says otherwise (M5's units are)
    bool _pressed        = false;  // debounced
    bool _raw_level      = false;  // what the pin read last
    int64_t _raw_since   = 0;      // microseconds the raw read has held
    int64_t _pressed_at  = 0;
    bool _hold_sent      = false;
    uint32_t _presses    = 0;
    int64_t _last_change = 0;
};

std::unique_ptr<appendages::Instance> make(const appendages::Line& line, std::string& error)
{
    int pin         = -1;
    bool active_low = true;
    for (const auto& [key, value] : line.opts) {
        if (key == "pin") {
            if (!appendages::whole_number(value, pin)) {
                error = "pin= wants a pin number";
                return nullptr;
            }
        } else if (key == "active") {
            if (value != "low" && value != "high") {
                error = "active= is low (pressed pulls it to ground, M5's units) or high";
                return nullptr;
            }
            active_low = value != "high";
        } else {
            error = "a button takes pin=, active= and side=, not \"" + key + "\"";
            return nullptr;
        }
    }
    if (pin < 0) {
        error = "a button needs pin=, the pin it's on";
        return nullptr;
    }
    return std::make_unique<Button>(pin, active_low);
}

}  // namespace

APPENDAGE_KIND(button, "button", "button pin=<pin> [active=low|high]", make)
