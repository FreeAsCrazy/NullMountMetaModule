#!/bin/sh
# 在 Termux 构建 NullMount.kpm（aarch64-linux-android-gcc + KernelPatch 头文件）
set -eu
cd "$(dirname "$0")"

name=NullMount
ver=$(sed -n 's/.*KPM_VERSION("\([^"]*\)").*/\1/p' NullMount.c | head -n1)
[ -n "$ver" ] || { echo "error: KPM_VERSION missing" >&2; exit 1; }

extra=""
if [ "${PROBE:-0}" = "1" ]; then
    extra="-DNM_PROBE=1"
    name=NullMount_probe
elif [ "${GUARDED:-0}" = "1" ]; then
    extra="-DNM_GUARDED=1"
    name=NullMount_guarded
fi
kpm=$PWD/${name}_${ver}.kpm
kp=${KP_DIR:-$PWD/../../../KernelPatch}

aarch64-linux-android-gcc -O1 -std=gnu11 $extra \
    -fno-pic -fno-PIC \
    -fno-stack-protector \
    -fno-asynchronous-unwind-tables \
    -fno-unwind-tables \
    -fno-builtin \
    -I"$kp/kernel/." \
    -I"$kp/kernel/include" \
    -I"$kp/kernel/patch/include" \
    -I"$kp/kernel/linux/include" \
    -I"$kp/kernel/linux/arch/arm64/include" \
    -I"$kp/kernel/linux/tools/arch/arm64/include" \
    -c NullMount.c -o NullMount.o

aarch64-linux-android-gcc -r -nostdlib -Wl,--no-eh-frame-hdr \
    -o "$kpm" NullMount.o
rm -f NullMount.o

llvm-objcopy \
    --remove-section=.eh_frame \
    --remove-section=.eh_frame_hdr \
    --remove-section=.rela.eh_frame \
    "$kpm"

if readelf -rW "$kpm" | grep -q 'R_AARCH64_ADR_GOT_PAGE'; then
    echo "error: $kpm still contains R_AARCH64_ADR_GOT_PAGE" >&2
    exit 1
fi

# /data 为 F2FS，挂载参数含 fsync_mode=nobarrier + lazytime；硬复位可能
# 丢失最近写入。加载到内核前先把新产物刷盘。
sync

echo "built: $kpm"
