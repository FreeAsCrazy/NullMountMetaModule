#!/system/bin/sh
# NullMount userspace CLI.
#
# 对标 nomount/userspace/src/nm.c + nm.h，用 shell 实现同一套命令面。
# 与内核的唯一通道是 /proc/NullMount：写入命令行，读回输出，检查 error:。

PROC=${NM_PROC:-/proc/NullMount}
MODULES=${NM_MODULES_DIR:-/data/adb/modules}
SELF=$(readlink -f "$0" 2>/dev/null) || SELF=$0
SELF_DIR=${SELF%/*}
[ "$SELF_DIR" = "$SELF" ] && SELF_DIR=.
MODID=$(basename "$(cd "$SELF_DIR/.." && pwd)")
DATA=${NM_DATA:-/data/adb/modules_config/$MODID}
CACHE=$DATA/modules

BATCH=""
BATCH_LEN=0

die() { printf '%s\n' "$*" >&2; exit 1; }

usage() {
    cat <<'EOF'
NullMount CLI (nm) - Usage Guide:

Rule Commands:
  nm rule add <virtual_path> <real_path>  Add a path redirection
  nm rule add --whiteout <virtual_path>   Hide/whiteout a path
  nm rule add --opaque <virtual_dir> <real_dir>
                                          Add an opaque dir redirect
  nm rule add [--uid <u> | --uid-range <a>-<b> | --uid-range all]
              [--uid-excluded <c>-<d>] <vpath> <rpath>
                                          Scope the rule to a UID set
  nm rule del <virtual_path>              Delete the path (all UID scopes)
  nm rule del [UID options] <vpath>       Delete only the matching UID scope
  nm rule list [--json]                   List all active rules
  nm rule clear                           Clear all rules

Module Commands:
  nm module load <mod_path> [--targets="system vendor ..."]
  nm module unload <mod_path> [same --targets]
  nm module list [--json] [--only=<a,b,...>]

UID Commands (Exceptions):
  nm uid add <uid>                        Add app UID to exception list
  nm uid del <uid>                        Remove app UID from exceptions
  nm uid list                             List all UID exceptions
  nm uid clear                            Clear all UID exceptions
  nm uid block_isolated [on/1 | off/0]    Toggle isolated process blocking

General Commands:
  nm clear all                            Clear all rules and UIDs
  nm version, v, -v                       Show driver version
EOF
}

# ---------------------------------------------------------------- transport

proc_io() {
    if [ ! -e "$PROC" ]; then
        printf '%s\n' "nm: $PROC not found (KPM not loaded)" >&2
        return 1
    fi
    printf '%s\n' "$1" > "$PROC" || return 1
    out=$(cat "$PROC") || return 1
    case "$out" in
        *"error:"*) printf '%s\n' "$out" >&2; return 1 ;;
    esac
    [ -n "$out" ] && printf '%s\n' "$out"
    return 0
}

batch_add() {
    local line=$1 len
    len=${#line}
    if [ $((BATCH_LEN + len + 1)) -gt 60000 ]; then
        batch_flush || return 1
    fi
    BATCH="$BATCH$line
"
    BATCH_LEN=$((BATCH_LEN + len + 1))
    return 0
}

batch_flush() {
    [ -n "$BATCH" ] || return 0
    if [ ! -e "$PROC" ]; then
        printf '%s\n' "nm: $PROC not found (KPM not loaded)" >&2
        return 1
    fi
    printf '%s' "$BATCH" > "$PROC" || return 1
    out=$(cat "$PROC") || return 1
    BATCH=""
    BATCH_LEN=0
    case "$out" in
        *"error:"*) printf '%s\n' "$out" >&2; return 1 ;;
    esac
    return 0
}

# ---------------------------------------------------------------- helpers

sq() {
    printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"
}

has_partition() {
    for part in system system_ext vendor odm product apex oem optics prism mi_ext \
                my_bigball my_carrier my_company my_engineering my_heytap my_manifest \
                my_preload my_product my_region my_reserve my_stock; do
        [ -d "$1/$part" ] && return 0
    done
    return 1
}

xattr_opaque() {
    # trusted.overlay.opaque=y
    local bb val
    bb=/data/adb/ap/bin/busybox
    [ -x "$bb" ] || bb=""
    if [ -n "$bb" ]; then
        val=$("$bb" getfattr -n trusted.overlay.opaque --only-values "$1" 2>/dev/null)
    elif command -v getfattr >/dev/null 2>&1; then
        val=$(getfattr -n trusted.overlay.opaque --only-values "$1" 2>/dev/null)
    else
        return 1
    fi
    [ "$val" = "y" ]
}

dir_has_content() {
    for ent in "$1"/* "$1"/.[!.]*; do
        [ -e "$ent" ] || [ -L "$ent" ] || continue
        name=${ent##*/}
        case "$name" in
            .replace|.remove) continue ;;
        esac
        return 0
    done
    return 1
}

