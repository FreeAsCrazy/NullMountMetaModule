#!/system/bin/sh

# Remove runtime state, KPM copy and legacy CLI symlinks.
rm -rf /data/adb/modules_config/NullMountMetaModule /data/adb/ap/kpm/NullMount || true
rm -f /data/adb/ap/bin/nm /data/adb/ksu/bin/nm || true
