# Super Mario Odyssey - Nintendo Switch 2 Edition (`0400000000010000`)

Experimental Android profile for the standalone Switch 2 application. The archive contains only its base snapshot (`v0`), with display version 1.4.1 in the control metadata. It uses Nintendo EPD's sead and agl engine with NintendoWare and SDK 20.5.4 (Ounce). The profile loads `main`, `subsdk0` (NintendoSDK_movie), and `sdk`. The [Switch 1 release](../0100000000010000/README.md) has its own title ID and builds.

## Files and shaders

- The full split scanned 4,988 RomFS files and `main`. It recovered 66,059 unique NVN2 shaders (26,894 vertex, 39,049 pixel, 113 compute, and 3 geometry). The keys were verified against all records in the extracted package. The Switch 1 profile shares none of these keys.
- The shader map records first appearances in `ShaderData` (52,392), `EffectData` (10,060), `SystemData` (3,500), `main` (83), and `LayoutData` (24). The split recorded 25,878 BNSH variation pairs and 13,699 supplemental BAHS pipeline pairs.
- A selected Vulkan build of 2,824 shaders from the opening sequence and their interface partners passed `spirv-val --target-env vulkan1.3` for every module. The phone runs used the on-demand shader layer.

## Runtime status

Android bring-up on an AYN Thor (Adreno 740, Android 13) with the Qualcomm system driver (driver ID 8, V@0676.53) and Turnip v27.0.0-R3 (driver ID 18), using host `c930797bed52`. The game allocated a 4.22 GiB heap in the profile's 9 GiB heap region.

- With the startup shaders cached, Turnip drew the opening cutscene and Cap Kingdom, and the Thor's physical jump button and stick worked. The system driver drew Cap Kingdom after restarting with a warm shader layer and resuming a copy of the test save. It completed a 20-second movement route, including jumps. The game requested 60 fps and reached it in the menus. Cap Kingdom screenshots showed about 40–42 fps on Turnip. The system driver's final 60-frame sample after the movement route was 26.5 fps with 26.6 ms of GPU time per frame. These were different routes.
- **Open:** The first run with an empty shader layer stopped at `main+0x6755b8` while handling `LayoutData/ModeSelect`. At the fault, `ldr x8, [x8]` dereferenced a null virtual table pointer during `sead::ExpHeap` cleanup. The layer had reported two missing shaders from `agl_common.sharcb` and compiled both after the crash. A run that loaded those two shaders at startup passed mode selection. A second cold boot of the same host also passed mode selection with an empty shader layer. The cause of the original null pointer remains open. The profile seeds the first observed vertex/pixel pair so translation can start while the title loads.
