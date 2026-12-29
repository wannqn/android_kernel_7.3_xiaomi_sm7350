# Linux 7.3 for Xiaomi Renoir (SM7350)

Android Common Kernel android18-7.3, Linux 7.3.11 for Xiaomi
Mi 11 Lite 5G (Renoir, Snapdragon 780G / SM7350 / Shima).

## Build

Use the pinned Android Clang and Rust toolchain in [BUILDING.md](BUILDING.md).
The kernel uses ACK `gki_defconfig` and the device-specific
`arch/arm64/configs/vendor/renoir.config` fragment.

    OUT=/absolute/separate/output ./build.sh configure
    OUT=/absolute/separate/output ./build.sh kernel

Build matching vendor modules and device trees for the same kernel release
and module ABI before preparing an installation package.

ACK contribution guide: [README.ACK.md](README.ACK.md).

GPL-2.0, like the Linux kernel. See [COPYING](COPYING).
