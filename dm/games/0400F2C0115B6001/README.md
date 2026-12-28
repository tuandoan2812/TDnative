# The Legend of Zelda: Tears of the Kingdom – Nintendo Switch 2 Edition (`0400F2C0115B6001`)

Version 1.4.3 uses SDK 20.5.22 for Switch 2 and NVN2. It has its own code, graphics and memory layout alongside the [Switch version](../0100F2C0115B6000/README.md). A standalone Edition archive supplies 1.4.3 as its base package (catalog version 0). The packer checks the build IDs of `main`, `subsdk0` and `sdk`.

**Android prewarm (v0, 2026-12-24, open).** Turnip captures supplied 7 additional [draw recipes](vk_prewarm.tsv). The frame-path log recorded a link of at least 16 ms for each pair. Each pair matched only one state in its capture. Startup and gameplay impact remain unmeasured.

## What it needs

- The game requests a 7.88 GiB startup heap and a 9 GiB application pool. The profile uses the heap and alias layout measured in the upstream [1.4.3 bring-up](https://github.com/seedds/nxnative/commit/c6523f335).
- Its boot module is registered by an NRR and collected during Prepare. [Dictionary-compressed NROs](../../../docs/reference/packing.md#dictionary-compressed-nros)
- Its opening movie upscaler uses shaders in the Rouleau resource archive. [Bare Rouleau shader networks](../../../docs/reference/shaders.md#bare-rouleau-shader-networks)
- The Android prologue calls `SetRenderEnableConditional`. On the system driver the HUD appeared over a dark scene with the default replay behavior. With `render_cond on` the cave and characters rendered and the ignored-condition warning disappeared. [Conditional rendering evaluated at replay](../../../docs/reference/rendering.md#conditional-rendering-evaluated-at-replay)

## Prerendered movies

Current, 1.4.3 (2026-12-27, Adreno 840, Qualcomm's driver). Without the cut described below, two 1920x1080 movies at 30 fps ran at about 3 pictures a second: every frame held the GPU for 320-328 ms (up to 428 ms once the phone was hot) with about 41 draws, and the rest of the phone slowed down with it. Decoding took 4.8 ms a picture (24.7 ms at most). Frames before and after the movies took 3-29 ms.

The player (`main+0x2c242e4`) has its renderer make a Rouleau upscaler (`main+0x2c26a8c`: a 45 MB heap and `roulibr::nvn::MovieRenderer`). The renderer's draw (`main+0x2c26b30`) uses it when it exists, else draws the decoded planes itself (`main+0x28efd84`). [patches.py](patches.py) returns at once from `main+0x2c26a8c`, so the draw takes the second path and the teardown (`main+0x2c26ea8`) has nothing to free. The picture is then the decoded one, without the network's clean-up. It is a workaround. With the cut the movies play normally on the same phone, by eye (2026-12-27). Their frame times with it have not been read, their colours have not been compared with the console's, and they have not been run on Turnip.

That the networks are what takes the GPU time is read from the code and the frame times, not from a measurement of each pass.

## Android testing

- A standalone Edition `.nx` identified as `0400F2C0115B6001`. Its three build IDs matched the upstream profile. Desktop packing rewrote all three modules and its registered boot NRO.
- The shader split found 56,834 shaders. A dedicated Vulkan build of the 74 Rouleau compute shaders produced 119 SPIR-V modules, including variants. All passed Vulkan 1.3 validation.
- On the AYN Thor (Adreno 740), the test APK loaded the NRO and rendered the cave prologue on the Qualcomm system driver and Turnip 27.0.0-R3 using the on-demand shader layer. Turnip rendered the characters and the torch during the initial descent.

## Found on this game

- [A game's neural movie upscaler holds the GPU for longer than a movie frame](../../../docs/reference/movies.md#a-games-neural-movie-upscaler-holds-the-gpu-for-longer-than-a-movie-frame-android): [Prerendered movies](#prerendered-movies).

## Open

- The movies with the upscaler cut: their frame times, their colours against the console's, and a run on Turnip.
- The prologue on the Qualcomm driver showed a grid of rectangular artifacts with the on-demand shader layer. Its cause and behavior with the full Vulkan library are unverified.
