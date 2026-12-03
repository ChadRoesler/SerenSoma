/*
 * SPDX-License-Identifier: MIT
 */
/*
 * Appendages: the things plugged into the body that the base firmware doesn't know by itself
 * (docs/appendages.md). Each one is a line of soma.yaml's "appendages:" section, the kind first
 * and its wiring after:
 *
 *     appendages:
 *       light: flashlight en=9
 *
 * The registry reads the saved list at boot, gives each appendage its pins or refuses it, and
 * holds every claimed pin low before anything else runs. A refused appendage is not an error for
 * the robot: it boots, and the appendage shows ok: false with the reason.
 *
 * First kind, 19 Nov 2026: "flashlight", a stock M5 Unit FlashLight in torch mode, dimmed by
 * chopping its enable line.
 *
 * 30 Nov 2026, Chad's Unit Key (Port A) and Unit Dual Button (Port B):
 *   "button": pin=N [active=low|high]. Debounced; press, release and hold events, read after a seq
 *             at GET /api/appendages/events?after=N. Nothing drives it.
 *   "pixel":  din=N [count=1..8]. SK6812s on one line (the Key's own light): on with r, g, b and ms,
 *             or off; every on ends by itself.
 *       key:       button pin=1
 *       key-light: pixel din=2
 *       red:       button pin=9
 *       blue:      button pin=8
 * Free pins: 1, 2 (Port A) and 8, 9 (Port B). 17 and 18 are the LLM module's serial link.
 *
 * 2 Dec 2026: each kind is its own component under firmware/appendages/, with its own version, and a
 * build carries the kinds it was asked for (SOMA_APPENDAGES). "fan" arrived that day: an M5 Module
 * Fan v1.1 in the stack, on the internal bus, no pins:
 *       fan: fan [addr=0x18]
 * A line of a kind this build doesn't carry is refused at boot, naming the kinds it does carry.
 */
#pragma once
#include <cstdint>
#include <string>

struct cJSON;

namespace appendages {

/** @brief Read the saved list and claim pins. Call once, before the control server takes requests. */
void start();

/** @brief Every configured appendage, as the array GET /api/appendages answers with. */
cJSON* list();

/**
 * @brief Run one action on one appendage: body is {"action": "...", ...}.
 * @return nullptr on success with answer filled, else the HTTP status, with error filled.
 */
const char* act(const std::string& name, const cJSON* body, cJSON* answer, std::string& error);

/** @brief The buttons' presses, releases and holds after a seq: {"events": [...], "last", "nowMs"}. */
cJSON* events(uint32_t after);

/** @brief The night ceiling on a light's level, 0 to 100. 100 is no ceiling. Not saved. */
void set_light_cap(int level);

/** @brief The night ceiling on a fan's speed, 0 to 100. 100 is no ceiling. Not saved. */
void set_fan_cap(int level);

/** @brief The kinds this build carries, with their versions: [{"kind", "version", "usage"}]. */
cJSON* built_in();

}  // namespace appendages
