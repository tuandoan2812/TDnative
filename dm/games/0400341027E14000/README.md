# Stellar Blade Complete Edition (`0400341027E14000`)

Base package v0, in-game version 1.0.0. Unreal Engine 4.26.2 uses SDK 21.4.0, NVN2 and Bink 2. The profile uses a 64 GiB virtual alias region for the observed 62 GiB engine reservation.

## Validation

Android bring-up profile for explicit test builds using `-PnxGames=0400341027E14000`.

Upstream reached the beach combat tutorial on the Mac. Android Prepare succeeded from the installed `.nx`, and both the Qualcomm system driver and Turnip completed the 62 GiB virtual alias reservation. The default settings reached Android's low-memory kill. With the stronger RAM saver, both drivers reached the intro after starting a new game and then reported `VK_ERROR_DEVICE_LOST`. Turnip reproduced the loss with FSR 1 in place of GSR2. On the rerun after the sampler fix, Turnip still lost the device during the intro. Its last observed GPU breadcrumb preceded compute shader `5c01ee27f4aa3382`, followed in the recording by `8294b8f20429b263`. Both use a bindless texture pool and formatless storage-image writes. A lost device can leave the breadcrumb buffer incomplete, so the failing operation remains open along with beach tutorial validation.

## Found on this game

- [Linear samplers paired with integer image views](../../../docs/reference/rendering.md#linear-samplers-paired-with-integer-image-views-android). The integer-format validation errors cleared on the Qualcomm driver after the sampler fix. The render path still reported separate validation errors for unfilterable formats and storage texel buffer writes.
