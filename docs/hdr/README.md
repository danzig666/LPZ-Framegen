# HDR experiments (not a release)

Work towards frame generation with HDR on, for GTA VI PPSA38500 01.002.001 on a base PS5 (firmware 13.60). Based on
the `v1.2-test` branch. Everything here is experimental, and every HDR build below shares one known risk (next section).

## Warning: the console can freeze when the game closes

With HDR on, adding LPZ's third display buffer sometimes freezes the whole console when GTA VI closes. In these tests it
happened once in about five closes, including a session where frame generation never started (only the buffer was
registered). The freeze corrupted a file in `/data`, and recovering from one can mean restoring the firmware. LPZ's
own v1.1 notes describe the same freeze, which is why the release leaves HDR alone. **Only test HDR builds on a
console you can afford to restore.**

## Findings

### Display buffers in HDR
- The game calls `sceVideoOutRegisterBuffers2` **once** (handle, set 0, start 0, two 3840x2160 buffers from its table
  at `eboot+0xE3BEE20`, called from `eboot+0x851e0da`); there is no re-registration in HDR. LPZ's first-call path
  can add the third buffer unchanged (`count=3` was registered and accepted).
- The buffers are format 50 (GFX10 `2_10_10_10_UNORM`: R in the low 10 bits, 2-bit alpha on top, always 3), tiled
  (swizzle 27) and **not DCC-compressed** (meta address 0 in the records and in the game's own T#). The old comment
  in `mihawk/main.c` calling them compressed is wrong.
- Pixel values are PQ-coded (mid-tones decode to about 0.55). LPZ's shaders read and write through typed image
  instructions, so describing the display buffers as format 50 is enough; no shader change is needed for the colour.
- LPZ's own 8-bit colour images (`RASC`, `SNAP`, `SAVE_*`, recordings) are described as format 50 in HDR: same 4
  bytes per pixel and layout, and every shader writes alpha 1.0.
- Motion vectors (format 29) and depth (format 22) are found exactly as in SDR, at 2304x1296; the depth is LPZ's
  known SDR address. The 60% render scale works in HDR.
- During loading the provisional textures are 2304x1312, above MihawkGen + Guard's 2304x1296 limit; the injector now
  waits for loading to finish instead of giving up.

### Frame generation in HDR
- It runs: about 32 generated frames per second (60 FPS out), LPZ's GPU list ~10.3 ms, game frame time 33.4 -> 36.1 ms.
- **Problem: flickering bright dots along moving edges.** Recordings show thin objects (poles, a wheel) dissolving and
  edges breaking into dots. About 1.4% of generated pixels exist in neither real frame (`tools/hdr/speckle.py`).
  See `img/guard_on_*.png` (PQ code values shown as 8-bit, so the pictures look flat).
- **Guard causes the dots, not the network.** With Guard turned off (`/data/lpz/noguard`), the network's own frames
  are coherent: no dots, only the softer blend and ghosting (`img/guard_off_*.png`).
- **Suspected cause (unconfirmed):** the texture LPZ picks as the game's HUD layer (`-22`, "cena sem HUD" candidate
  0, format 8_8_8_8 at `0xfbdfda0000` in these logs). Guard copies the current frame's pixel wherever that texture
  is not black; if it holds scene content in HDR, that produces exactly these dots. The recording that would show
  the texture crashed (see below), so this is untested.

### Memory budget
boot3 frees 128 MB from the game's pool: 32 MiB for the third buffer leaves **96 MiB** for the injector. The stock
MihawkGen + Guard pipe is 94 MiB; a test pipe at 96 MiB ran fine; one at 98 MiB failed to allocate (`0x80020023`).

### Why the HDR close freeze happens (unknown)
Known: it only happens on closing, not every time, needs the third buffer in HDR, never in SDR, and freezes the whole
console (the system side, not just the game). Guesses, in order of how cheap they are to test:
1. The memory type: LPZ allocates the buffer as type 11 (the game's own GPU-memory type); ps5-mvfg uses type 12
   ("display/host-visible") for its extra display buffers in HDR and reports no freeze (though its notes mention a
   suspend timeout when the game closes).
2. A race on teardown: the buffer's memory is freed while the display still refers to it; the HDR output-mode switch
   makes the window longer. Fix idea: hook the game's own close path (LPZ already patches a check there,
   `close_fix`) to switch back to the game's buffers and unregister the third buffer before the system tears down.

### What the game's display code does (static analysis of eboot 01.002.001)
Addresses are eboot-relative (runtime = `0x400000` + these). Read from a decrypted copy of the game's own eboot; no
game code is in this repo.
- **Start-up** (`0x851c673`): `sceVideoOutOpen`, zero the display table at `0xE3BEE20` (6 slots of 32 bytes; slot 2 is
  inside it), register the buffers (`0x851deb0`), then in HDR only (`format byte <= 0x1a`) apply the HDR attribute to
  the whole set with `sceVideoOutSetBufferAttribute2` + `sceVideoOutSubmitChangeBufferAttribute2` (`0x851c722..0x851c738`).
