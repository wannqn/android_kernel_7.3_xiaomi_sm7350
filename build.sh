#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Renoir native core build. No downloads, installer, or device operations.
set -euo pipefail
KERNEL=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
OUT=${OUT:-$(dirname "$KERNEL")/build-integration/release/out}
LLVM=${LLVM:-1}
PAHOLE=${PAHOLE:-pahole}
JOBS=${JOBS:-6}
export ARCH=arm64 LLVM LLVM_IAS=1
export SOURCE_DATE_EPOCH=$(git -C "$KERNEL" show -s --format=%ct HEAD)
export KBUILD_BUILD_TIMESTAMP=$(LC_ALL=C date -u -d "@$SOURCE_DATE_EPOCH")
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-renoir} KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-build}
export KBUILD_BUILD_VERSION=${KBUILD_BUILD_VERSION:-1}
unset KBUILD_MODPOST_WARN KBUILD_MODPOST_NOFINAL KBUILD_EXTRA_SYMBOLS KCONFIG_ALLCONFIG KCONFIG_CONFIG MAKEFLAGS
kmake() {
    make -C "$KERNEL" O="$OUT" ARCH=arm64 LLVM="$LLVM" LLVM_IAS=1 \
        LOCALVERSION= PAHOLE="$PAHOLE" "$@"
}
configure() {
    mkdir -p "$OUT"
    OUT=$(cd "$OUT" && pwd -P)
    python3 "$KERNEL/renoir/stamp-ack.py" "$KERNEL" "$OUT" --require-clean
    kmake -s rustavailable
    kmake -s gki_defconfig vendor/renoir.config
    for expected in CONFIG_ARCH_SHIMA=y CONFIG_ARM64_4K_PAGES=y \
        CONFIG_MODVERSIONS=y CONFIG_DEBUG_INFO_BTF=y CONFIG_RUST=y \
        CONFIG_QCOM_MMHARDWARE_OTHERS=m CONFIG_QCOM_FSA4480_I2C=m \
        CONFIG_REGULATOR_QCOM_PM8008_LEGACY=m CONFIG_SM_DISPCC_7350=m; do
        grep -Fxq "$expected" "$OUT/.config" || { echo "Missing $expected" >&2; exit 1; }
    done
    for disabled in SCHED_WALT SCHED_BORE ARCH_YUPIK; do
        grep -Fxq "# CONFIG_${disabled} is not set" "$OUT/.config" || { echo "Expected disabled: $disabled" >&2; exit 1; }
    done
    echo "Configured Renoir: $OUT/.config"
}
case "${1:-kernel}" in
    configure) configure ;;
    kernel) configure; kmake -j"$JOBS" Image modules scripts_dtc ;;
    *) echo "Usage: $0 [configure|kernel]" >&2; exit 2 ;;
esac
