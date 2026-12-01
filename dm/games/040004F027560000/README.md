# Orbitals (`040004F027560000`)

A Switch 2 game: v327680, SDK 21.4.2 built for the Switch 2 (`Ounce`), NVN2 (Ampere shaders). Unreal Engine 5.6.1 with Niagara particles and GPUScene instance culling, Wwise 2024.1, Bink movies. Modules `main`, `subsdk0` (movies) and `sdk`. A co-op game for two players, played split-screen.

The profile is upstream nxnative's Orbitals port (computerguy526 and uncraftablexd, its pull request #2442), which plays on the Mac from the title into stage 2 at the game's 30 fps. Its `game.tsv` and shader tables are taken unchanged; this note keeps what holds here and adds the Android state.

**Android: experimental, not in the default game list.** See [Android](#android).

| Setting | Where | Why |
|---|---|---|
| `mem_alias 0x1000000000`, `mem_reserve 0x1028000000`, `mem_stack 0x10000000`, `app_pool 0xCD500000` | [`game.tsv`](game.tsv) | Unreal's 62 GB address region in `nninitStartup` and FMallocBinned3's 37 GB of it: a 64 GB alias region ([memory](../../../docs/reference/memory.md)) |
| `sys_resource 0x1400000` | `game.tsv` | the NPDM declares 20 MB, so virtual address memory is on |
| `zip_store .bk2:.pak:.ttf:.txt:.ucas:.utoc:.metallib` | `game.tsv` | the RomFS's files are compressed already |
| `shader_groups ShaderArchive-Global-=global ShaderArchive-=game` | `game.tsv` | the engine's global shaders and the game's material shaders |
| `draw_barriers game` | `game.tsv` | Mac: Unreal orders its own passes with NVN barriers; full barriers serialised about 54 full-screen passes a frame (15 -> 18 fps at the character select) |
| `enc_thread on` | `game.tsv` | Mac: the 3D scenes draw about 10,000 times a frame |
| `fps_target 30` | `game.tsv` | the game's own rate (`t.MaxFPS 30`, `rhi.SyncInterval 2`), which the Switch 2 holds |

There is no game-specific patch and no rewriter cut.

## Files

- A dump folder or NUP with the update only: v327680 is a whole game (no base is needed). The RomFS is 9.86 GB, 53 files: `Orbitals/Content/Paks/Orbitals-Switch2.{utoc,ucas}` (the 6.8 GB IoStore container), `Orbitals-Switch2.pak`, `global.{utoc,ucas}`, 35 Bink movies.
- `main` build `84dc546cd0896d09582f02293c4edbce`, `sdk` `daa31832ca979cdfbe07b3b09488d8e0`, `subsdk0` `caf9437bacb2aa161d837d5886f19ae8`.

## Shaders

- 23,432 in [`shader_map.tsv`](shader_map.tsv) (3,415 compute, 3,556 vertex, 16,459 pixel, 2 geometry), from the two shader code archives `ShaderArchive-{Global,Orbitals}-SF_GLSL_SWITCH2-SP_GLSL_SWITCH2` (40,995 shaders, Oodle, in the IoStore container). The game's own Oodle decodes them in the Mac host (the NSP script's `decode_ue_shaders`), so the split needs that step once; the phone cannot split this game itself.
- The archives hold NVN2 records, not `LSLG` ones ([Unreal Engine 5.6 shader code archives for the Switch 2](../../../docs/reference/shaders.md#unreal-engine-56-iostore-shader-libraries)). With that reader this repository's split gives the four tables (`shader_map.tsv`, `shader_facts.tsv`, `shader_pairs.tsv`, `pso_pairs.tsv`) byte for byte as upstream's profile has them (2026-11-13).
- The Android library (Vulkan chain `00c4f2e9d8ad`, 2026-11-13, built on the Mac from the split's package): 23,427 of the 23,432 build (3,410 of 3,415 compute, every pixel, vertex and geometry shader), 620 MB. The 5 left use Ampere instruction 0x394, which neither this translator nor upstream's decodes. The compute shaders keep their images' handles in the game's uniform buffer, `c[3]`: 7,044 `img_ubo` bindings ([Images whose handle is in the game's uniform buffer](../../../docs/reference/shaders.md#images-whose-handle-is-in-the-games-uniform-buffer)).
- [`pso_manifest.tsv`](pso_manifest.tsv) is empty.

## Android

- **Current (2026-11-14):** on an AYN Thor (Adreno 740) the game reaches the title screen at 30 fps with music and "A Start". Its 3D background was black ([Buffer textures on Android](../../../docs/reference/rendering.md#buffer-textures-on-android)). With that fix the title screen's background draws in the game. Bring-up uses Turnip T30 (`DM_VK_DRIVER`). It played a 30-minute session and a run of 2,534 frames, but one of two short runs crashed (below). The system driver (Qualcomm's 512.676, no placed maps) is not usable for now. Not yet checked past the title.
- **Open (2026-11-14): heap corruption, cause unknown.** 8 of 9 system-driver runs crashed within about 90 s, and 1 of 2 Turnip runs did. Corrupt values show up in two places. In game objects (all in `main+0x1537000`-`0x157f400`): the game's `memcpy` (`sdk+0x7c40e8` from `main+0x153e3c0`) wrote to `0x40aa1b100000`, a pooled object's field +0x10 holding the pool address `0x40aa1b1000` shifted left by 8. There was a read of a reserved, never-mapped range (`main+0x1538fc4`, also on Turnip) and small addresses (`0x2`). In the host's small objects on the Vulkan completion thread: a submission's op array (`post_run`, `vka_exec.c`) and deferred image-destroy records (`vka_tex.c`). It happens with buffer textures off (`DM_VK_TBUF=0`) and with every pool placed at creation (`DM_VK_PLACE_LAZY=0`). No thread stack was copied back over memory the game had freed (`DM_UE_FREE_CHECK`), and the completion records showed no double or late post. On Android the game's Unreal heap is served from the process's own malloc (Scudo, `plat_android.c`), which the host's objects share, so a stray write from either side lands in the other's. On the Mac it is a separate zone. Next: a run with GWP-ASan (`android:gwpAsanMode`) for the allocation and free stacks, or an Unreal heap apart from the host's malloc.

## Open

- What upstream's port needed beyond the profile is partly Metal-specific (threadgroup fences in warp-synchronous code) and partly host fixes upstream has and this repository may not (the layer frame history Unreal's vsync thread waits on, more than 16 vertex attributes, NVN2 compute's second push block, the controller applet's maximum). Which of them the Android path needs is not known yet.
- The game reports itself as a trial (Friend's Pass); the local co-op path is not gated by it (upstream's note).

## Found on this game

- [Unreal Engine 5.6 shader code archives for the Switch 2](../../../docs/reference/shaders.md#unreal-engine-56-iostore-shader-libraries): the split stopped at shader 0.
- [Images whose handle is in the game's uniform buffer](../../../docs/reference/shaders.md#images-whose-handle-is-in-the-games-uniform-buffer): 1,034 compute shaders refused, 2,871 images bound null.
- [An image write's coordinate lost by promote_locals](../../../docs/reference/shaders.md#an-image-writes-coordinate-lost-by-promote_locals): 189 compute shaders.
- [Shared memory with a buffer's array stride](../../../docs/reference/shaders.md#shared-memory-with-a-buffers-array-stride): 24 compute shaders.
- [Thread stacks from the host's Unreal heap](../../../docs/reference/memory.md#thread-stacks-from-the-hosts-unreal-heap): a stack across two Scudo mappings refused by `MapMemory`.
- [Buffer textures on Android](../../../docs/reference/rendering.md#buffer-textures-on-android): the title screen's background was black.
