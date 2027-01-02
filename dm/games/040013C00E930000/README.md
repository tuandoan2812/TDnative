# Hollow Knight: Silksong – Nintendo Switch 2 Edition (`040013C00E930000`)

Nintendo Switch 2 build 1.0.30000 uses Unity 6000.0.50f1, FMOD, SDK 20.5.14, and NVN2. The Switch 2 build ships the movie library in its SDK module. Unity assets are under `Data/`. The profile records the main and SDK build IDs and the memory layout declared by this build.

## Validation

Upstream reached Moss Grotto on the Mac.

Android test app, 2026-12-10, AYN Thor (Adreno 740, Android 13): Prepare completed from a standalone Switch 2 dump folder, with shaders built on demand. The opening cinematic completed on Qualcomm's system driver and Turnip v27.0.0-R3, with 2,386 pictures delivered on each. FMOD fed the audio output, and a short Moss Grotto playthrough exercised movement on both drivers at about 60 fps.

On 2027-01-01 the Android test app built all shaders ahead of time on the same device using these tables. No pipeline failed during the runs.

| | Turnip v27.0.0-R4 | Qualcomm (system) |
|---|---|---|
| Title, file menu, and the panes Inventory, Crest, Tasks, Journal and Map | 60 fps | 60 fps |
| Loading public saves, including one in Deep Docks | 60 fps | 60 fps |
| GPU busy p50 in the rooms | 1.4 ms | 5.2 ms |
| Save and quit to the title, then another file | works | works |

Turnip v27.0.0-R3, Turnip T31, TurnipZ v0.5.0 and Qualcomm 886.6 loaded a save and drew its first room at 60 fps too. On R3 and 886.6 the Android UI on the second screen showed visual corruption.

The diagonal seam seen on Qualcomm on 2026-12-10 did not recur. On 2027-01-01 the title background gradient matched Turnip R4 even at 22× contrast.

## Shaders

- The 3,490 shaders include 1,709 vertex, 1,713 pixel, 67 compute and one geometry shader. The Vulkan library holds 3,490 modules in 7.1 MB.
- The shader splitter read the Switch 2 program and its files from the game's `.nx`. `shader_map.tsv` records the first source for each key.

## Pipelines

Across six drivers the game used 102 graphics pipelines with 64 shader pairs. `vk_prewarm_graphics.tsv` already had 62 of the pairs, and their draws never waited. The other two draws waited 10.6 ms and 2.4 ms on the frame path. [`vk_prewarm.tsv`](vk_prewarm.tsv) now includes both draws. The effect on a cold start remains unmeasured.

## Open

- The original dual-platform `.nx` now opens on a Mac. Phone validation is still pending. The 2027-01-01 runs used a copy with the Switch 2 program set as the main one.

## Found on this game

- [An `.nx` with the Switch 1 and the Switch 2 version of a game is refused](../../../docs/reference/packing.md#an-nx-with-the-switch-1-and-the-switch-2-version-of-a-game-is-refused).
- [H.264 initialization carries the parameter sets](../../../docs/reference/movies.md#h264-initialization-carries-the-parameter-sets).