- **Registration** (`0x851deb0`): set 0 from the table with the game's count (`0xE7BBAC4`, 2), hooked by LPZ at
  `0x851e0d5`. A second video output (`sceVideoOutOpen(0xff, 1, ...)`, handle `0xE3BECF4`) registers its own buffers
  from `table + count*32` (slot 2 onward) at `0x851e1c8`, only if the flag at `0xE7BBAAC` is 1 (0 in all our HDR logs).
  If it ever turned on, the game would write its own records over LPZ's third-buffer record.
- **Display reset** (`0x44a2e60`, run from a callback list at `0xE3BD538` when the request flag `0xE3BDD40` is set):
  flip to blank (`sceVideoOutSubmitFlip(handle, -1)`), wait until no flip is pending, `sceVideoOutUnregisterBuffers`,
  free the game's own buffers for `i < count` (never slot 2), unregister and close the second output, then register
  again through `0x851deb0` (LPZ's cave then re-adds the third buffer).
- **Who requests a reset**: `0x3f71280`, the code that sets the display format byte (`0xE7BBA94`) at runtime, when
  the HDR state changes; and start-up (`0x851c7da`). **LPZ's injector does not handle a reset**: the game frees and
  recreates its display buffers while frame generation keeps rendering into the old addresses. That is a plausible
  freeze while frame generation runs (not the freeze we saw, where it wasn't running).
- **Shutdown** (`0x8532030`): `sceVideoOutClose` on the main and the second handle; nothing reads slot 2.

So the game's own teardown has no bug with the extra slot. The close freeze is more likely on the system side
(memory type or origin of the extra buffer) or in a display reset that happens around closing. Not done yet: the
memory type of the game's own display buffers (traced from the per-buffer allocation in `0x85218e0`).

## Next steps (each needs HDR closes on a console that may need restoring)
0. Display-reset handling (built into `-DLPZ_HDR_ON`, untested): every frame, before any frame-generation work, the
   blob checks the reset request (`0xE3BDD40`) and whether the game's table still holds the buffers the tables were
   built for (`game_buf`), and whether boot3's re-registration counter (`STATE+0x24`) moved (a reset that reuses the
   same addresses). If not, it passes the game's frame through untouched. The injector then waits for the
   reset to finish, checks that the display format is unchanged and that boot3 appended the third buffer again on
   every re-registration (same address and index), rebuilds the tables for the new buffers and goes back through the
   loading hold (the game's motion-vector, depth and HUD textures are searched again before frame generation
   resumes). An HDR/SDR switch or anything unexpected leaves frame generation off until the game restarts; if the
   game closes during the wait, nothing is written. Logged as
   `display reset #n` in `mihawk.txt`.
1. Type-12 allocation for the third buffer in HDR (one byte in `boot3/mkcave3.py`, HDR only), then 10-20 closes.
2. The close-time hook, if type 12 alone does not help.
3. One recording session with the 96 MiB test build to see the HUD texture (`rec_hdr/*hud*`), then pick the right one
   (another 8_8_8_8 4K candidate, e.g. `0x105fa00000`) so Guard keeps the HUD and subtitles sharp in HDR.

## Builds
`build_release.sh` builds the single-elf release (needs `PS5_PAYLOAD_SDK` and LLVM; see the script). Flags go in
`LPZ_CFLAGS`, the output folder in `LPZ_OUT`. Without flags the result is stock v1.2-test.

| Flags | What it is |
| --- | --- |
| `-DLPZ_HDR_ON` | HDR frame gen: third buffer in HDR (`boot3/cave_hdr.h`), format-50 display handling, waits out the 2304x1312 loading textures, Guard without the HUD layer in HDR. `/data/lpz/noguard` turns Guard off in HDR. Untested. |
| `-DLPZ_HDR_DIAG` | Diagnostics: a logger on the `sceVideoOutRegisterBuffers2` stub (`boot3/mkcave_diag.py`, log page `eboot+0xE7C6000`) -> `/data/lpz/hdrdiag_reg.txt`; HDR buffer and texture dumps in `mihawk.txt`. |
| `-DLPZ_HDR_TEST` (with the two above) | The test build: two-step HDR test (`/data/lpz/hdr_test.txt`), an automatic 15 s recording 20 s after frame gen starts (`/data/lpz/rec_{hdr,sdr}[_noguard][_nohud]`, with the HUD texture as `hud*.rgba`), switches `/data/lpz/noguard` and `/data/lpz/nohud`. Uses `lsfg/lsfg_pipe_mg_rec.h` (96 MiB). |

Generated files: `boot3/cave_hdr.h` (`LPZ_CAVE_HDR=1 python mkcave3.py`), `boot3/cave_diag.h` (`python mkcave_diag.py`),
`lsfg/lsfg_pipe_mg_rec.h` (`LSFG_MIHAWK=1 LSFG_NAME=MG LSFG_RECZOOM=1 python mklsfg.py`). The plain generators still
produce the stock `cave.h` and `lsfg_pipe_mg.h` byte for byte.

## Files
- `logs/`: logs of the HDR session with Guard on (frame gen running, recording taken).
- `img/`: snapshot 5 of that recording (previous, current, generated; whole frame reduced 6x and a full-resolution
  crop) and the same snapshot number from the Guard-off session.
- `tools/hdr/rec2png.py`: decodes recorded `.rgba` files (10:10:10:2, PQ) to PNG.
- `tools/hdr/speckle.py`: share of generated pixels outside both real frames' 3x3 range (`hdr` or `sdr` input).
