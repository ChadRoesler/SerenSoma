/*
 * SPDX-License-Identifier: MIT
 */
/*
 * "flashlight": a stock M5 Unit FlashLight (U152) in torch mode, dimmed by chopping its enable line.
 *     light: flashlight en=9
 * Moved out of hal_appendages.cpp into its own component on 2 Dec 2026, behaviour unchanged.
 */
#include "appendage_kind.h"
#include <cJSON.h>
#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_timer.h>
#include <algorithm>
#include <cmath>

namespace {

using appendages::number_in;

// A flashlight needs a PWM timer of its own, because two lights at different levels run at
// different rates. Nothing else in this firmware uses LEDC, so two is a choice, not a limit hit.
constexpr ledc_timer_t kLightTimers[]     = {LEDC_TIMER_3, LEDC_TIMER_2};
constexpr ledc_channel_t kLightChannels[] = {LEDC_CHANNEL_6, LEDC_CHANNEL_7};
constexpr int kMaxLights                  = 2;
constexpr uint32_t kDutyFull              = 1u << 12;
constexpr int kDefaultMs                  = 5000;
int _slots_used                           = 0;

/*
 * What "level" means: a share of plain torch's LIGHT, measured, not a share of the time the pin
 * is high. Measured on 19 Nov 2026 with the robot's own ambient light sensor (GET /api/ambient)
 * and a stock light in torch mode aimed at it:
 *
 *   - Every pulse loses about 48 us of light at its start (the chip turning on). So a pulse of
 *     50 us or less makes none, 60 us makes 3 us of light, 100 us makes 52. kLit is that table.
 *   - The gap between pulses can be any length: a 100 us pulse still gave its 50 us of light
 *     with 50 ms between pulses. There is no cold-start dead zone.
 *   - A gap shorter than about 60 us is not seen at all: the light stays on through it. So no
 *     pulse here runs longer than 850 us of a 1 ms cycle; above that it is plain torch.
 *
 * And from Chad's eyes the night before, in a dark office: 0.3 to 3% of torch is comfortable to
 * have pointed at you, 5% and up is far too bright.
 *
 * So level 100 is the enable line held high. Level 1 is 0.6% of torch, and the levels between
 * climb by equal ratios, which is what looks like even steps. Three ways of making the light:
 *   5.2% and up      1 kHz, the pulse as long as the light wanted needs
 *   1.04% to 5.2%    a 100 us pulse (52 us of light), the gap grown, down to 200 Hz
 *   under 1.04%      200 Hz, the pulse shortened toward 80 us. Slower than 200 Hz would be
 *                    steadier, but it starts to flicker when the eye moves.
 * The bottom is the least exact part: at 80 us, 5 us of drift in the chip's turn-on is a sixth
 * of the light.
 */
constexpr double kFloorLight = 0.006;
constexpr double kSlowestUs  = 5000.0;  // 200 Hz
constexpr double kPulseUs    = 100.0;
constexpr double kPulseLitUs = 52.0;    // the light a 100 us pulse makes
constexpr double kLongestUs  = 850.0;   // of a 1 ms cycle

struct Lit_t {
    double pulse_us;
    double light_us;
};
// pulse length to the light it makes, both in microseconds, as measured
constexpr Lit_t kLit[] = {{60, 3},    {70, 18},   {80, 30},   {90, 41},   {100, 52},  {120, 74},
                          {150, 109}, {200, 160}, {419, 395}, {706, 685}, {1000, 1000}};

/** @brief The pulse that makes this much light, by the table; outside it, the nearest end. */
double pulse_for(double light_us)
{
    const size_t n = sizeof(kLit) / sizeof(kLit[0]);
    if (light_us <= kLit[0].light_us) {
        return kLit[0].pulse_us;
    }
    for (size_t i = 1; i < n; i++) {
        if (light_us <= kLit[i].light_us) {
            const double part = (light_us - kLit[i - 1].light_us) / (kLit[i].light_us - kLit[i - 1].light_us);
            return kLit[i - 1].pulse_us + part * (kLit[i].pulse_us - kLit[i - 1].pulse_us);
        }
    }
    return kLit[n - 1].pulse_us;
}

struct Drive_t {
    bool steady   = false;
    int hz        = 0;
    uint32_t duty = 0;
    int pulse_us  = 0;
    double on     = 0;  // the part of the time the line is high, 0..1
    double light  = 0;  // the share of plain torch's light this is meant to give, 0..1; 0 for a chop
};

Drive_t drive_for(int level)
{
    Drive_t d;
    d.light       = level >= 100 ? 1.0 : kFloorLight * std::pow(1.0 / kFloorLight, (level - 1) / 99.0);
    double period = 1000.0;
    double pulse  = kPulseUs;
    if (d.light * 1000.0 >= kPulseLitUs) {
        pulse = pulse_for(d.light * 1000.0);
    } else if (kPulseLitUs / d.light <= kSlowestUs) {
        period = kPulseLitUs / d.light;
    } else {
        period = kSlowestUs;
        pulse  = pulse_for(d.light * kSlowestUs);
    }
    if (level >= 100 || pulse > kLongestUs) {
        d.steady = true;
        d.on     = 1.0;
        d.light  = 1.0;
        return d;
    }
    d.hz       = static_cast<int>(std::lround(1e6 / period));
    d.on       = pulse * d.hz / 1e6;
    d.duty     = static_cast<uint32_t>(std::lround(d.on * kDutyFull));
    d.pulse_us = static_cast<int>(std::lround(pulse));
    return d;
}

class Flashlight : public appendages::Instance {
public:
    explicit Flashlight(int pin) : _pin(pin) {}

