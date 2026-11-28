#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"
[ -d "$NM_DATA" ] || mkdir -p "$NM_DATA"

if [ -f "$NM_DATA/disable" ]; then
    klog "SKIPPED initialization, Safe mode active"
    exit 0
fi

if ! bootloop_check; then
    exit 1
fi

if ! ensure_kpm_loaded; then
    disable_module "❌ KPM not loaded"
    exit 1
fi

klog "Kernel API ready (post-fs-data)"
exit 0
