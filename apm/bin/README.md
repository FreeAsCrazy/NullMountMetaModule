# nm（NullMount CLI）

`apm/bin/nm.sh` 是 NullMount 的用户态命令入口，用 shell 实现 NoMount 的
命令面。打包时改名为 `bin/nm`；安装后通过
`/data/adb/modules/NullMountMetaModule/bin/nm` 调用，不创建全局符号链接。

它与内核的唯一通道是 `/proc/NullMount`：写入命令行，读回输出，检查
`error:`。模块脚本和 WebUI 也使用同一个入口。

## 路径

```text
源文件        apm/bin/nm.sh
ZIP 内        bin/nm
模块内        /data/adb/modules/NullMountMetaModule/bin/nm
全局命令      无（使用完整路径，或自行设置别名）
数据/缓存     /data/adb/modules_config/NullMountMetaModule/modules/<id>.paths|.count
```

脚本用 `readlink -f "$0"` 兼容显式符号链接，再按模块目录推导模块 id；因此
不能把 `nm.sh` 单独复制到其他目录运行。

## 命令

```sh
NM=/data/adb/modules/NullMountMetaModule/bin/nm

$NM version
$NM rule add <vpath> <rpath>
$NM rule add --whiteout <vpath>
$NM rule add --opaque <vdir> <rdir>
$NM rule add --uid 10330 <vpath> <rpath>
$NM rule add --uid-range 1000-2000 <vpath> <rpath>
$NM rule list [--json]
$NM rule del <vpath>          # 删除该路径所有 UID 作用域
$NM rule clear

$NM uid add <uid>...
$NM uid del <uid>...
$NM uid list
$NM uid clear
$NM uid block_isolated on|off

$NM module load <mod_path> [--targets="system vendor ..."]
$NM module unload <mod_path>
$NM module list [--json] [--only=<a,b>]

$NM clear all|rules|uid
```

`rule add` 的 backing 必须存在；`--opaque` 的 backing 必须是目录。

别名：`add/a`、`w/whiteout`、`del/d`、`list/l`（`list uid`）、
`block/b`、`unblock/u`、`version/v/-v`。

UID 语义：不带选项 = `(0,0)` = 所有 UID；`--uid N` 仅 N；`--uid 0` 也等于
所有 UID；`--uid-range all` 为 `(0,0xffffffff)`。

## 模块遍历

`module load` 扫描模块的 `system` 及分区目录，映射到虚拟路径，并生成
`rule add`/`--whiteout`/`--opaque`。主要规则：

- `system/<partition>` → `/<partition>`
- `.remove` → 整目录 whiteout
- `.replace` 或 `trusted.overlay.opaque=y` → 有内容则 opaque，空则 whiteout
- 普通文件 → 文件规则；字符设备 → whiteout
- 虚拟目录不存在 → 整目录重定向，避免逐文件添加时父目录缺失

`module load` 把生成的虚拟路径写入缓存；`module unload` 优先按缓存删除，
保证 load 后状态变化时仍能正确恢复。`fileCount` 来自 `<id>.count` 缓存。

WebUI 依赖 stderr 中的 `nm_load_status=0/1` 和 `nm_unload_status=0/1`，
不要删除。

## 环境变量

```sh
NM_PROC=/proc/NullMount
NM_MODULES_DIR=/data/adb/modules
NM_DATA=/data/adb/modules_config/NullMountMetaModule
```

测试时可用于隔离临时目录。

## 更多

- 遍历算法、缓存格式、锁和传输细节：
  [`../../AGENT.md`](../../AGENT.md) 第 5 节
- KPM 内核实现与 `/proc` 协议：
  [`../kpm/AGENT.md`](../kpm/AGENT.md)
- 回归测试：[`../../tests/README.md`](../../tests/README.md)
