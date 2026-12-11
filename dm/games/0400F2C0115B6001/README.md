# The Legend of Zelda: Tears of the Kingdom – Nintendo Switch 2 Edition (`0400F2C0115B6001`)

Version 1.4.3 uses SDK 20.5.22 for Switch 2 and NVN2. It has its own code, graphics and memory layout alongside the [Switch version](../0100F2C0115B6000/README.md). A standalone Edition archive supplies 1.4.3 as its base package (catalog version 0). The packer checks the build IDs of `main`, `subsdk0` and `sdk`.

## What it needs

- The game requests a 7.88 GiB startup heap and a 9 GiB application pool. The profile uses the heap and alias layout measured in the upstream [1.4.3 bring-up](https://github.com/seedds/nxnative/commit/c6523f335).
- Its boot module is registered by an NRR and collected during Prepare. [Dictionary-compressed NROs](../../../docs/reference/packing.md#dictionary-compressed-nros)
- Its opening movie upscaler uses shaders in the Rouleau resource archive. [Bare Rouleau shader networks](../../../docs/reference/shaders.md#bare-rouleau-shader-networks)

## Android testing

- A standalone Edition `.nx` identified as `0400F2C0115B6001`. Its three build IDs matched the upstream profile. Desktop packing rewrote all three modules and its registered boot NRO.
