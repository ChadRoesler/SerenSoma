/*
 * SPDX-License-Identifier: MIT
 */
/*
 * One kind of appendage, as its own component (Chad, 2 Dec 2026: "The Firmware would be recompiled
 * with the selected appendage list on the fly").
 *
 * The registry (main/hal/hal_appendages.cpp) reads the robot's saved list: WHERE each appendage is
 * plugged. The build decides WHAT kinds are compiled in: firmware/appendages/<kind>/ is one kind,
 * with its own version in its idf_component.yml, and the root CMakeLists.txt adds only the kinds in
 * SOMA_APPENDAGES. A saved line of a kind this build doesn't have is refused at boot, by name.
 *
 * A kind registers itself with APPENDAGE_KIND(...) at static init. Its component is linked whole
 * (WHOLE_ARCHIVE), so the registration survives the linker even though nothing calls into it.
 */
#pragma once
#include <driver/i2c_types.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

struct cJSON;

namespace appendages {

/** @brief One saved line, "name: kind key=value ...", read but not yet checked by its kind. */
struct Line {
    std::string name;
    std::string kind;
    std::vector<std::pair<std::string, std::string>> opts;  // in the order written; side= is already taken out
};

/**
 * @brief One appendage on this robot. Every method runs with the registry's lock held (lock()),
 * except the constructor; a kind's own timers and tasks take the lock themselves.
 */
class Instance {
public:
    virtual ~Instance() = default;

    /** @brief The GPIOs it claims. The registry refuses one the body uses, or one claimed twice. */
    virtual std::vector<int> pins() const { return {}; }
    /** @brief The internal I2C bus addresses it claims (7-bit). Refused when claimed twice. */
    virtual std::vector<int> i2c_addrs() const { return {}; }
    /** @brief Take its pins or bus and leave it off. False, with error, refuses it. */
    virtual bool setup(std::string& error) = 0;

    /** @brief Its wiring, for GET /api/appendages: {"en": 9}, {"addr": 24}. */
    virtual void wiring(cJSON* into) const = 0;
    /** @brief What it is doing now, into "state". */
    virtual void state(cJSON* into) const = 0;
    /** @brief The actions act() knows. A button has none. */
    virtual std::vector<const char*> actions() const = 0;
    /** @brief One action. nullptr on success, else the HTTP status with error filled. */
    virtual const char* act(const std::string& action, const cJSON* body, std::string& error) = 0;

    /** @brief True to be read every 10 ms by the registry's one reading task (buttons). */
    virtual bool polled() const { return false; }
    virtual void poll(int64_t now_us) { (void)now_us; }

    /** @brief A night ceiling changed: what ("light", "fan") and the level, 0 to 100. */
    virtual void cap(const char* what, int level)
    {
        (void)what;
        (void)level;
    }

    std::string name;
};

/** @brief A kind this build carries. */
struct Kind {
    const char* name;     // the word on the saved line: "flashlight"
    const char* version;  // its component's version, from its idf_component.yml
    const char* usage;    // how its line reads, for a refusal: "flashlight en=<pin>"
    std::unique_ptr<Instance> (*make)(const Line& line, std::string& error);
};

/** @brief Called by a kind at static init (APPENDAGE_KIND). A second kind of the same name is ignored. */
bool register_kind(const Kind& kind);
/** @brief Every kind this build carries, in name order. */
std::vector<Kind> kinds();
const Kind* find_kind(const std::string& name);

/** @brief The registry's lock: the server's task, the reading task and every timer come through it. */
std::mutex& lock();

/** @brief A button's press, release or hold, for GET /api/appendages/events and the robot's log. Lock held. */
void emit(const std::string& name, const char* what, int held_ms);
/** @brief The events after a seq: {"events": [...], "last", "nowMs"}. Takes the lock. */
cJSON* events_json(uint32_t after);

/** @brief The night ceiling for "light" or "fan", 0 to 100; 100 is none. Lock held. */
int cap_of(const char* what);
/** @brief Set a ceiling and hand it to every instance. Lock held. */
void set_cap(const char* what, int level, std::vector<Instance*> const& all);

/** @brief The internal I2C bus, as the board made it (the main component hands the getter over at start). */
i2c_master_bus_handle_t i2c_bus();
void set_i2c_bus_getter(i2c_master_bus_handle_t (*getter)());

// ── small helpers every kind uses ──

/** @brief A whole number 0..255 from text. */
bool whole_number(const std::string& text, int& out);
/** @brief A number from a JSON body, or the fallback. */
int number_in(const cJSON* body, const char* key, int fallback);

// Every "on" ends by itself. One asked for with no time gets the kind's default; nothing gets more than this.
constexpr int kMaxMs = 10 * 60 * 1000;

}  // namespace appendages

/**
 * @brief Register a kind from its component. The version comes from APPENDAGE_VERSION, which the
 * component's CMakeLists.txt reads out of its idf_component.yml.
 */
#define APPENDAGE_KIND(ident, word, usage_text, maker)                                                      \
    namespace {                                                                                           \
    const bool _appendage_kind_registered_##ident =                                                       \
        ::appendages::register_kind(::appendages::Kind{word, APPENDAGE_VERSION, usage_text, maker});      \
    }
