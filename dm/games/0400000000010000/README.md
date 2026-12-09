# Super Mario Odyssey - Nintendo Switch 2 Edition (`0400000000010000`)

Experimental Android profile for the standalone Switch 2 application. The archive contains only its base snapshot (`v0`), with display version 1.4.1 in the control metadata. It uses Nintendo EPD's sead and agl engine with NintendoWare and SDK 20.5.4 (Ounce). The profile loads `main`, `subsdk0` (NintendoSDK_movie), and `sdk`. The [Switch 1 release](../0100000000010000/README.md) has its own title ID and builds.

## Files and shaders

- The full split scanned 4,988 RomFS files and `main`. It recovered 66,059 unique NVN2 shaders (26,894 vertex, 39,049 pixel, 113 compute, and 3 geometry). The keys were verified against all records in the extracted package. The Switch 1 profile shares none of these keys.
- The shader map records first appearances in `ShaderData` (52,392), `EffectData` (10,060), `SystemData` (3,500), `main` (83), and `LayoutData` (24). The split recorded 25,878 BNSH variation pairs and 13,699 supplemental BAHS pipeline pairs.
- A selected Vulkan build of 2,824 shaders from the opening sequence and their interface partners passed `spirv-val --target-env vulkan1.3` for every module. The phone runs exercised the on-demand layer from an empty cache and used this selected library (profile input digest `2032a1776430`) for repeatable gameplay checks.

## Runtime status

Android bring-up on an AYN Thor (Adreno 740, Android 13) with the Qualcomm system driver (driver ID 8, V@0676.53) and Turnip v27.0.0-R3 (driver ID 18), using the provisional host and the experimental build. The game allocated a 4.22 GiB heap in the profile's 9 GiB heap region.

- Both drivers passed mode selection from an empty shader cache. Missing shaders temporarily hid parts of the picture while the on-demand layer compiled them. With the selected library in place, both drivers rendered Cap Kingdom on copies of the test save and completed a 20-second movement and jump route. The Thor's physical jump button and stick were also confirmed on the provisional Turnip run. The game requested 60 fps and reached it in the menus. At the end of those routes, the 60-frame samples were 31.0 fps on Qualcomm and 41.7 fps on Turnip, with about 20 ms of GPU time per frame on each. Some draws were still skipped as the on-demand library filled.
- **Open:** The first run with an empty shader layer stopped at `main+0x6755b8` while handling `LayoutData/ModeSelect`. At the fault, `ldr x8, [x8]` dereferenced a null virtual table pointer during `sead::ExpHeap` cleanup. The layer had reported two missing shaders from `agl_common.sharcb` and compiled both after the crash. A run that loaded those two shaders at startup passed mode selection. A second cold boot of the same host also passed mode selection with an empty shader layer. The cause of the original null pointer remains open. The profile supplies the first observed vertex/pixel pair to the launcher. In the two experimental cold runs, the game had already queued both requests by the time the seeder ran.
