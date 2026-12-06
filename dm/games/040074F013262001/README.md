# Xenoblade Chronicles 3 - Nintendo Switch 2 Edition (`040074F013262001`)

Program 1 of `010074F013262000`, update v786432 (3.0.0). SDK 21.4.4 built for the Switch 2 (`Ounce`), NVN2 with DLSS. Monolith's engine, the same family as [Xenoblade Chronicles 3](../010074F013262000/README.md) (Switch 1) and [Xenoblade Chronicles X: Definitive Edition](../0100453019AA8000/README.md). Modules `main`, `sdk`, `subsdk0` and `subsdk3` (the SDK's movie modules); `subsdk1` (`NintendoSDK_DLSS`) and `subsdk2` (CUDA) are not loaded.

**Status on Android (current):** experimental (`status bring-up`). Played on an Adreno 830 tablet (16 GB) with Turnip: the intro cutscene, a New Game up to player control, fast travel around the world with an endgame save and battles; Future Redeemed (the add-on story) starts and plays (a short test). No full play-through. Tags: **[V]** read from the game files or measured on a phone, **[I]** inferred.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `build` row, `modules main subsdk0 subsdk3 sdk` | [`game.tsv`](game.tsv) | [V] build IDs of the update's ExeFS (identical to program 1's). main, sdk, subsdk0 and subsdk3 import nothing that only subsdk1 or subsdk2 defines, and no module imports from either; main reaches the `nvnDlss*` functions by name through `nvnBootstrapLoader`, and the host names all 57 that main holds |
| 64 GB block: `mem_reserve 0x1028000000`, `mem_alias 0x1000000000`, `mem_stack 0x10000000`, `app_pool 0x240000000`, `sys_resource 0x6000000` | `game.tsv` | [V] code, [I] fit: Monolith's 60 GB address region is kept in this build ([Memory](#memory)); the Switch 2's 9 GB pool; 96 MB of system resource in the NPDM |
| `dlss_standin 1` | `game.tsv` | [V] main uses NVN2 DLSS; it runs on vka's stand-in (`vka_dlss.c`): the launcher's Upscaler row (FSR 3.1, the recommended one, or GSR 2, FSR 1, bilinear) |
| `dlss_input_range 4 1` | `game.tsv` | [V] the game evaluates DLSS only while its colour input lies inside the range `nvnDlssNetworkBuilderGetOptimalSettings` gave (`main+0xfbec70`). With one size (the optimal one) the game never evaluated and the 3D world stayed black; the range output/4 to output holds its render at every dynamic-resolution level ([dm/games/README.md](../README.md) `dlss_input_range`) |
| `ndsr_dst_crop on` | `game.tsv` | [V] on a phone (Turnip): the game's NDSR upscaler writes 1536x864 to the top-left 3072x1728 of its 3840x2160 window image in console mode (1280x720 to 1920x1080 in handheld mode), the size of its window crop, and presents that crop. The replacement (`DM_VK_NDSR`) filled the whole image, so the 3D picture was a top-left zoom of the game's own: 1.25x in console mode, 2.00x in handheld mode, the UI in place (fitted on the same frozen frame against `DM_VK_NDSR=0`, the game's own network, which runs at about 23 fps in console mode with its tensor arithmetic emulated). With the key the replacement writes the crop's size; the `NDSR rect:` line gives it |
| `ndsr_rgba8 on` | `game.tsv` | [V] the network's output is R8G8B8A8_UNORM. SGSR 1 and FSR 1 stored only B10G11R11, so the stretch's blit ran in their place; with the key they store this format too |
| `fps_limit 60` | `game.tsv` | the launcher's frame rate cap ([Frame rate](#frame-rate)) |
| `recommend driver.id=8 driver=18` | `game.tsv` | [V] Turnip over the phone's own Qualcomm driver ([Recommended settings](#recommended-settings)) |
| `recommend any upscaler=fsr3` | `game.tsv` | FSR 3.1 as the Upscaler on every phone: the play tests ran with it ([Recommended settings](#recommended-settings)) |
| `languages` | `game.tsv` | [V] the nine languages the game ships; en-US reaches it as en-GB ([Open](#open)) |
| `status bring-up` | [`readiness.tsv`](readiness.tsv) | experimental: played on one tablet |

`name` (the NACP title is "Xenoblade Chronicles 3"; the suffix follows Kirby's Switch 2 Edition profile), `pad_layout`, `zip_store`, `romfs_marker` and `shader_groups` follow the Switch 1 profile [I].

## Frame rate

`fps_limit 60` in [`game.tsv`](game.tsv) gives the game the host's frame limiter (`hle_fpslock.c` `fps_limit_wait`, a wait before each present): the launcher's Game settings and in-game panel offer a frame limit of 60 / 45 / 40 / 30 fps, and the limit can be changed while playing.

- **A start with the default runs a 60 fps limiter.** Before these rows the game had no limiter at all. In console mode the game measured below 60 (about 52-54 fps in battle), so the 60 limit changes little there [I].
- **Game speed at a limit of 30, measured** [V, one phone]: with the host limiter alone the in-game clock ran at 0.66-0.69 of real time at 30 (0.955 at 33, about 1.0 at 40 and 45). The game's 30 Hz tick countdown (main d93b70bc `+0x143d540`) refills without catching up and resets when a frame's dt is at least 32.83 ms, so a dt alternating around 32.8 ms loses ticks; a simulation of the countdown over the measured dt gives 0.63 (33: 0.95, 60: 0.98).
- **So a limit of 30 is held by the game's own frame interval** (`hle_fpslock.c` `k_locks` row and `limit_engine`): the limit's 30 becomes the cap 30, the row writes Monolith's interval at `+0x1b08998` = 2 (the game's own frame wait then spins to 33.2 ms inside the time it counts as dt), presentation follows the cap, and the limiter does not wait as well. Any other limit (60 or none, 45, 40) gives the game's own interval back and the limiter waits as before. The frame rate mode at `+0x1b089a0` stays 60. The rows are used only when three code words match (the interval getter `+0x143c950`, the mode getter `+0x143d4e0`, the wait's read of the interval `+0x1443394`); otherwise one `[RED]` line and the host limiter. `DM_FPS_ENGINE_LIMIT=0` is the kill switch (the host limiter for every limit). Log: `main: frame limit 30 fps: the game's own frame interval holds it`, `main: frame limit 30 held by the game: interval read back 2, frame rate mode 60` every 10 s, and `... the game's own frame interval released` at a change. [V, one phone] the in-game clock then runs at 0.99 of real time (the wait ends at 33.2 ms after the frame start and about 0.5 ms of each loop lies outside the dt, so about 29.7 fps).

## Recommended settings

Measured on one phone only: an Adreno 830 tablet (SM8750) with its own Qualcomm driver and Turnip Gen8 V39, the game at its first battle in console mode, 60 s windows, the DLSS stand-in (GSR 2 or FSR 3.1) and the NDSR stretch.

| Driver | Battle fps | Picture |
|---|---|---|
| The phone's own Qualcomm driver | 22.6 | [V] a black square at the top-left of the picture, holes in the ground (flat grey or blue where terrain should be), flickering textures, shadows and objects. The same with GSR 2 or FSR 3.1 and with pools placed by parts of 32 or 1024 MiB; another form with `DM_VK_CLASSIC_RP=1`. No log line explains them (no lost device, no fallback); a render pass or tiling behaviour of the driver [I] |
| Turnip Gen8 V39 | 54.3 (FSR 3.1: 52.2) | [V] none of them seen |

[V] On the Qualcomm driver the encoder's time goes to the driver's render pass begins (13.45 ms a frame) and command buffer resets; on Turnip the commit and drain take 0.1-0.2 ms a frame against 22 ms.

So `game.tsv` recommends Turnip on a phone whose own driver is Qualcomm's (`recommend driver.id=8 driver=18`): the launcher picks an installed driver that reports Turnip's ID 18, and nothing changes on a phone without one. Not checked: other Adreno generations, other Qualcomm driver versions and other Turnip builds. A player's own driver choice stays.

`game.tsv` also recommends FSR 3.1 as the Upscaler on every phone (`recommend any upscaler=fsr3`), in place of the stand-in's default GSR 2: the play tests in this note ran with FSR 3.1. At the first battle above it costs about 2 fps on Turnip (52.2 against 54.3 with GSR 2) [V], and it runs on the Qualcomm driver too (the table above) [V]. No difference in the picture between the two was measured at that battle: the same faults on the Qualcomm driver, none on Turnip. A player's own Upscaler choice stays.

## Files

- Program 1's own RomFS holds only `dummy.bin`; the game's data is in its add-ons `010074F013263001`, `…3002`, `…3003`, `…3004` and `…3009` (`bf3.ard`, with `dlc01/`…`dlc04/`). Add-ons 3001–3004 hold the Switch 1 build's DLC data (3004's `bf3_dlc04.ard` is the Switch 1 Future Redeemed). This build reads Future Redeemed from add-on 3009 (`aoc9:/dlc%02d/bf3_dlc%02d.ard`, i.e. `dlc04/bf3_dlc04.ard`, an NVN2 rebuild) [V main's strings]; it has no code of its own (no module outside the ExeFS). Every add-on is part of the game: none is left out. `pack_dump.split_addons` takes them all for a program 1 ([V] code read).
- A dump for the packer is a folder (`updates/786432/{exefs,romfs}`, `dlc/<add-on>/<version>/romfs`); the `.nup` itself has no RomFS in its base or update (`pack_dump.py` refuses it).
- 48,643 shaders in the map (`shader_split.py` over main and all five add-ons, in the order 3001, 3002, 3003, 3004, 3009; `shader_files.tsv` lists the 9 archives that hold shaders): 209 from main, 27,451 from 3009's `bf3.ard`, 7,912 from 3009's `dlc01/`…`dlc04/` (7,333 of them Future Redeemed's), 13,071 from 3001–3004. Each shader is counted at the first archive that holds it.
- 13,552 of them are in the Switch 1 format (control section version `0x01`; the rest are NVN2's `0xc9`): all of 3001–3004's and 481 in 3009's `bf3.ard` (`chr/` models and six `monolib/shader/*.wimdo`). 5,594 of them are in the [Switch 1 profile's](../010074F013262000/README.md) map. [I] This build most likely never draws with them; they are in the map because the split takes every add-on of a program 1.
- The 28 shaders of `bf3.ard`'s `/monolib/shader/ndsr.pck` (NDSR, 20 compute, 5 pixel, 3 vertex) are in the map.
- Left out: six of main's shader control sections (`main+0x14eb348`, `+0x14eb418`, `+0x14eb4e8`, `+0x14eb5b8`, `+0x14eb688`, `+0x14eb758`): the split finds no code area for them (no data record points at one, and the code builds the address of none beside them). [I] Should the game draw with one, the host logs it as missing at the first start.
- `geo_pairs.tsv` is not committed; `shader_map.tsv.conflicts.tsv`, `bf_want.tsv` and `pso_manifest.tsv` are empty (`pso_pairs.tsv`: no covers).

## Memory

- [V] `nninitStartup` (`main+0xf9f730`) → `main+0x13110` → `main+0x1485270` → `main+0x148b0c0`: `mov x0, #0xf00000000` (60 GB), into `main+0x1432e50` → `main+0x1432f00`, which passes the size unchanged to `main+0x1435d20` → `nn::os::AllocateAddressRegion` (`main+0x1435d40`). The same function then initializes the first arena at `main+0x14344a0`: a 4 GB + 128 KB bump (`0x1ffffffff`, `movk #2, lsl #16`), subtraction `-(4 GB + 128 KB)` and stored capacity `0x100020000`. This is the code the Switch 1 and Xenoblade Chronicles X profiles cut for the iPhone; here it is unchanged (the register form is Xenoblade Chronicles X's, with pointer authentication; that profile's function match does not match this build).
- [V] main's only other address region is 64 MB (`main+0x14365f4`). subsdk0 and subsdk3 initialize `StandardAllocator`s only over buffers they are given, and no module calls `SetHeapSize`.
- [I] The 64 GB alias region holds the 60 GB region after the SDK's node area (1 GB alignment), the 64 MB region, and leaves about 2.9 GB. Unpatched, the Switch 1 game ran with a 64 GB alias region on a Mac ([its note](../010074F013262000/README.md)). Address space only on Android; not measured.
- Not taken: the Switch 1 cuts (a 4 GB outer region, a 512 MB first arena), sized for an iPhone and the Switch 1's pool. Their six sites in this build, should a phone need them: `0x148b0c0`, `0x14344b0`, `0x14344bc`, `0x14344fc`, `0x1434504`, `0x1434514`.

## Open

- Whether main draws with any Switch 1-format shader or one of the six left-out control sections ([Files](#files)): no missing-shader line seen in the runs so far [I: not every area visited].
- [A language the game does not ship](../../../docs/reference/services.md#a-language-the-game-does-not-ship-android-phone-set-to-thai): the first start on a phone (launcher language en-US) crashed at `pc=main+0x114da34` (`x0=0`, `addr=0x50`) right after `menu/font/bf3_us.wisty` was not found in any add-on. The game has no American English: its NACP lists British English (flag 0x70de: ja en-GB fr de it es ko zh-Hant zh-Hans), and no `.arh` has a `/us/` folder or a `_us.` file. Given en-US, the menu resource loader skips the missing font style and its next resource reads it as null (by disassembly and the log). The profile lists the nine languages the game ships (`languages` in `game.tsv`), so en-US reaches it as en-GB, as on a console; with it the game starts with no `DM_LANG` set.
- main imports `nn::err::ShowUnacceptableAddOnContentForUpgradeVersionError`, which the host does not hook; watch for a call.
