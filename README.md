# Linux 7.3 for Xiaomi Renoir (SM7350)

Android Common Kernel android18-7.3, Linux 7.3.11, adapted for Xiaomi
Mi 11 Lite 5G (Renoir, Snapdragon 780G / SM7350 / Shima).

This release-source branch targets Renoir only. The generic ACK tree and
shared Qualcomm drivers remain; unrelated upstream hardware codenames are
not board support for this phone.

## Build

The configuration consists of ACK gki_defconfig and exactly one phone
fragment, arch/arm64/configs/vendor/renoir.config. The accepted V10 profile
uses native scheduling (WALT and BORE disabled), the ACK 4 KiB suffix,
Rust Binder and BTF.

Use the pinned Android Clang/Rust toolchain in [BUILDING.md](BUILDING.md).
Run ./build.sh configure to generate the config, and ./build.sh kernel to build
the core Image and in-tree modules in a separate output directory.

Vendor modules and device trees are maintained separately and must match the
selected clean kernel commit and build ABI. A production installation package
is a separate project; do not flash the core-only build outputs or reuse the
archived temporary Android RAM staging images as production partition images.

## Provenance

The port takes platform knowledge from the working
[ianchb Renoir 6.12 trees](https://github.com/ianchb/android_kernel_xiaomi_sm7350)
and starts from the Qualcomm-aware
[7.3 Redmi kernel reference](https://github.com/xiaomi-sm7325-devs/redwood-7.3-kernel)
maintained by Suvojeet Sengupta. The original commit history, upstream
copyright notices and licenses are retained. Other credits include Google
(ACK), Qualcomm/CodeLinaro and the Linux kernel community.

ACK contribution guide: [README.ACK.md](README.ACK.md).

GPL-2.0, like the Linux kernel. See [COPYING](COPYING).
