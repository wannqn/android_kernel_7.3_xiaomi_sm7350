# Building the Renoir kernel

Use x86_64 Linux with Android Clang 22.0.2 (r596125), Rust 1.88.0,
bindgen 0.72.1, pahole 1.25, and standard Linux kernel build dependencies
(make, Git, bc, bison, flex, OpenSSL, libelf, zlib and Python 3).
Select the pinned toolchain on PATH before starting; the script does not
download dependencies or modify host settings.

The existing Renoir engineering checkout exposes its pinned environment
through the sibling build-integration/env.sh. For a standalone checkout,
provide an equivalent toolchain and set PAHOLE if it is not on PATH.

## Configuration only

    OUT=/absolute/separate/output ./build.sh configure

The script requires a clean Git checkout, refuses to overwrite an output
from another commit (or an unstamped build), stamps the actual commit with
the ACK Android release/KMI format and generates only:

    gki_defconfig vendor/renoir.config

The device fragment incorporates all decisions from the accepted V10 profile:
Shima/Lahaina, the 4 KiB page size, Rust Binder, module versions, BTF, native
scheduler.
The previously tested DISPCC, FSA4480, Xiaomi hardware-status and legacy PM8008
providers live in the native kernel tree. The two new module config symbols
preserve existing V10 providers; see [special provider provenance](renoir/V10-specials.md).
There are no other phone fragments or board-specific installer steps.

## Build the core

    OUT=/absolute/separate/output JOBS=6 ./build.sh kernel

This builds Image, in-tree modules and DTC helpers with standard Kbuild.
Without an explicit OUT, the default is build-integration/release/out in the
sibling workspace. Keep the signing key private; use a consistent authorized
build signing certificate and rebuild/requalify external modules for the exact
kernel release, CRCs and BTF base. Do not use unrelated prebuilt modules.

The generated kernel and source configuration are not a recovery installer.
Native Android init and logical DLKM partition packaging must be prepared and
verified separately together with the matching Renoir vendor modules and DT
artifacts. This repository does not modify partitions, AVB, userdata or the
connected phone. Preserve original working images until a device test has
confirmed the complete production package.