# ---------------------------------------------------------------- module walk

WALK_COUNT=0
WALK_UNLOAD=0
WALK_PATHS=""

is_partition() {
    case "$1" in
        system_ext|vendor|odm|product|apex|oem|optics|prism|mi_ext)
            return 0 ;;
        my_bigball|my_carrier|my_company|my_engineering|my_heytap)
            return 0 ;;
        my_manifest|my_preload|my_product|my_region|my_reserve|my_stock)
            return 0 ;;
    esac
    return 1
}

walk_emit() {
    if [ "$WALK_UNLOAD" = 1 ]; then
        batch_add "rule del $(sq "$1")" || return 1
    else
        batch_add "$2" || return 1
        printf '%s\n' "$1" >> "$WALK_PATHS" || return 1
    fi
    WALK_COUNT=$((WALK_COUNT + 1))
    return 0
}

walk_dir() {
    local actual_dir=$1
    local system_dir=$2
    local ent name system_path target opaque

    if [ -e "$actual_dir/.remove" ]; then
        walk_emit "$system_dir" "rule add --whiteout $(sq "$system_dir")"
        return $?
    fi

    opaque=0
    [ -e "$actual_dir/.replace" ] && opaque=1
    if [ "$opaque" = 0 ] && xattr_opaque "$actual_dir"; then
        opaque=1
    fi
    if [ "$opaque" = 1 ]; then
        if dir_has_content "$actual_dir"; then
            walk_emit "$system_dir" "rule add --opaque $(sq "$system_dir") $(sq "$actual_dir")" || return 1
        else
            walk_emit "$system_dir" "rule add --whiteout $(sq "$system_dir")" || return 1
        fi
    fi

    for ent in "$actual_dir"/* "$actual_dir"/.[!.]*; do
        [ -e "$ent" ] || [ -L "$ent" ] || continue
        name=${ent##*/}
        case "$name" in
            .replace|.remove) continue ;;
        esac

        system_path=$system_dir/$name
        if [ "$system_dir" = "/system" ] && is_partition "$name"; then
            system_path=/$name
        fi

        if [ -L "$ent" ]; then
            target=$(readlink -f "$ent" 2>/dev/null)
            if [ -n "$target" ] && [ -d "$target" ]; then
                walk_dir "$ent" "$system_path" || return 1
            else
                walk_emit "$system_path" "rule add $(sq "$system_path") $(sq "$ent")" || return 1
            fi
        elif [ -d "$ent" ]; then
            if [ -e "$system_path" ]; then
                walk_dir "$ent" "$system_path" || return 1
            else
                # 虚拟目录原本不存在：整目录重定向，避免逐文件添加时父目录缺失。
                walk_emit "$system_path" "rule add $(sq "$system_path") $(sq "$ent")" || return 1
            fi
        elif [ -f "$ent" ]; then
            walk_emit "$system_path" "rule add $(sq "$system_path") $(sq "$ent")" || return 1
        elif [ -c "$ent" ]; then
            walk_emit "$system_path" "rule add --whiteout $(sq "$system_path")" || return 1
        fi
    done
    return 0
}

module_targets() {
    printf '%s' "system system_ext vendor odm product apex oem optics prism mi_ext my_bigball my_carrier my_company my_engineering my_heytap my_manifest my_preload my_product my_region my_reserve my_stock"
}