    std::vector<int> pins() const override { return {_pin}; }

    bool setup(std::string& error) override
    {
        if (_slots_used >= kMaxLights) {
            error = "this build drives two flashlights at most";
            return false;
        }
        _slot = _slots_used++;
        // Pin low, then a PWM channel on it stopped low, then the timer that ends every "on".
        const auto pin = static_cast<gpio_num_t>(_pin);
        gpio_set_level(pin, 0);
        gpio_set_direction(pin, GPIO_MODE_OUTPUT);

        ledc_timer_config_t timer = {};
        timer.speed_mode          = LEDC_LOW_SPEED_MODE;
        timer.duty_resolution     = LEDC_TIMER_12_BIT;
        timer.timer_num           = kLightTimers[_slot];
        timer.freq_hz             = 1000;
        timer.clk_cfg             = LEDC_AUTO_CLK;
        ledc_channel_config_t channel = {};
        channel.gpio_num              = pin;
        channel.speed_mode            = LEDC_LOW_SPEED_MODE;
        channel.channel               = kLightChannels[_slot];
        channel.timer_sel             = kLightTimers[_slot];
        channel.duty                  = 0;
        esp_timer_create_args_t args  = {};
        args.callback                 = on_timer;
        args.arg                      = this;
        args.name                     = "light-off";
        if (ledc_timer_config(&timer) != ESP_OK || ledc_channel_config(&channel) != ESP_OK ||
            esp_timer_create(&args, &_timer) != ESP_OK) {
            error = "its pin would not set up";
            return false;
        }
        ledc_stop(LEDC_LOW_SPEED_MODE, kLightChannels[_slot], 0);
        return true;
    }

    void wiring(cJSON* into) const override { cJSON_AddNumberToObject(into, "en", _pin); }

    void state(cJSON* into) const override
    {
        cJSON_AddBoolToObject(into, "on", _on);
        if (!_on) {
            return;
        }
        if (!_raw) {
            cJSON_AddNumberToObject(into, "level", _level);
            if (_asked != _level) {
                cJSON_AddNumberToObject(into, "asked", _asked);  // the night ceiling held it lower
            }
        }
        cJSON_AddBoolToObject(into, "steady", _drive.steady);
        if (_drive.light > 0) {
            // what the level is meant to give, as a share of plain torch's light
            cJSON_AddNumberToObject(into, "lightPercent", std::round(_drive.light * 1000.0) / 10.0);
        }
        cJSON_AddNumberToObject(into, "onPercent", std::round(_drive.on * 1000.0) / 10.0);
        if (!_drive.steady) {
            cJSON_AddNumberToObject(into, "hz", _drive.hz);
            cJSON_AddNumberToObject(into, "pulseUs", _drive.pulse_us);
        }
        const int64_t left = _off_at - esp_timer_get_time();
        cJSON_AddNumberToObject(into, "msLeft", static_cast<double>(left > 0 ? left / 1000 : 0));
    }

    std::vector<const char*> actions() const override { return {"on", "off", "level", "chop"}; }

