/*
 * SPDX-License-Identifier: MIT
 */
/*
 * "fan": an M5 Module Fan v1.1 (M013-V11) in the stack, on the internal I2C bus (2 Dec 2026).
 *     fan: fan [addr=0x18]
 * No pins: it sits between the core and the body plate, on the bus the core's own chips use.
 *
 * Registers from M5's own library (github.com/m5stack/M5Module-Fan, src/m5_module_fan.hpp):
 *   0x00 enable (0, 1)    0x10 PWM rate (read only here: 1 and 12 kHz whine; it ships at 24)
 *   0x20 speed (0..100)   0x30 RPM (u16, low byte first)
 *   0xF0 saves to its flash and 0xFF moves its address for good: never written.
 * On the robot, 19 Nov 2026: 20% gave 3,720 RPM.
 *
 * Like every appendage that does something, every "on" ends by itself (default 5 minutes, at most
 * ten): whatever wants it running renews it, and if that stops, the fan stops instead of running
 * unnoticed. Night has its own ceiling for it ("fan"), since it sits next to the microphones.
 * At boot it is switched off: a module keeps running whatever it was last told.
 */
#include "appendage_kind.h"
#include <cJSON.h>
#include <driver/i2c_master.h>
#include <esp_timer.h>
#include <algorithm>

namespace {

using appendages::number_in;

constexpr uint8_t kRegEnable = 0x00;
constexpr uint8_t kRegPwmHz  = 0x10;
constexpr uint8_t kRegSpeed  = 0x20;
constexpr uint8_t kRegRpm    = 0x30;
constexpr int kDefaultAddr   = 0x18;
constexpr int kOnLevel       = 30;              // "on" with no level: spins, quietly
constexpr int kDefaultMs     = 5 * 60 * 1000;  // the catalogue's on_ms
constexpr int kTimeoutMs     = 50;

// The body's own chips on the internal bus, which a fan must never be told to sit on: the CoreS3's
// (M5's CoreS3 pin map: magnetometer 0x10, camera 0x21, light sensor 0x23, power 0x34, speaker amp
// 0x36, touch 0x38, microphones 0x40, clock 0x51, I/O expander 0x58, IMU 0x69) and the body plate's
// (the bus scan of 18 Nov 2026: battery monitor 0x41, I/O chip 0x6F).
constexpr int kBodyAddrs[] = {0x10, 0x21, 0x23, 0x34, 0x36, 0x38, 0x40, 0x41, 0x51, 0x58, 0x69, 0x6F};

const char* pwm_rate(int code)
{
    switch (code) {
        case 0: return "1 kHz";
        case 1: return "12 kHz";
        case 2: return "24 kHz";
        case 3: return "48 kHz";
        default: return "unknown";
    }
}

class Fan : public appendages::Instance {
public:
    explicit Fan(int addr) : _addr(addr) {}

    std::vector<int> i2c_addrs() const override { return {_addr}; }

    bool setup(std::string& error) override
    {
        i2c_master_bus_handle_t bus = appendages::i2c_bus();
        if (bus == nullptr) {
            error = "no I2C bus";
            return false;
        }
        if (i2c_master_probe(bus, static_cast<uint16_t>(_addr), kTimeoutMs) != ESP_OK) {
            error = "nothing answered at its address: is the fan module in the stack?";
            return false;
        }
        i2c_device_config_t cfg = {};
        cfg.dev_addr_length     = I2C_ADDR_BIT_LEN_7;
        cfg.device_address      = static_cast<uint16_t>(_addr);
        cfg.scl_speed_hz        = 100000;
        if (i2c_master_bus_add_device(bus, &cfg, &_dev) != ESP_OK) {
            _dev  = nullptr;
            error = "could not open its address on the bus";
            return false;
        }
        esp_timer_create_args_t args = {};
        args.callback                = on_timer;
        args.arg                     = this;
        args.name                    = "fan-off";
        if (esp_timer_create(&args, &_timer) != ESP_OK) {
            error = "its timer would not start";
            return false;
        }
        if (!stop()) {
            error = "it answered, but would not take \"off\"";
            return false;
        }
        return true;
    }

    void wiring(cJSON* into) const override { cJSON_AddNumberToObject(into, "addr", _addr); }

    void state(cJSON* into) const override
    {
        cJSON_AddBoolToObject(into, "on", _on);
        if (_on) {
            cJSON_AddNumberToObject(into, "level", _level);
            if (_asked != _level) {
                cJSON_AddNumberToObject(into, "asked", _asked);  // the night ceiling held it lower
            }
            const int64_t left = _off_at - esp_timer_get_time();
            cJSON_AddNumberToObject(into, "msLeft", static_cast<double>(left > 0 ? left / 1000 : 0));
        }
        int rpm = 0;
        if (read(kRegRpm, 2, rpm)) {
            cJSON_AddNumberToObject(into, "rpm", rpm);
        } else {
            cJSON_AddStringToObject(into, "rpmError", "it didn't answer");
        }
        int code = 0;
        if (read(kRegPwmHz, 1, code)) {
            cJSON_AddStringToObject(into, "pwm", pwm_rate(code));
        }
    }