module_walk() {
    local mod_path=$1 targets=$2 part
    WALK_COUNT=0
    for part in $targets; do
        [ -d "$mod_path/$part" ] || continue
        walk_dir "$mod_path/$part" "/$part" || return 1
    done
    return 0
}

module_load() {
    local mod_path=$1 targets=$2 mod_id
    [ -d "$mod_path" ] || { printf 'nm_load_status=1\n' >&2; die "nm: module not found: $mod_path"; }
    mod_path=$(cd "$mod_path" && pwd)
    mod_id=${mod_path##*/}

    mkdir -p "$CACHE" 2>/dev/null
    WALK_PATHS="$CACHE/$mod_id.paths.tmp"
    : > "$WALK_PATHS"

    WALK_UNLOAD=0
    if ! module_walk "$mod_path" "$targets" || ! batch_flush; then
        rm -f "$WALK_PATHS"
        printf 'nm_load_status=1\n' >&2
        return 1
    fi

    mv -f "$WALK_PATHS" "$CACHE/$mod_id.paths" 2>/dev/null
    printf '%s\n' "$WALK_COUNT" > "$CACHE/$mod_id.count" 2>/dev/null

    printf 'nm_load_status=0\n' >&2
    return 0
}

module_unload() {
    local mod_path=$1 targets=$2 mod_id line
    [ -d "$mod_path" ] || { printf 'nm_unload_status=1\n' >&2; die "nm: module not found: $mod_path"; }
    mod_path=$(cd "$mod_path" && pwd)
    mod_id=${mod_path##*/}

    if [ -f "$CACHE/$mod_id.paths" ]; then
        while IFS= read -r line; do
            [ -n "$line" ] || continue
            batch_add "rule del $(sq "$line")" || { printf 'nm_unload_status=1\n' >&2; return 1; }
        done < "$CACHE/$mod_id.paths"
        if ! batch_flush; then
            printf 'nm_unload_status=1\n' >&2
            return 1
        fi
    else
        WALK_UNLOAD=1
        if ! module_walk "$mod_path" "$targets" || ! batch_flush; then
            printf 'nm_unload_status=1\n' >&2
            return 1
        fi
    fi

    rm -f "$CACHE/$mod_id.paths" "$CACHE/$mod_id.count" 2>/dev/null
    printf 'nm_unload_status=0\n' >&2
    return 0
}

json_escape() {
    printf '%s' "$1" | sed -e 's/\\/\\\\/g' -e 's/"/\\"/g'
}

module_list() {
    want_json=$1
    only=$2

    json=""
    plain=""
    for dir in "$MODULES"/*; do
        [ -d "$dir" ] || continue
        id=${dir##*/}
        [ "$id" = "$MODID" ] && continue
        case "$id" in .*) continue ;; esac
        if [ -n "$only" ]; then
            hit=0
            oldifs=$IFS; IFS=,
            for o in $only; do [ "$o" = "$id" ] && hit=1; done
            IFS=$oldifs
            [ "$hit" = 1 ] || continue
        fi
        name=$(sed -n 's/^name=//p' "$dir/module.prop" 2>/dev/null | head -n1)
        [ -n "$name" ] || name=$id
        disable=false
        skip=false
        [ -e "$dir/disable" ] && disable=true
        [ -e "$dir/skip_mount" ] && skip=true
        has=false
        has_partition "$dir" && has=true
        count=0
        [ -f "$CACHE/$id.count" ] && count=$(cat "$CACHE/$id.count" 2>/dev/null)
        [ -n "$count" ] || count=0

        if [ "$want_json" = 1 ]; then
            [ -n "$json" ] && json="$json,"
            json="$json
    {\"modId\":\"$(json_escape "$id")\",\"realName\":\"$(json_escape "$name")\",\"disable\":$disable,\"skipMount\":$skip,\"hasInjectable\":$has,\"fileCount\":$count}"
        else
            plain="$plain$id	$name	disable=$disable	skip=$skip	injectable=$has	fileCount=$count
"
        fi
    done

    if [ "$want_json" = 1 ]; then
        printf '{\n  "mods": [%s\n  ]\n}\n' "$json"
    else
        printf '%s' "$plain"
    fi
}

# ---------------------------------------------------------------- commands

cmd_rule() {
    sub=$1; shift
    case "$sub" in
        add|del)
            cmd="rule $sub"
            while [ $# -gt 0 ]; do
                a=$1; shift
                case "$a" in
                    --whiteout|--opaque)
                        cmd="$cmd $a" ;;
                    --uid|--uid-range|--uid-excluded)
                        [ $# -ge 1 ] || die "nm: $a requires a value"
                        cmd="$cmd $a $1"; shift ;;
                    -*) die "nm: unknown option $a" ;;
                    /*)
                        cmd="$cmd $(sq "$a")" ;;
                    *)
                        die "nm: unexpected argument $a" ;;
                esac
            done
            proc_io "$cmd" >/dev/null
            ;;
        list)
            case "${1:-}" in
                --json|json) proc_io "rule list --json" ;;
                "") proc_io "rule list" ;;
                *) die "nm: unknown rule list option $1" ;;
            esac
            ;;
        clear)
            proc_io "rule clear" >/dev/null
            ;;
        *)
            die "nm: unknown rule command: $sub"
            ;;
    esac
}

cmd_uid() {
    sub=$1; shift
    case "$sub" in
        add|del)
            [ $# -ge 1 ] || die "nm: uid required"
            proc_io "uid $sub $*" >/dev/null
            ;;
        list)
            proc_io "uid list"
            ;;
        clear)
            proc_io "uid clear" >/dev/null
            ;;
        block_isolated)
            if [ $# -eq 0 ]; then
                proc_io "uid block_isolated"
            else
                case "$1" in
                    on|1|off|0) proc_io "uid block_isolated $1" >/dev/null ;;
                    *) die "nm: invalid block_isolated value: $1" ;;
                esac
            fi
            ;;
        *)
            die "nm: unknown uid command: $sub"
            ;;
    esac
}

cmd_module() {
    sub=$1; shift
    targets=$(module_targets)
    only=""
    json=0
    path=""
    for a in "$@"; do
        case "$a" in
            --targets=*) targets=${a#--targets=} ;;
            --only=*) only=${a#--only=} ;;
            --json) json=1 ;;
            -*) die "nm: unknown option $a" ;;
            *) path=$a ;;
        esac
    done

    case "$sub" in
        load) module_load "$path" "$targets" ;;
        unload) module_unload "$path" "$targets" ;;
        list) module_list "$json" "$only" ;;
        *) die "nm: unknown module command: $sub" ;;
    esac
}

try_lock() {
    if command -v flock >/dev/null 2>&1; then
        exec flock -n 0
    elif [ -x /data/adb/ap/bin/busybox ]; then
        exec /data/adb/ap/bin/busybox flock -n 0
    elif [ -x /system/bin/flock ]; then
        exec /system/bin/flock -n 0
    fi
    # 没有 flock 时退化为无锁
    exit 0
}

# ---------------------------------------------------------------- dispatch

case "${1:-}" in
    --try-lock) try_lock ;;
    version|v|-v) proc_io "version" ;;
    rule) shift; [ $# -ge 1 ] || { usage; exit 1; }; cmd_rule "$@" ;;
    uid) shift; [ $# -ge 1 ] || { usage; exit 1; }; cmd_uid "$@" ;;
    module) shift; [ $# -ge 1 ] || { usage; exit 1; }; cmd_module "$@" ;;
    clear)
        shift
        case "${1:-}" in
            all|"") proc_io "clear all" >/dev/null ;;
            rules|rule) proc_io "clear rules" >/dev/null ;;
            uid) proc_io "clear uid" >/dev/null ;;
            *) usage; exit 1 ;;
        esac
        ;;
    # 兼容别名
    add|a) shift; cmd_rule add "$@" ;;
    w|whiteout) shift; cmd_rule add --whiteout "$@" ;;
    del|d) shift; cmd_rule del "$@" ;;
    list|l)
        shift
        case "${1:-}" in
            uid) shift; cmd_uid list "$@" ;;
            *) cmd_rule list "$@" ;;
        esac
        ;;
    block|b) shift; cmd_uid add "$@" ;;
    unblock|u) shift; cmd_uid del "$@" ;;
    "") usage; exit 1 ;;
    *) usage; exit 1 ;;
esac
