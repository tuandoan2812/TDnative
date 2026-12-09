# Stellar Blade Complete Edition (`0400341027E14000`)

Base package v0, in-game version 1.0.0. Unreal Engine 4.26.2 uses SDK 21.4.0, NVN2 and Bink 2. The profile uses a 64 GiB virtual alias region for the observed 62 GiB engine reservation.

## Validation

Upstream reached the beach combat tutorial on the Mac. Android Prepare succeeded from the installed `.nx`, and both the Qualcomm system driver and Turnip completed the 62 GiB virtual alias reservation. The default settings reached Android's low-memory kill. With the stronger RAM saver, both drivers reached the intro after starting a new game and then reported `VK_ERROR_DEVICE_LOST`. Turnip reproduced the loss with FSR 1 in place of GSR2. Open on Android: the cause of the device loss and validation of the beach combat tutorial.
