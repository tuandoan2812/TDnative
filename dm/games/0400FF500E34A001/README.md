# Xenoblade Chronicles: Definitive Edition - Nintendo Switch 2 Edition (`0400FF500E34A001`)

Program 1 of `0100FF500E34A000`, 2.0.0 (`v0`, a base package of its own). SDK 21.4.4 built for the Switch 2 (`Ounce`), NVN2 with DLSS. Monolith's engine, as [the Switch 1 game](../0100FF500E34A000/README.md) and the Switch 2 Editions of [Xenoblade Chronicles 2](../0400E95004038001/README.md) and [3](../040074F013262001/README.md).

**Status on Android (current):** bring-up. It runs on an AYN Odin 3 at 51 to 60 fps with Turnip and Keep GPU clock up ([second run](#second-run-turnip-and-the-gpu-clock-floor)), up from 16 to 24 on the system driver without it; the player reports that the picture looks right. No full play-through. The profile comes from the game's files and from the two sister editions. Rows marked [V] are read from this game's files or code, [C] are carried from the sister editions and unchecked here.

## What it needs

| Setting | Where | Why |
|---|---|---|
| `modules main subsdk0 subsdk3 sdk` | [`game.tsv`](game.tsv) | [V] `sdk`, `subsdk0` and `subsdk3` are the same builds as Xenoblade Chronicles 2's edition. Nothing imports what only `subsdk1` (`NintendoSDK_DLSS`) or `subsdk2` defines; `main` takes 57 `nvnDlss*` functions from the NVN loader, which the host supplies |
| `mem_reserve 0x1028000000`, `mem_alias 0x1000000000`, `app_pool 0x240000000`, `sys_resource 0x6000000`, `core_mask 0x3f` | `game.tsv` | [V] `main+0x9c04a0` reserves 60 GB and `main+0x96a314` 64 MB. The 60 GB call has one caller chain (`nninitStartup`, `main+0x7098`), so Xenoblade Chronicles 2's cut of a second reservation is not needed. The NPDM declares 96 MB of system resource and cores 0 to 5 |
| `mem_map_limit on`, `place_part_mb 32`, `low_ram_addr_noplace on` | `game.tsv` | [C] |
| `dlss_standin 1`, `dlss_input_range 4 1` | `game.tsv` | [V] the need: `main+0x7745e0` returns before any DLSS call unless the render size lies inside the range `nvnDlssNetworkBuilderGetOptimalSettings` gave (`main+0x7742c0`), as in Xenoblade Chronicles 3's edition. [C] the bounds |
| `fps_limit 60` | `game.tsv` | [V] `nnMain` starts the game at 60 (`main+0x72f0`), or at 30 when the object's `+0x118` is 1; what sets that is open |
| `recommend` rows for the driver and the upscaler | `game.tsv` | [C] Turnip and FSR 3.1 |
| `recommend any keep_gpu=on` | `game.tsv` | [V] the need: [first run](#first-run-on-a-phone); with it, [second run](#second-run-turnip-and-the-gpu-clock-floor) |

No `languages` key: the program's control data has an American English icon, so `en-US` is one of its languages.

## Files

- Program 1's own RomFS holds only `dummy.bin`. `main` mounts its own RomFS (`rom:`) and each add-on (`aoc%d:`); it imports no program-indexed `MountRom`, so it never reads program 0's RomFS. All its data is in the add-on `0100FF500E34B001` (21.4 GB). Without the add-on the game has no data.
- One `.nup` can hold both programs, each as a base package, and the add-on: [NUP.md, Programs](../../../android/NUP.md#programs).
- The pack is made by the phone's Prepare (in an APK that also has the original game's profile, with the card's edition switch on), or on a computer: `scripts/pack_android.py <file>.nup --program 1 --out <folder>`. In an APK with this profile alone, the whole Prepare finished on an Android 15 emulator (x86_64 with ARM translation): all 16,990 shaders, and the same four modules as a computer's pack.
- Shaders (`shader_map.tsv` and the tables beside it): 16,990 (compute 33, geometry 3, pixel 11,428, vertex 5,526), 6 of them in `main`, the others in the add-on. All of them translate (Vulkan library `20511c5d0b50`, 17,015 modules, every one valid for spirv-val). The tables leave out program 0's shaders, which this program never loads. The split leaves out six control sections of `main` that have no code area (`main+0xa0e928` and on), as in Xenoblade Chronicles 3's edition.

## First run on a phone

AYN Odin 3 (Adreno 830, 16 GB, Android 15), Qualcomm's system driver v800.72, handheld, FSR 3.1, no cap below 60, 158 s, 3,669 frames, stopped by the player. No crash; sound without underruns; 5.1 GB of GPU memory.

- **Frame rate:** 46 to 58 fps while little is drawn, 16 to 24 fps in 3D scenes (440 to 1,960 draws a frame).
- **GPU clock:** 160 to 443 MHz in nearly every reading of those scenes, of 1,100, at 30 to 46 ms of GPU time a frame, thermal status 0. Keep GPU clock up was off (its default). The profile now recommends it.
- **CPU side:** the replay's recording takes 25 to 29 ms a frame in the heaviest scenes (444 render passes a frame; the encoder's pass calls are 12.7 ms of it), so 60 fps there needs more than the clock. Resolved on Turnip (below); open on the system driver.
- **Render size:** the game renders 708x400 to 848x480, FSR 3.1 takes it to 1397x786, and the game's NDSR stand-in to 1920x1080.
- **Pipelines:** 506 made on the frame path, 73 of them 16 ms or longer: stutter where something is first seen, less in later runs.

## Second run: Turnip and the GPU clock floor

Same phone, Turnip Gen8 patched V41 (Mesa 27.0.0-devel), Keep GPU clock up on, TV mode (`DM_OPMODE=1`; the first run was handheld), FSR 3.1, about 7 minutes, 23,400 frames, stopped by the player. No crash; sound without underruns. Driver, floor and mode changed together, so the gain is not split between them.

- **Frame rate:** 51 to 60 fps in 3D scenes with 1,000 to 2,300 draws; 45 fps for 5 s where new pipelines were made.
- **GPU:** 900 to 1,100 MHz, 11 to 16 ms a frame. Where it falls short of 60, recording start to GPU end is 17 to 18 ms: just over the period, GPU-bound. **CPU side:** recording 3 to 8 ms a frame (25 to 29 on the system driver).
- **Sizes:** TV mode's crop is 3072x1728 (`window_table` entry 2) and its DLSS output 1536x864 (6/12), as in Xenoblade Chronicles 3's edition; handheld's is 1920x1080 (entry 4) with 1397x786 (8/11, not that edition's 8/12). The render is 768x432 to 1024x576 in TV mode.
- **Heat:** thermal headroom rose from 0.31 to 0.97 in about 5 minutes (1.0 is severe throttling), thermal status 2 at the worst, still 59 fps then.
- **Hitches:** the first pass through an area: up to 0.67 s once, otherwise 50 to 150 ms, from pipelines made on the frame path.

Handheld mode on the same driver and settings, two later runs: a steady 60 fps at about 1,500 draws and 400 passes a frame, GPU 8.7 ms, thermal headroom 0.69. amiibo work from dump files (a player's report).

## Found on this game

- [Early fragment tests from the control section](../../../docs/reference/shaders.md#early-fragment-tests-from-the-control-section): the dark shape through walls (below).
- [Rasterizer discard preserves vertex storage writes](../../../docs/reference/rendering.md#rasterizer-discard-preserves-vertex-storage-writes): the auto exposure (below).
- [The GPU stays at a low clock after a menu](../../../docs/reference/frame-rate.md#the-gpu-stays-at-a-low-clock-after-a-menu-the-systems-cap-moved-by-the-adpf-reports-android).
- [Monolith's shader containers](../../../docs/reference/shaders.md#monolith-arh1-xbc1-and-hcpsslct-shader-containers): uncompressed `XEFB` effect packs lost their shaders.
- [Prepare refuses a Switch 2 Edition](../../../docs/reference/packing.md#prepare-refuses-a-switch-2-edition-or-finds-none-of-its-shaders).
- [A NUP file with two base packages is refused](../../../docs/reference/packing.md#a-nup-file-with-two-base-packages-is-refused).

## Resolved

- **A dark shape through walls** (resolved; the player confirms it gone on the AYN Odin 3 after a shader update; seen in the Commercial District and Colony 9, handheld mode, Turnip): a translucent dark patch, like the outline of something behind, on whatever stands in front of it. Not the upscaler (the same with FSR 3.1 off).
  - A full scan (`DM_VK_FS_SCAN`, 279 shaders) loses the patch with only two left out: `166eac140e045d0d` and `e6d18dd1a7ea428f` (`shd_lgt.wishp`, variants 3.217 and 3.219), the light probe volumes. Each volume is a marker draw into the stencil (`8595ca53890be3bc`), then a box with depth LEQUAL and stencil EQUAL whose shader sets the volume's bit in a storage image, counts the bits already there and writes its index into that slot of a per-pixel list, which `52d70235e8774537` reads.
  - Their control sections ask for early fragment tests and the translation dropped the flag, so the bit was also stored where the box is hidden behind a wall. A later volume then took the wrong slot there. 531 pixel shaders set the flag; two of them write depth and stay late. Retranslated, the other 529 differ from before by the `EarlyFragmentTests` mode alone, and 118 shaders without the flag are identical.

## Open

- The system driver with Keep GPU clock up.
- Auto exposure: vertex shaders `d17f276da81a0425` and `f5cf8e95486f9fef` (`shd_post.wishp`, programs 130.0 and 130.1; uniforms `gCount1` to `gCount12`, `gPrevRange`; storage `gOutputRange`, `gOutputBucket`) run with rasterizer discard and feedback on and capture nothing. The replay dropped them in the first run, so the exposure was never written; the second run drew them, and the player reports the brightness right (no comparison with the first run's picture). The log still has a `[RED]` line for each (`no capture layout was noted`): harmless here.
- On that emulator (no usable GPU driver) the main thread stays busy after `nninitStartup` with no further log line. The Odin 3 goes on past that point, so it does not stop the game on a phone; the cause on the emulator is not looked into.
- `window_table`: `main+0xa0e108` holds the same seven frame sizes as Xenoblade Chronicles 3's edition (`2560x1440,3840x2160,3072x1728,2560x1440,1920x1080,1536x864,1280x720`). Not enabled: the entries the two modes use are now known (second run), the docked index sites of this main are not.
- `aspect`, `tiled_wb_target` and the frame generation keys of the sister editions. `xfb_gs` is not needed: no shader of this game declares a capture (all 16,990 read).
- Program 0 of the same package (2.0.0, `main` `7e1df8e0…`) is not a registered build of [the Switch 1 profile](../0100FF500E34A000/README.md), which knows 1.1.2.
