#!/system/bin/sh
# Shared functions for NullMountMetaModule's APatch metamodule scripts.

NM_ID="NullMountMetaModule"
NM_DATA="/data/adb/modules_config/$NM_ID"
KPM_PROC="/proc/NullMount"
LOADER="$MODDIR/bin/nm"
BOOT_SEMAPHORE="$NM_DATA/.booting"
DUMP_RULES_FLAG="$NM_DATA/dump_rules"
PROP_FILE="$MODDIR/module.prop"
BASE_DESC="APatch 元模块：以 VFS 路径重定向实现模块文件的随时热更新注入，不暴露mount痕迹；包含 KPM、nm CLI 和 WebUI，开机自动加载KPM模块NullMount，KPM模块可独立。"

klog()      { echo "<6>NullMountMetaModule: $*" > /dev/kmsg; }
klogwarn()  { echo "<4>NullMountMetaModule: $*" > /dev/kmsg; }
klogerr()   { echo "<3>NullMountMetaModule: $*" > /dev/kmsg; }

try() {
    local out
    out=$("$@" 2>&1) && return 0
    klogerr "$1 failed: $(echo "$out" | head -n 3 | tr '\n' ' ')"
    return 1
}

disable_module() {
    touch "$NM_DATA/disable"
    sed -i "s|^description=.*|description=[$1] \\\\n$BASE_DESC|" "$PROP_FILE"
    rm -f "$BOOT_SEMAPHORE"
}

# KPM 由 KernelPatch 在 post-fs-data 之前从 /data/adb/ap/kpm/<id>/<id>.kpm 加载。
# 这里只等待 proc 节点，不再自行 insmod。
ensure_kpm_loaded() {
    local n=0
    while [ "$n" -lt 15 ]; do
        if [ -e "$KPM_PROC" ] && "$LOADER" version >/dev/null 2>&1; then
            return 0
        fi
        sleep 1
        n=$((n + 1))
    done
    klogerr "KPM not loaded ($KPM_PROC missing)"
    return 1
}

_lock_acquire() {
    local n=0
    command exec 9>>"$1" || return 1
    until "$LOADER" --try-lock <&9; do
        if [ "$?" -ne 1 ] || [ "$((n += 1))" -ge "$2" ]; then
            _lock_release
            return 1
        fi
        sleep 1
    done
}

_lock_release() { exec 9>&-; }

bootloop_check() {
    if ! _lock_acquire "$NM_DATA/.boot.flock" 15; then
        klogerr "failed to acquire boot lock"
        return 1
    fi

    local current prev
    current=$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)
    [ -z "$current" ] && current="fallback-$(date +%s)"

    if [ -f "$BOOT_SEMAPHORE" ] && [ -s "$BOOT_SEMAPHORE" ]; then
        prev=$(cat "$BOOT_SEMAPHORE" 2>/dev/null || echo "MISSING")
        if [ "$prev" != "$current" ]; then
            klogerr "Bootloop detected (prev=$prev current=$current)"
            _lock_release
            disable_module "🚨 Bootloop Prevented"
            return 1
        fi
    else
        klog "NullMountMetaModule module boot log started"
        echo "$current" > "$BOOT_SEMAPHORE"
    fi

    _lock_release
    return 0
}

dump_all_rules_logcat() {
    log -t NullMountMetaModule -p i "rules dump started (triggered $*)"

    "$LOADER" rule list 2>&1 | {
        buf=""
        n=0
        while IFS= read -r line; do
            [ -n "$line" ] || continue
            if [ -n "$buf" ] && [ $(( ${#buf} + ${#line} + 3 )) -gt 900 ]; then
                log -t NullMountMetaModule -p i "$buf"
                buf="$line"
            else
                buf="${buf:+$buf ; }$line"
            fi
            n=$((n + 1))
        done
        [ -n "$buf" ] && log -t NullMountMetaModule -p i "$buf"
        log -t NullMountMetaModule -p i "rules dump end (total $n rules)"
    }
}