    const char* act(const std::string& action, const cJSON* body, std::string& error) override
    {
        if (action == "off") {
            esp_timer_stop(_timer);
            low();
            return nullptr;
        }
        const int ms = number_in(body, "ms", kDefaultMs);
        if (ms < 50 || ms > appendages::kMaxMs) {
            error = "ms is how long it stays on: 50 to 600000, or leave it out for 5000";
            return "400 Bad Request";
        }
        if (action == "on" || action == "level") {
            const int asked = number_in(body, "level", _asked > 0 ? _asked : 1);
            if (asked < 1 || asked > 100) {
                error = "level is 1 to 100: 1 is the dimmest it goes (0.6% of torch), 100 is plain torch";
                return "400 Bad Request";
            }
            const int cap   = appendages::cap_of("light");
            const int level = std::max(1, std::min(asked, cap));
            if (cap <= 0) {
                esp_timer_stop(_timer);
                low();
                error = "the night ceiling for lights is 0, so it stays off";
                return "409 Conflict";
            }
            const char* status = start(drive_for(level), ms, error);
            if (status == nullptr) {
                _asked = asked;
                _level = level;
                _raw   = false;
            }
            return status;
        }
        if (action == "chop") {
            // The bench's own drive, for measuring the chip: a rate and an on-time by hand, no level
            // and no night ceiling. It is how the level table above was found.
            const int hz   = number_in(body, "hz", 0);
            const int duty = number_in(body, "duty", 0);
            if (hz < 20 || hz > 10000 || duty < 1 || duty > 99) {
                error = "to chop: hz 20 to 10000 and duty 1 to 99 (percent high)";
                return "400 Bad Request";
            }
            Drive_t d;
            d.hz               = hz;
            d.on               = duty / 100.0;
            d.duty             = kDutyFull * duty / 100;
            d.pulse_us         = static_cast<int>(std::lround(d.on * 1e6 / hz));
            const char* status = start(d, ms, error);
            if (status == nullptr) {
                _raw = true;
            }
            return status;
        }
        error = "a flashlight knows: on, off, level, chop";
        return "400 Bad Request";
    }

    // A light already on comes down to the new ceiling now; it never climbs by itself when one lifts.
    void cap(const char* what, int level) override
    {
        if (std::string(what) != "light" || !_on || _raw || _level <= level) {
            return;
        }
        if (level <= 0) {
            esp_timer_stop(_timer);
            low();
        } else if (drive(drive_for(level))) {
            _level = level;
            _drive = drive_for(level);
        }
    }

private:
    static void on_timer(void* arg)
    {
        auto* self = static_cast<Flashlight*>(arg);
        std::lock_guard<std::mutex> guard(appendages::lock());
        // A new "on" that arrived while this was waiting for the lock has its own, later, off.
        if (esp_timer_get_time() >= self->_off_at - 1000) {
            self->low();
        }
    }

    void low()
    {
        if (_slot >= 0) {
            ledc_stop(LEDC_LOW_SPEED_MODE, kLightChannels[_slot], 0);
        }
        _on     = false;
        _raw    = false;
        _off_at = 0;
    }

    /** @brief Put the drive on the pin. The timed off must already be armed. */
    bool drive(const Drive_t& d)
    {
        const ledc_channel_t channel = kLightChannels[_slot];
        esp_err_t err                = ESP_OK;
        if (d.steady) {
            err = ledc_stop(LEDC_LOW_SPEED_MODE, channel, 1);
        } else {
            err = ledc_set_freq(LEDC_LOW_SPEED_MODE, kLightTimers[_slot], d.hz);
            if (err == ESP_OK) {
                err = ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, d.duty);
            }
            if (err == ESP_OK) {
                err = ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
            }
        }
        return err == ESP_OK;
    }

    /** @brief Light on with this drive for ms, or refuse and leave it dark. Never on without its timed off. */
    const char* start(const Drive_t& d, int ms, std::string& error)
    {
        esp_timer_stop(_timer);
        if (esp_timer_start_once(_timer, static_cast<uint64_t>(ms) * 1000) != ESP_OK) {
            low();
            error = "could not arm the timed off, so the light stays dark";
            return "500 Internal Server Error";
        }
        if (!drive(d)) {
            esp_timer_stop(_timer);
            low();
            error = "the pin would not take that; the light is off";
            return "500 Internal Server Error";
        }
        _on     = true;
        _drive  = d;
        _off_at = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
        return nullptr;
    }

    int _pin;
    int _slot                  = -1;
    esp_timer_handle_t _timer  = nullptr;
    bool _on                   = false;
    int _asked                 = 0;  // the level asked for
    int _level                 = 0;  // the level it runs at, after the night ceiling
    Drive_t _drive;
    bool _raw       = false;  // a "chop" in hand, not a level
    int64_t _off_at = 0;      // esp_timer time, microseconds
};

std::unique_ptr<appendages::Instance> make(const appendages::Line& line, std::string& error)
{
    int pin = -1;
    for (const auto& [key, value] : line.opts) {
        if (key == "en") {
            if (!appendages::whole_number(value, pin)) {
                error = "en= wants a pin number";
                return nullptr;
            }
        } else {
            error = "a flashlight takes en= and side=, not \"" + key + "\"";
            return nullptr;
        }
    }
    if (pin < 0) {
        error = "a flashlight needs en=, the pin it's on";
        return nullptr;
    }
    return std::make_unique<Flashlight>(pin);
}

}  // namespace

APPENDAGE_KIND(flashlight, "flashlight", "flashlight en=<pin>", make)
