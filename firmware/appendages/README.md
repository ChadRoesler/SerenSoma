# Appendage kinds

Each folder here is one kind of appendage, built into the firmware as an ESP-IDF component of its
own, with its own version (Chad, 2 Dec 2026: "The Firmware would be recompiled with the selected
appendage list on the fly").

| Folder | Kind | What it drives |
| --- | --- | --- |
| `appendage_core/` | (always in) | The interface every kind implements, button events, night ceilings, the I2C bus |
| `appendage_flashlight/` | `flashlight` | M5 Unit FlashLight (U152), torch mode, dimmed by chopping its enable line |
| `appendage_button/` | `button` | A switch to ground: the Unit Key's key, the Unit Dual Button's two |
| `appendage_pixel/` | `pixel` | SK6812s on one line: the Unit Key's light. An indicator, never a lamp |
| `appendage_fan/` | `fan` | M5 Module Fan v1.1 in the stack, on the internal I2C bus at 0x18 |

## What a build carries

`SOMA_APPENDAGES` picks the kinds, comma separated, from the environment or `-D`:

    SOMA_APPENDAGES=flashlight,fan,button,pixel idf.py build
    SOMA_APPENDAGES=none idf.py build

Unset is every kind here. The robot reports what it carries, with versions, in
`GET /api/appendages` (`builtIn`). Where each one is plugged in stays the robot's saved list
(soma.yaml's `appendages:`, or Soma's Appendages tab); a saved line of a kind this build doesn't
carry is refused at boot, naming the kinds it does carry.

Soma builds these for you: the Firmware tab's Install has the appendage list and a Build button
(seren_soma/builds.py). A build is named `<base>+<hash>`, and the hash is the recipe: the commit,
the kinds and their versions, the toolchain.

## A kind of your own

1. A folder `appendage_<kind>/` with `idf_component.yml` (a `version:` line is required: it is the
   kind's version everywhere), a `CMakeLists.txt`:

       include(${CMAKE_CURRENT_LIST_DIR}/../appendage.cmake)
       appendage_kind(SRCS mykind.cpp REQUIRES esp_driver_gpio)

2. `mykind.cpp`: a class deriving from `appendages::Instance` (`appendage_core/include/appendage_kind.h`),
   a `make()` that reads the line's `key=value` options, and `APPENDAGE_KIND(mykind, "mykind", "mykind pin=<pin>", make)`.
3. The registry checks what `pins()` and `i2c_addrs()` claim: only the free pins (Port A: 1, 2;
   Port B: 8, 9), nothing claimed twice. Every "on" must end by itself: arm the timer before
   driving anything. A light or fan takes its night ceiling in `cap()`.
4. Bump the `version:` whenever its behaviour changes, so a build with it gets a new name.