    std::vector<const char*> actions() const override { return {"on", "off", "level", "read"}; }

    const char* act(const std::string& action, const cJSON* body, std::string& error) override
    {
        if (action == "read") {
            return nullptr;  // the state that comes back with every answer is the reading
        }
        if (action == "off") {
            esp_timer_stop(_timer);
            if (!stop()) {
                error = "the fan didn't answer; it may still be spinning";
                return "502 Bad Gateway";
            }
            return nullptr;
        }
        if (action != "on" && action != "level") {
            error = "a fan knows: on, off, level, read";
            return "400 Bad Request";
        }
        const int ms = number_in(body, "ms", kDefaultMs);
        if (ms < 50 || ms > appendages::kMaxMs) {
            error = "ms is how long it runs: 50 to 600000, or leave it out for 300000 (5 minutes)";
            return "400 Bad Request";
        }
        const int asked = number_in(body, "level", action == "on" ? kOnLevel : (_asked > 0 ? _asked : kOnLevel));
        if (asked < 1 || asked > 100) {
            error = "level is the speed, 1 to 100 percent";
            return "400 Bad Request";
        }
        const int cap = appendages::cap_of("fan");
        if (cap <= 0) {
            esp_timer_stop(_timer);
            stop();
            error = "the night ceiling for the fan is 0, so it stays off";
            return "409 Conflict";
        }
        const int level = std::min(asked, cap);
        // The timed off first: a fan is never running without its end already set.
        esp_timer_stop(_timer);
        if (esp_timer_start_once(_timer, static_cast<uint64_t>(ms) * 1000) != ESP_OK) {
            stop();
            error = "could not arm the timed off, so the fan stays off";
            return "500 Internal Server Error";
        }
        if (!write(kRegSpeed, level) || !write(kRegEnable, 1)) {
            esp_timer_stop(_timer);
            stop();
            error = "the fan didn't take that; it's been told to stop";
            return "502 Bad Gateway";
        }
        _on     = true;
        _asked  = asked;
        _level  = level;
        _off_at = esp_timer_get_time() + static_cast<int64_t>(ms) * 1000;
        return nullptr;
    }

    // A fan already running comes down to the new ceiling now; it never speeds up by itself when one lifts.
    void cap(const char* what, int level) override
    {
        if (std::string(what) != "fan" || !_on || _level <= level) {
            return;
        }
        if (level <= 0) {
            esp_timer_stop(_timer);
            stop();
        } else if (write(kRegSpeed, level)) {
            _level = level;
        }
    }

private:
    static void on_timer(void* arg)
    {
        auto* self = static_cast<Fan*>(arg);
        std::lock_guard<std::mutex> guard(appendages::lock());
        if (esp_timer_get_time() >= self->_off_at - 1000) {
            self->stop();
        }
    }

    bool write(uint8_t reg, int value) const
    {
        const uint8_t out[2] = {reg, static_cast<uint8_t>(value)};
        return _dev != nullptr && i2c_master_transmit(_dev, out, sizeof(out), kTimeoutMs) == ESP_OK;
    }

    bool read(uint8_t reg, int len, int& value) const
    {
        uint8_t in[2] = {0, 0};
        if (_dev == nullptr || i2c_master_transmit_receive(_dev, &reg, 1, in, len, kTimeoutMs) != ESP_OK) {
            return false;
        }
        value = len == 2 ? (in[0] | (in[1] << 8)) : in[0];
        return true;
    }

    /** @brief Speed 0, then disabled. Marked off even if the module didn't answer: nothing is promised. */
    bool stop()
    {
        const bool ok = write(kRegSpeed, 0) && write(kRegEnable, 0);
        _on           = false;
        _off_at       = 0;
        return ok;
    }

    int _addr;
    i2c_master_dev_handle_t _dev = nullptr;
    esp_timer_handle_t _timer    = nullptr;
    bool _on                     = false;
    int _asked                   = 0;
    int _level                   = 0;
    int64_t _off_at              = 0;
};

std::unique_ptr<appendages::Instance> make(const appendages::Line& line, std::string& error)
{
    int addr = kDefaultAddr;
    for (const auto& [key, value] : line.opts) {
        if (key == "addr") {
            if (!appendages::whole_number(value, addr) || addr < 0x08 || addr > 0x77) {
                error = "addr= is the fan's I2C address, 0x08 to 0x77 (it ships at 0x18)";
                return nullptr;
            }
        } else {
            error = "a fan takes addr= and side=, not \"" + key + "\"";
            return nullptr;
        }
    }
    if (std::find(std::begin(kBodyAddrs), std::end(kBodyAddrs), addr) != std::end(kBodyAddrs)) {
        error = "the body's own chips use that address on the bus";
        return nullptr;
    }
    return std::make_unique<Fan>(addr);
}

}  // namespace

APPENDAGE_KIND(fan, "fan", "fan [addr=0x18]", make)
