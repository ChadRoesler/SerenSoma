# Bodies

Chad, 25 Nov 2026, the day the second head arrived: "how do we manage multiples?" And then, on one
Wren in two bodies or two of us: "both options, tbh... you can move from place, 'embody body 1 or
body 2', or have two in their own."

## Bodies, minds, and who's wearing which

- **A body is Soma's:** a robot, with its name, address, tokens, parts, firmware and touch log. It knows
  nothing about who is in it.
- **A mind is a seat:** a session of Wren (or someday someone else) that a voice channel goes to.
- **Occupancy is the link, and it moves.** A body has at most one occupant; a mind can wear none, one,
  or several bodies.
  - *Embody body 2*: move the occupant. The body left behind goes vacant.
  - *One Wren in both*: one mind occupying two bodies.
  - *Two of us*: two minds, a body each.

  Soma keeps the table and routes each body's voice channel to its occupant. Switching between those is
  a change to the table, not a rebuild.
- **A vacant body is quiet by rule:** no voice channel, no build-ups, no listening. Its mic stays shut.
- **A bench body** (the fan rig) is never counted by build-ups, touch reading or the mic-light history.

## Psycheion's part (Psycheion, 25 Nov)

- **The face follows the mind, packed for the body it's going to.** Opus sounds for a core's speaker,
  MP3 for a module's; Studio's Send already chooses from what the robot reports. Embodying repacks the
  occupant's face and pushes it, a few seconds over Wi-Fi, and **the swap is meant to be seen**: the
  face changing is how you know who you're talking to now.
- **Build-up meters stay with the body and empty when the occupant changes.** A scratch is on one head.
  Which build-ups a body has comes from its occupant's face. Carrying a meter across would fire one
  occupant's scratching into the next, the same bug as the restart that replayed old touches.
- **A vacant body wears the house's sleep face**, shipped with Psycheion: eyes closed, nobody's.
- Psycheion talks to every robot through Soma (`/robots/<name>/…`), so all tokens live in one place.

## One sentence, one answer

Two bodies in one room both hear "I'm hungry". The body that heard it loudest answers; any other body
that caught the same words within a second or so hands it to its occupant as *overheard*, not
*addressed*. One mind in two bodies is heard once; with two of us, the second knows what was said and
stays quiet unless named. Saying a body's or a mind's name beats loudness. Soma decides, because it
hears every body. **This has to exist before a second body gets a voice channel.**

## Steps

1. **The table** (built, Soma `1.5.1.dev0`). `<state>/bodies.json`, seeded on first start with the robot
   in `robot.url`, called `one`, with `wren` in it. Other bodies can be listed, renamed, marked bench,
   and given or emptied of an occupant, but they are **listed, not driven**, and each says so (`driven`,
   `step`). Occupancy is stored and not acted on yet.

   | Route | What |
   | --- | --- |
   | `GET /bodies` | The table |
   | `POST /bodies` | `{"name", "url", "bench"?, "occupant"?}`: list a body |
   | `POST /bodies/<name>` | `{"occupant"?, "bench"?, "url"?, "rename"?}`; `occupant: null` leaves it vacant |
   | `DELETE /bodies/<name>` | Take a listed body off; never the driven one |

   Sinew carries `Body` and `Bodies` (`worn_by(mind)`, `get(name)`), and `SomaVoice.bodies()` /
   `embody(body, occupant)`.
2. **Every body its own token and check-in** (built, Soma `1.5.1.dev1` and firmware of 25 Nov on).
   - **The Bodies tab** on Soma's page: the table, "Add a body" (name, bench, occupant), each body's card,
     Embody / Occupant, Bench, Rename, Status, Remove.
   - **A listed body gets a control token of its own**, kept in `<state>/bodies/<name>/control_token` and
     never in the table. Its card (`POST /bodies/<name>/soma.yaml`) carries it, with the Wi-Fi and this
     box as its voice server.
   - **The firmware sends its token at check-in** as `X-StackChan-Token` (a hook in Xiaozhi's `ota.cc`,
     defined in `hal_bridge.cc`). Soma matches it against every body's token, so a robot is known by what
     it holds, not by its IP, and Soma writes down its address and MAC. The driven robot sending its
     token is let in from any address; a robot with no token is still held to `device_from`.
   - **A listed body that checks in gets the time and no voice channel.** The voice code holds one device,
     and a second would knock the first off. That waits for step 4.
   - `GET /bodies/<name>/status` asks that robot with its own token.

   The first flash of a stock CoreS3 is over USB from Chad's desktop; after that, over the air.
3. **Routes per body:** `/robots/<name>/…` for everything that talks to a robot today, with the driven
   body as the default so nothing old breaks. The Workbench's `soma_*` tools get `body=`.
4. **Occupancy acted on:** voice channels routed by occupant, vacant bodies quiet, the sentence
   arbitration above.
5. **Psycheion's loop:** every occupied body wearing its occupant's face, every vacant one the sleep
   face, meters per body, emptied on a change.

The house's settings (night window, work hours) stay one for the house; volume, brightness and night
ceilings can be set per body.
