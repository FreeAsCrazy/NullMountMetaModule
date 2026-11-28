#!/system/bin/sh
# 构建 NullMountMetaModule 的 APatch 元模块 ZIP。
#
# 源目录：apm/（对标 nomount/module/，本身就是成品布局）
# 产物：  <repo>/NullMountMetaModule_0.1-apm.zip
#
# 打包规则：
#   * apm/*.sh / module.prop 原样放入 ZIP 根
#   * apm/bin/nm.sh          -> bin/nm
#   * apm/kpm/NullMount_0.1.kpm -> kpm/NullMount_0.1.kpm
#   * apm/webroot/**         -> webroot/**
#   * apm/kpm 下的其余源码/文档一律排除
set -eu
cd "$(dirname "$0")"
root=$(pwd)
src="$root/apm"
out="$root/NullMountMetaModule_0.1-apm.zip"
stage="$root/.apm-build"

rm -rf "$stage"
rm -f "$out"
mkdir -p "$stage/bin" "$stage/kpm"

need() {
    [ -e "$1" ] || { echo "missing: $1" >&2; exit 1; }
}

check_kpm() {
    [ -f "$src/kpm/NullMount_0.1.kpm" ] || {
        echo "missing apm/kpm/NullMount_0.1.kpm" >&2
        echo "run ./apm/kpm/termux-build-kpm.sh first" >&2
        exit 1
    }
}

need "$src/module.prop"
need "$src/bin/nm.sh"
need "$src/webroot/index.html"
need "$src/webroot/index.js"
need "$src/webroot/styles.css"
check_kpm
command -v zip >/dev/null 2>&1 || { echo "zip not found" >&2; exit 1; }

# 根目录脚本 + module.prop
for f in "$src"/*.sh; do
    [ -f "$f" ] || continue
    cp "$f" "$stage/"
done
cp "$src/module.prop" "$stage/"

# bin/nm.sh -> bin/nm
cp "$src/bin/nm.sh" "$stage/bin/nm"

# KPM 只带产物
cp "$src/kpm/NullMount_0.1.kpm" "$stage/kpm/"

# WebUI
cp -a "$src/webroot" "$stage/webroot"

# 权限
chmod 0755 "$stage"/*.sh "$stage/bin/nm"
find "$stage/webroot" -type d -exec chmod 0755 {} +
find "$stage/webroot" -type f -exec chmod 0644 {} +

# 禁止源码进入 ZIP
for bad in NullMount.c termux-build-kpm.sh README.md AGENT.md; do
    [ ! -e "$stage/kpm/$bad" ] || { echo "internal error: kpm/$bad staged" >&2; exit 1; }
done

cd "$stage"
zip -r -9 -X "$out" . >/dev/null
cd "$root"
rm -rf "$stage"

[ -f "$out" ] || { echo "build failed" >&2; exit 1; }

# 校验 APatch 安装器要求的根布局
unzip -l "$out" | grep -q ' module.prop$' || { echo "module.prop not at zip root" >&2; exit 1; }
unzip -l "$out" | grep -q ' bin/nm$' || { echo "bin/nm missing from zip" >&2; exit 1; }
unzip -l "$out" | grep -q ' kpm/NullMount_0.1.kpm$' || { echo "kpm missing from zip" >&2; exit 1; }
unzip -l "$out" | grep -q ' webroot/index.html$' || { echo "webroot/index.html missing from zip" >&2; exit 1; }
unzip -l "$out" | grep -q ' kpm/NullMount.c$' && { echo "kpm source leaked into zip" >&2; exit 1; }
unzip -l "$out" | grep -q ' kpm/termux-build-kpm.sh$' && { echo "kpm build script leaked into zip" >&2; exit 1; }
unzip -l "$out" | grep -q ' kpm/AGENT.md$' && { echo "kpm AGENT.md leaked into zip" >&2; exit 1; }
unzip -l "$out" | grep -q ' kpm/README.md$' && { echo "kpm README.md leaked into zip" >&2; exit 1; }

size=$(wc -c < "$out" | tr -d ' ')
sha=$(sha256sum "$out" | awk '{print $1}')
echo "built: $out"
echo "size: $size"
echo "sha256: $sha"
