#!/system/bin/sh

VOLUME_TIMEOUT=10
VOLUME_POLLS=$((VOLUME_TIMEOUT * 10))

wait_volume_key() {
    local want step key_cn tmp pid i remaining
    want=$1
    step=$2
    key_cn=$3
    tmp="${TMPDIR:-/data/local/tmp}/nm-vol-$$"
    if ! : > "$tmp" 2>/dev/null; then
        tmp="/data/local/tmp/nm-vol-$$"
        : > "$tmp" || return 1
    fi
    getevent -lq > "$tmp" 2>/dev/null &
    pid=$!
    ui_print "- ${step}/3次确认安装？ ${VOLUME_TIMEOUT}秒按下，音量${key_cn}"
    i=0
    while [ "$i" -lt "$VOLUME_POLLS" ]; do
        if grep -q "KEY_VOLUME${want}.*DOWN" "$tmp" 2>/dev/null; then
            kill "$pid" 2>/dev/null
            wait "$pid" 2>/dev/null
            rm -f "$tmp"
            return 0
        fi
        sleep 0.1
        i=$((i + 1))
        if [ $((i % 10)) -eq 0 ]; then
            remaining=$((VOLUME_TIMEOUT - i / 10))
            if [ "$remaining" -gt 0 ]; then
                ui_print "- ${step}/3次确认安装？ ${remaining}秒按下，音量${key_cn}"
            fi
        fi
    done
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null
    rm -f "$tmp"
    ui_print "! 超时：未检测到音量${key_cn}"
    return 1
}

if [ "$APATCH" != "true" ] && ! command -v apd >/dev/null 2>&1 && [ ! -x /data/adb/ap/bin/apd ]; then
  abort "! NullMountMetaModule 是 APatch 元模块，请使用 APatch 安装"
fi

# APatch 11282 是首个包含 KPM 安装管理并内置 KernelPatch 0.13.9 的版本。
# KernelPatch 0.13.6 才开始自动加载 /data/adb/ap/kpm；两个版本都要检查，
# 防止 APatch 与内核 KernelPatch 混搭。
MIN_APATCH_VER_CODE=11282
case "${APATCH_VER_CODE:-}" in
  ''|*[!0-9]*)
    abort "! 无法确定 APatch 版本号（APATCH_VER_CODE=${APATCH_VER_CODE:-未设置}）"
    ;;
esac
if [ "$APATCH_VER_CODE" -lt "$MIN_APATCH_VER_CODE" ]; then
  ui_print "! 需要 APatch $MIN_APATCH_VER_CODE+ 才能安装 KPM。"
  ui_print "! 当前版本：${APATCH_VER:-未知}（$APATCH_VER_CODE）"
  abort "! APatch 版本过低"
fi

# KernelPatch 0.13.6（hex d06）首次自动加载 /data/adb/ap/kpm。
# 安装器实测不导出 KERNELPATCH_VERSION，优先用环境变量，回退到 APatch
# 启动日志中的 "KP KernelPatch Version: xxx"。
MIN_KP_HEX=0d06
kp_hex=${KERNELPATCH_VERSION:-}
kp_hex=${kp_hex#0x}
if [ -z "$kp_hex" ]; then
  kp_line=$(grep -h 'KP KernelPatch Version:' /data/adb/ap/log/dmesg.log 2>/dev/null | tail -n 1)
  [ -n "$kp_line" ] || kp_line=$(grep -h 'KP KernelPatch Version:' /data/adb/ap/log/dmesg.log.old.log 2>/dev/null | tail -n 1)
  kp_hex=${kp_line##*:}
  kp_hex=$(printf '%s' "$kp_hex" | tr -d '[:space:]')
fi
case "$kp_hex" in
  ''|*[!0-9a-fA-F]*)
    abort "! 无法确定 KernelPatch 版本（需要 0.13.6+）"
    ;;
esac
if [ "$((0x$kp_hex))" -lt "$((0x$MIN_KP_HEX))" ]; then
  ui_print "! 需要 KernelPatch 0.13.6（d06）+ 才能自动加载 AP KPM。"
  ui_print "! 当前版本：$kp_hex"
  abort "! KernelPatch 版本过低"
fi

if [ -d /data/adb/modules/nomount ]; then
  ui_print "! 仍检测到 NoMount。"
  ui_print "! APatch 只允许一个元模块。"
  ui_print "! 请先卸载 NoMount，重启后再安装 NullMountMetaModule。"
  abort "! 元模块冲突"
fi

[ -f "$MODPATH/bin/nm" ] || abort "! 安装包缺少 bin/nm"
[ -f "$MODPATH/kpm/NullMount_0.1.kpm" ] || abort "! 安装包缺少 KPM 文件"

step=1
for item in "UP:+" "DOWN:-" "UP:+"; do
  want=${item%%:*}
  key_cn=${item#*:}
  if ! wait_volume_key "$want" "$step" "$key_cn"; then
    abort "! 安装已取消"
  fi
  step=$((step + 1))
done

set_perm "$MODPATH/bin/nm" 0 0 0755
set_perm "$MODPATH/common.sh" 0 0 0755
set_perm "$MODPATH/post-fs-data.sh" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/boot-completed.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
set_perm "$MODPATH/kpm/NullMount_0.1.kpm" 0 0 0644

# KernelPatch 在 post-fs-data 前扫描 /data/adb/ap/kpm/<id>/<id>.kpm。
KPM_DIR="/data/adb/ap/kpm/NullMount"
mkdir -p "$KPM_DIR"
cp -f "$MODPATH/kpm/NullMount_0.1.kpm" "$KPM_DIR/NullMount.kpm"
set_perm "$KPM_DIR/NullMount.kpm" 0 0 0644
rm -rf "$MODPATH/kpm"

NM_DATA="/data/adb/modules_config/NullMountMetaModule"
mkdir -p "$NM_DATA"
rm -f "$NM_DATA/.booting"

# 新版本不提供全局 nm 入口；清理旧版符号链接。
rm -f /data/adb/ap/bin/nm

ui_print "- 安装完成，请重启以加载 KPM。"
