# NullMount Agent 手册（从零构建）

> 读者是 AI Agent。目标：不依赖旧会话记忆，只读本文和仓库源码，就能重建
> KPM、打包 APatch 元模块、安装、验证和排障。人类用户请看
> [README.md](README.md)。

## 文档地图

| 文档 | 内容 |
|---|---|
| [README.md](README.md) | 人类快速上手 |
| 本文 | 总装顺序、打包、shell CLI、模块脚本、WebUI、排障 |
| [apm/bin/README.md](apm/bin/README.md) | `nm` 命令、模块遍历与缓存 |
| [apm/kpm/README.md](apm/kpm/README.md) | KPM 构建与命令速查 |
| [apm/kpm/AGENT.md](apm/kpm/AGENT.md) | KPM 内核实现、offset、生命周期、限制、风险 |
| [tests/README.md](tests/README.md) | 回归测试覆盖与环境变量 |
| [tests/supercall/README.md](tests/supercall/README.md) | 开发期 KPM 加载工具 |
| [tests/supercall/AGENT.md](tests/supercall/AGENT.md) | supercall 认证、ABI、排障 |

---

## 0. 最终形态与硬性不变量

NullMount 同时是三样东西：

1. 一个 **APatch 元模块**（`metamodule=true`），接管所有模块的挂载/注入。
2. 一个 **KernelPatch KPM**（`NullMount_0.1.kpm`），在 VFS 层做路径重定向。
3. 一个 **shell CLI**（安装后为 `bin/nm`），命令面完全对齐 NoMount。

以下名字、路径和语义是硬约束，改动时必须同步所有位置：

| 项目 | 值 |
|---|---|
| 模块 id / 目录名 | `NullMountMetaModule` |
| `module.prop` | `id=NullMountMetaModule`、`version=0.1`、`metamodule=true` |
| KPM 目录 | `/data/adb/ap/kpm/NullMount/` |
| KPM 文件名 | `NullMount.kpm`（必须与目录同名） |
| KPM 内部名/版本 | `KPM_NAME("NullMount")` / `KPM_VERSION("0.1")` |
| 控制节点 | `/proc/NullMount`（0600，仅 root） |
| 模块安装目录 | `/data/adb/modules/NullMountMetaModule` |
| 运行数据目录 | `/data/adb/modules_config/NullMountMetaModule` |
| CLI 入口 | 模块内 `/data/adb/modules/NullMountMetaModule/bin/nm`（不创建全局链接） |
| 版本输出 | `1 0.1`（协议号 + KPM 版本） |
| ZIP 产物 | `NullMountMetaModule_0.1-apm.zip` |

其他不变量：

- APatch 单机只允许一个元模块，安装前必须卸载 NoMount 并重启。
- 命令面跟随 NoMount：不加 `--merge`、`--hide`、`--replace`、`status`，
  不引入 keyring。
- `/proc/NullMount` 的 write 成功不代表命令成功；必须回读并检查 `error:`。
- ZIP 根目录必须有 `module.prop`；不得包含 `apm/kpm/` 下的源码。
- `apm/bin/nm.sh` 在 ZIP 中必须叫 `bin/nm`，权限 0755。
- KPM 由 KernelPatch 在 `post-fs-data`/`before` 自动加载，模块脚本不再 insmod。

---

## 1. 仓库布局与职责

```text
Dirty/
├── NullMountMetaModule/           ← 本仓库
│   ├── README.md                  ← 人类短文档
│   ├── AGENT.md                   ← 本文
│   ├── termux-build-apm.sh        ← 生成 APatch 元模块 ZIP
│   ├── apm/                       ← 模块成品目录（源布局 = ZIP 布局）
│   │   ├── module.prop
│   │   ├── customize.sh           ← 元模块自身安装
│   │   ├── common.sh              ← 公共变量/函数
│   │   ├── metainstall.sh         ← 其他模块安装钩子
│   │   ├── metamount.sh           ← 启动时注入其他模块
│   │   ├── post-fs-data.sh
│   │   ├── service.sh
│   │   ├── boot-completed.sh
│   │   ├── uninstall.sh
│   │   ├── bin/
│   │   │   ├── nm.sh              ← 打包时改名 bin/nm
│   │   │   └── README.md
│   │   ├── kpm/
│   │   │   ├── NullMount.c        ← KPM 全部源码（单文件）
│   │   │   ├── termux-build-kpm.sh
│   │   │   ├── README.md
│   │   │   └── AGENT.md           ← KPM 深度细节
│   │   └── webroot/               ← NoMount WebUI
│   └── tests/
│       ├── nm_regress.py
│       ├── README.md
│       └── supercall/
│           ├── supercall          ← 开发期 KPM load/unload
│           ├── helper.c
│           ├── termux-build.sh
│           ├── README.md
│           └── AGENT.md
├── nomount/                       ← 只读参考：module/、userspace/src/nm.{c,h}
├── KernelPatch/                   ← KPM 头文件与自动加载实现
└── APatch/                        ← 元模块识别/安装/启动事件
```

参考入口：

- 模块脚本/WebUI 原型：`nomount/module/`
- NoMount CLI 行为：`nomount/userspace/src/nm.c`、`nm.h`
- KPM 自动加载：`KernelPatch/kernel/patch/android/userd.c`
  （`load_ap_kpm_modules`），触发点
  `KernelPatch/kernel/patch/common/user_event.c`
- 元模块识别与启动：`APatch/apd/src/metamodule.rs`、`event.rs`

---

## 2. 环境与工具链

必需：

```sh
pkg install clang binutils zip python3
# aarch64-linux-android-gcc、aarch64-linux-android-readelf、
# llvm-objcopy 必须在 PATH 中
```

还需要：

- root（写 `/proc`、`/data/adb`，运行 `su`）
- 同级 KernelPatch 源码（默认 `../../../KernelPatch`，即
  `Dirty/KernelPatch`）
- 开发期加载工具 `tests/supercall/supercall`（源码与说明见
  `tests/supercall/AGENT.md`）
- 目标内核：Linux 4.19 arm64（当前实测
  `4.19.325-cip135-st19-aptusitu-perf-...`，源码
  `FreeAsCrazy/fork_AstideLabs_android_kernel_xiaomi_sm8250`
  `android17-aptusitu` / `4ae1f1e4c89c...`）

注意：设备 `uname` 可能被 KernelSpoof 伪装，不要用 `uname` 选源码；以
`boot.img` 和 `/proc/config.gz` 为准。

---

## 3. 从零构建（严格顺序）

### 3.1 构建 KPM

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule
./apm/kpm/termux-build-kpm.sh
# 产物：apm/kpm/NullMount_0.1.kpm
```

脚本行为：

- 进入 `apm/kpm/` 构建，默认 `KP_DIR=$PWD/../../../KernelPatch`。
- 从 `KPM_VERSION("...")` 读取版本号。
- 编译参数、`.eh_frame` 清理、重定位检查和 offset 探测见
  [`apm/kpm/AGENT.md`](apm/kpm/AGENT.md) 的“从零构建流程”。

可选构建：

```sh
PROBE=1   ./apm/kpm/termux-build-kpm.sh   # 只探测符号/offset，不启用重定向
GUARDED=1 ./apm/kpm/termux-build-kpm.sh   # 只允许本目录路径（定点测试）
```

### 3.2 KPM 冒烟

```sh
SUPERCALL=$PWD/tests/supercall/supercall
su -c "$SUPERCALL load $PWD/apm/kpm/NullMount_0.1.kpm"
su -c 'printf "version\n" > /proc/NullMount; cat /proc/NullMount'
# 期望：1 0.1

su -c "$SUPERCALL unload NullMount"
```

SuperCall 的构建、认证和参数见
[`tests/supercall/AGENT.md`](tests/supercall/AGENT.md)。

### 3.3 打包元模块

```sh
./termux-build-apm.sh
# 产物：NullMountMetaModule_0.1-apm.zip
```

打包白名单：

```text
module.prop
apm/*.sh                    -> ZIP 根
apm/bin/nm.sh               -> bin/nm
apm/kpm/NullMount_0.1.kpm   -> kpm/NullMount_0.1.kpm
apm/webroot/**              -> webroot/**
```

明确排除：`apm/kpm/*.c`、`*.md`、`termux-build-kpm.sh`。
脚本会在 staging 和最终 ZIP 两次校验：

- 根存在 `module.prop`
- 存在 `bin/nm`
- 存在 `kpm/NullMount_0.1.kpm`
- 存在 `webroot/index.html`
- 不存在 `kpm/NullMount.c`、`kpm/termux-build-kpm.sh`、
  `kpm/README.md`、`kpm/AGENT.md`

### 3.4 安装与重启

1. 确认 APatch 版本 >= **11282**，且 KernelPatch >= **0.13.6**（hex
   `d06`）。APatch 11282 是首个包含 KPM 安装管理并内置 KernelPatch
   0.13.9 的版本；KernelPatch 从 0.13.6 开始自动加载
   `/data/adb/ap/kpm`。安装器不导出 `KERNELPATCH_VERSION`，`customize.sh`
   会从 `/data/adb/ap/log/dmesg.log` 的 `KP KernelPatch Version:` 读取。
2. 卸载 NoMount，重启。
3. APatch 管理器 → 安装 `NullMountMetaModule_0.1-apm.zip`；按提示在 10 秒内依次
   按音量+、音量-、音量+，任一超时会取消安装。
4. 重启（让 KernelPatch 加载 KPM）。
5. 检查：

```sh
ls -l /data/adb/modules/NullMountMetaModule/bin/nm
ls -ld /data/adb/modules_config/NullMountMetaModule
ls -l /data/adb/ap/kpm/NullMount/NullMount.kpm
su -c 'test ! -e /data/adb/ap/bin/nm && echo "global nm absent"'
su -c 'cat /proc/NullMount'          # 存在
su -c '/data/adb/modules/NullMountMetaModule/bin/nm version'           # 1 0.1
su -c '/data/adb/modules/NullMountMetaModule/bin/nm module list --json' # 合法 JSON
```

下文 `nm` 均指 `/data/adb/modules/NullMountMetaModule/bin/nm`。

### 3.5 安装后验收

- WebUI 打开后 Home 显示 KPM 状态 `active`、模式 `KPM`。
- `nm module list --json` 列出带分区目录的模块，fileCount > 0。
- 抽查一个模块路径：`cat /system/etc/<module-file>` 读到模块内容。
- `nm rule list` 有对应规则。
- 热卸载该模块后路径恢复。

---

## 4. KPM 契约（详细实现见 `apm/kpm/AGENT.md`）

本节只保留模块脚本、CLI 和 WebUI 依赖的契约。KPM 的源码结构、符号解析、
offset 探测、合成 inode/dentry、12 个 mutation hook、s_op 代理、
并发/卸载时序、容量和已知风险，全部以
[`apm/kpm/AGENT.md`](apm/kpm/AGENT.md) 为准；构建命令和命令示例见
[`apm/kpm/README.md`](apm/kpm/README.md)。

初始化末尾会应用 `nm_presets[]`：当前对 UID >= 10000 的普通应用隐藏
`/proc/<NM_NAME>` 和 `/proc/KernelSpoof`（伪装内核 KPM 的控制接口），
UID < 10000 的系统服务和 root 保留可见/控制入口；后续条目在
`apm/kpm/NullMount.c` 的数组中追加。

### 4.1 控制协议

- 节点：`/proc/NullMount`，`0600`，仅 root 可读写。
- write：单次最多 **65536** 字节，按 `\n` 拆成命令；返回值是写入长度，
  **命令失败也返回长度**。
- read：读取本次写入产生的输出，读空后清空；错误以 `error: ...` 文本出现。
- KPM 未加载时节点不存在；卸载过程中 write 返回 `EIO`。

```sh
printf '%s\n' 'rule add /a /b' > /proc/NullMount
cat /proc/NullMount
```

### 4.2 规则与 UID 语义

作用域是 `(uid_start, uid_end)`：

| 写法 | 存储 | 含义 |
|---|---|---|
| 不带 UID 选项 | `(0,0)` | default/all，匹配所有 UID |
| `--uid N` | `(N,N)` | 仅 UID N |
| `--uid 0` | `(0,0)` | 等于所有 UID（跟随 NoMount） |
| `--uid-range A-B` | `(A,B)` | 闭区间 |
| `--uid-range all` | `(0,0xffffffff)` | 所有 UID |
| `--uid-excluded C-D` | 规则内的排除区间 | 必须落在规则范围内 |

优先级：**精确 UID (3) > 范围 (2) > all (1) > default (0)**。

删除语义：

- `rule del <vpath>`：删除该路径的**所有** UID 作用域。
- 带 UID 选项：只删除恰好匹配的 `(start,end)`。
- `--uid 0`：只删除 `(0,0)`。
- `--uid-range all`：只删除 `(0,0xffffffff)`。

UID 例外表最多 256 项；`uid block_isolated on` 额外屏蔽 Android isolated
UID `90000-99999`。例外表只影响重定向查找，不影响删除规则。

### 4.3 命令面

| 命令 | 说明 |
|---|---|
| `version` | 输出 `1 0.1` |
| `rule add [--whiteout\|--opaque] [UID opts] <vpath> [<rpath>...]` | 添加/合并规则；`--whiteout` 隐藏，`--opaque` 目录替换 |
| `rule del [UID opts] <vpath>` | 删除，语义见 4.2 |
| `rule list [--json]` | 文本或 JSON |
| `rule clear` | 删除全部规则 |
| `uid add <n>...` / `uid del <n>...` | 增加/删除例外 UID |
| `uid list` / `uid clear` | 输出紧凑 JSON 数组 / 清空 |
| `uid block_isolated [on\|off]` | 查询输出 `1` 或 `0` |
| `clear [all\|rules\|uid]` | 清空全部 / 仅规则 / 仅 UID |

`rule add` 的额外约束：

- `--whiteout` 与 `--opaque` 互斥。
- 非 whiteout 的 backing 必须存在；`--opaque` 的 backing 必须是目录。
- `--whiteout` 只接受虚拟路径（可多个），不需要目标路径。
- 其余模式必须成对提供 `vpath rpath`，目标必须存在。
- 虚拟父目录必须已存在；模块脚本通过“整目录重定向”绕过新目录问题。
- 规则成环会被拒绝；容量满时返回 `error:`。

`rule list --json` 的元素包含 `virtual`，以及 `real` / `whiteout` /
`opaque` 之一；非 `(0,0)` 作用域额外带 `uid`/`uid_end`，有排除区间时带
`deny_start`/`deny_end`。

## 5. shell CLI（`apm/bin/nm.sh`）

命令速查和模块遍历摘要见 [`apm/bin/README.md`](apm/bin/README.md)；本节保留
实现细节。

### 5.1 安装名与模块 id 推导

- 源文件：`apm/bin/nm.sh`；ZIP 中改名 `bin/nm`，权限 0755。
- 启动时：

```sh
SELF=$(readlink -f "$0" 2>/dev/null) || SELF=$0
SELF_DIR=${SELF%/*}
MODID=$(basename "$(cd "$SELF_DIR/.." && pwd)")
DATA=${NM_DATA:-/data/adb/modules_config/$MODID}
```

`readlink -f` 仅用于兼容显式创建的符号链接；当前安装流程不创建全局
`nm` 链接，正常通过模块内 `bin/nm` 调用。

正常安装后：

```text
MODID = NullMountMetaModule
DATA  = /data/adb/modules_config/NullMountMetaModule
CACHE = /data/adb/modules_config/NullMountMetaModule/modules
```

测试时可覆盖：

```sh
NM_DATA=/data/local/tmp/nmdata NM_MODULES_DIR=/data/local/tmp/testmods \
  sh apm/bin/nm.sh module list --json
```

### 5.2 传输与错误

```sh
proc_io() {
    [ -e "$PROC" ] || { echo "nm: $PROC not found (KPM not loaded)" >&2; return 1; }
    printf '%s\n' "$1" > "$PROC" || return 1
    out=$(cat "$PROC") || return 1
    case "$out" in *"error:"*) echo "$out" >&2; return 1 ;; esac
    [ -n "$out" ] && printf '%s\n' "$out"
}
```

关键点：write 返回成功不代表命令成功；必须读回并检查 `error:`。

### 5.3 引号与分批

- `sq()` 把路径包成单引号，内部 `'` → `'\''`。
- 内核 tokenizer 能还原空格、单引号、双引号、反斜杠。
- `batch_add` / `batch_flush` 按约 60000 字节分批，避免超过 64 KiB。
- 批量写后同样检查 `error:`；任一行失败即返回 1。

### 5.4 模块遍历算法（`module load`）

分区列表：

```text
system system_ext vendor odm product apex oem optics prism mi_ext
my_bigball my_carrier my_company my_engineering my_heytap my_manifest
my_preload my_product my_region my_reserve my_stock
```

`walk_dir` 规则：

| 模块内对象 | 动作 |
|---|---|
| `.remove` | 对虚拟目录 `rule add --whiteout`，**不再递归** |
| `.replace` 或 `trusted.overlay.opaque=y` | 有内容 → `--opaque vdir rdir`；空目录 → `--whiteout vdir` |
| 普通文件 | `rule add vpath rpath` |
| 字符设备 | `rule add --whiteout vpath` |
| 符号链接 → 目录 | 递归目标 |
| 符号链接 → 其他 | `rule add vpath symlink` |
| 目录，虚拟路径已存在 | 递归 |
| 目录，虚拟路径不存在 | **整目录重定向** `rule add vpath rpath`，不再递归 |
| 目录，虚拟路径不存在且为空 | 同样整目录重定向（空目录可见） |

分区映射：模块 `system/<partition>/...` 映射到 `/<partition>/...`，其中
`<partition>` 是上面的分区列表（`system` 本身不算分区）。其他 `system/...`
保持 `/system/...`。

为什么整目录重定向：内核 `rule add` 要求虚拟父目录已存在；逐文件添加
新目录下的文件会失败。整目录规则只需要最近的已存在父目录。

### 5.5 缓存与 JSON

`module load`：

- 先把 vpath 写入 `$CACHE/<id>.paths.tmp`。
- 全部成功（batch 无 `error:`）后 `mv` 为 `$CACHE/<id>.paths`。
- 写 `$CACHE/<id>.count` = 规则数。
- stderr 输出 `nm_load_status=0/1`。

`module unload`：

- 优先读取 `$CACHE/<id>.paths`，逐条 `rule del`，成功后删除
  `.paths` 和 `.count`。
- 没有缓存时退化为重新遍历（`WALK_UNLOAD=1`），用 `rule del <vpath>`。
- stderr 输出 `nm_unload_status=0/1`。

WebUI 依赖 stderr 里的这两个状态行；不要删除。

`module list --json`：

```json
{
  "mods": [
    {"modId":"foo","realName":"Foo","disable":false,"skipMount":false,
     "hasInjectable":true,"fileCount":12}
  ]
}
```

- 跳过自身（`MODID`）和点目录。
- `hasInjectable` = 存在任一可注入分区目录。
- `fileCount` 来自 `.count` 缓存，不是内核实时数据。
- `--only=a,b` 过滤模块 id。
- 文本模式字段用 tab 分隔。

### 5.6 分派与别名

```text
add|a              → rule add
w|whiteout         → rule add --whiteout
del|d              → rule del
list|l             → rule list；list uid → uid list
block|b            → uid add
unblock|u          → uid del
version|v|-v       → version
```

顶层也接受 `rule`、`uid`、`module`、`clear`。
`clear` 无参数 = `clear all`。

`module` 命令只存在于 shell CLI，KPM 内核不实现 `module` 命令。

### 5.7 锁

`--try-lock`：

```sh
flock -n 0
```

调用方用 `exec 9>>lockfile` 打开 fd，再 `nm --try-lock <&9`。flock 锁关联
到打开文件描述；子进程退出后，shell 仍持有 fd 9，所以锁保持到
`_lock_release`。没有 flock 时退化为无锁。

---

## 6. 模块脚本

### 6.1 `common.sh`

```sh
NM_ID="NullMountMetaModule"
NM_DATA="/data/adb/modules_config/NullMountMetaModule"
KPM_PROC="/proc/NullMount"
LOADER="$MODDIR/bin/nm"
BOOT_SEMAPHORE="$NM_DATA/.booting"
DUMP_RULES_FLAG="$NM_DATA/dump_rules"
PROP_FILE="$MODDIR/module.prop"
BASE_DESC="..."
```

函数：

- `klog/klogwarn/klogerr`：写 `/dev/kmsg`。
- `disable_module <原因>`：`touch $NM_DATA/disable`，改 module.prop
  description，删除 `.booting`。
- `ensure_kpm_loaded`：最多等 15 秒，检查 `/proc/NullMount` 和
  `nm version`；**不执行 insmod**。
- `_lock_acquire/_lock_release`：flock fd 9。
- `bootloop_check`：用 `/proc/sys/kernel/random/boot_id` 与 `.booting`
  比较；不同说明上次启动未完成，触发 disable。
- `dump_all_rules_logcat`：把 `rule list` 分批写 logcat（900 字节/条）。

### 6.2 `customize.sh`

由 APatch 安装元模块时执行。顺序：

1. 打印信息。
2. 校验 APatch（`$APATCH=true` 或存在 `apd`）。
3. 校验 `APATCH_VER_CODE >= 11282`，并校验 KernelPatch >= `0.13.6`
   （hex `d06`）。内核能力从 KernelPatch 0.13.6 开始提供；安装器实测
   不导出 `KERNELPATCH_VERSION`，因此先读环境变量，缺失时从
   `/data/adb/ap/log/dmesg.log`（或 `.old.log`）的
   `KP KernelPatch Version:` 解析。

   注意：APatch Manager 是通过 supercall `SUPERCALL_KERNELPATCH_VER`
   （0x1008）读取运行中的 `kpver`，由 KernelPatch 的 `supercall()`
   返回；APatch app 再按 `major << 16 | minor << 8 | patch` 解码。
   但安装器没有 `SUPERKEY`，`apd` 也没有查询 KP 版本的子命令，所以
   `customize.sh` 不能用这条路径。

   `/data/adb/ap/bin/apd -V` 只返回 APatch 版本；`kptools -v`
   返回的是 kptools 自身构建版本，不是当前运行中的 KernelPatch 版本；
   `kptools -v -k <image>` 也只能读镜像，不能查询运行内核。因此不能
   用这些工具替代启动日志里的 KP 版本。
4. 若 `/data/adb/modules/nomount` 存在 → abort（单例）。
5. 校验 `bin/nm` 和 `kpm/NullMount_0.1.kpm`。
6. 三次音量键确认：10 秒内按音量+、音量-、音量+；任一步超时 abort。
7. `set_perm` 设置脚本/二进制权限。
8. `mkdir -p /data/adb/ap/kpm/NullMount`；
   `cp kpm/NullMount_0.1.kpm → NullMount.kpm`。
9. `rm -rf "$MODPATH/kpm"`（不把 KPM 源包留在模块目录）。
10. `mkdir -p /data/adb/modules_config/NullMountMetaModule`，删除旧 `.booting`。
11. 删除旧版 `/data/adb/ap/bin/nm`；新版本不再创建全局链接。
12. 提示重启。

配置目录在模块目录之外，重复安装时保留已有内容。

### 6.3 启动阶段

APatch 的顺序（`event.rs`）：

1. 报告 `post-fs-data`/`before` → KernelPatch 扫描并加载
   `/data/adb/ap/kpm/<id>/<id>.kpm`。
2. APatch 处理 `modules_update`、prune、sepolicy。
3. 调用元模块 `metamount.sh`。
4. 执行所有模块的 `post-fs-data.sh`（包括元模块自己）。
5. 开机完成后执行 `boot-completed.sh`。

`metamount.sh`：

- 确保 `$NM_DATA` 存在；有 `disable` 则退出。
- `bootloop_check`。
- `ensure_kpm_loaded`；失败则 disable。
- 获取注入锁 `.inject.flock`（120 秒）。
- 遍历 `/data/adb/modules/*`：
  - 跳过自身 `$NM_ID`。
  - 跳过 `disable`、`remove`、`skip_mount`。
  - `"$LOADER" module load "$mod_path"`；任一失败 → status=1。
- 成功恢复 module.prop description；失败只记日志。

`post-fs-data.sh`：

- 创建数据目录；有 `disable` 则退出。
- `bootloop_check` + `ensure_kpm_loaded`；失败 disable。
- 打一条 “Kernel API ready”。

`service.sh`：

- 读取 `/data/adb/modules_config/NullMountMetaModule/.exclusion_list.json`，用
  `grep -o '"uid":"[0-9]*"'` 提取 UID，执行 `nm uid add <uids...>`。
- 若存在 `.block_isolated_uids`，执行 `nm uid block_isolated on`。
- 开机时 KPM 的 UID 例外表为空，所以必须在 service 阶段重新应用。

`boot-completed.sh`：

- 删除 `.booting`（确认本次启动成功）。
- 若存在 `dump_rules`，调用 `dump_all_rules_logcat "on boot"`。

### 6.4 `metainstall.sh`

APatch 在安装**其他模块**时，会把元模块的 `metainstall.sh` 追加到安装器
内容后，再追加 `exit 0`。因此脚本必须只做安装辅助：

```sh
ui_print "- Using NullMount metainstall"
install_module
ui_print "- Installation complete"
```

后面可选保留 KSU hot install 逻辑；APatch 下 `KSU` 不为 true，会直接跳过。
不要在这里执行宿主机命令或修改元模块自身。

### 6.5 `uninstall.sh`

```sh
rm -rf /data/adb/modules_config/NullMountMetaModule /data/adb/ap/kpm/NullMount
rm -f /data/adb/ap/bin/nm /data/adb/ksu/bin/nm
```

不删除 `/data/adb/modules_config` 父目录；`/data/adb/ap/bin/nm` 仅作为旧版
遗留链接清理，新版本不创建。APatch 卸载后通常要求重启；已加载的 KPM 会
一直存在到重启。

APatch 的卸载请求只在当前模块目录写 `remove` 标记，而 KPM 自动加载发生
在 `prune_modules`/`uninstall.sh` 之前。KPM 初始化会检查：

```text
/data/adb/modules/NullMountMetaModule/remove
```

存在卸载标记时拒绝加载，避免出现“文件已删除但 KPM 仍在内核里”的残留。
若 `modules_update/NullMountMetaModule` 中存在新版本，视为重装，允许加载。

### 6.6 bootloop/disable

- 每次启动 `bootloop_check` 写入当前 boot_id。
- `boot-completed.sh` 删除 `.booting`。
- 下次启动若 `.booting` 存在且 boot_id 不同 → 判定 bootloop →
  `disable_module`。
- 用户可在 WebUI 打开/关闭安全模式（`$NM_DATA/disable`）。
- 手动恢复：删除 `/data/adb/modules_config/NullMountMetaModule/disable`（必要时也删 `.booting`），
  重启。

---

## 7. APatch / KernelPatch 集成事实

- 元模块识别：`module.prop` 中存在 `metamodule` 键（值为 true/1）。
- APatch 在 `/data/adb/metamodule` 创建指向元模块目录的符号链接。
- 只允许一个元模块；安装第二个会被拒绝。
- `metamount.sh` 由 `busybox sh` 执行，环境包含 `MODULE_DIR` 和公共脚本
  变量；不要依赖 cwd，脚本里用 `${0%/*}` 取元模块目录。
- 元模块的 `metainstall.sh` 只影响“通过该元模块安装其他模块”的流程。
- KernelPatch 只扫描一层：`/data/adb/ap/kpm/<id>/<id>.kpm`；
  可选 `/data/adb/ap/kpm/<id>/disable` 跳过。
- 扫描在 safe mode 下跳过；加载事件是 `EXTRA_EVENT_POST_FS_DATA`。
- 目录名和文件名必须一致；`NullMount/NullMount.kpm` 才会被加载。
- APatch 的 `/data/adb/modules_update` 在 `post-fs-data` 前被处理；模块
  脚本看到的是最终 `/data/adb/modules`。

---

## 8. WebUI

来源：`nomount/module/webroot`，只改了路径/品牌。

关键常量（`webroot/index.js`）：

```js
const MOD_DIR = "/data/adb/modules";
const NM_MODULE_ID = "NullMountMetaModule";
const NM_DATA = `/data/adb/modules_config/${NM_MODULE_ID}`;
const NM_BIN = `/data/adb/modules/${NM_MODULE_ID}/bin/nm`;
```

执行方式：KernelSU/APatch 的 `ksu.exec` 包装成 Promise；不依赖 Python、
HTTP 或本地服务。

WebUI 依赖的输出格式（表中 `nm` 指模块内 `bin/nm`）：

| 调用 | 期望 |
|---|---|
| `nm version` | `1 0.1` |
| `nm uid list` | `[10001,10002]` |
| `nm uid block_isolated` | `1` 或 `0` |
| `nm module list --json` | `{ "mods": [...] }` |
| `nm module load ...` | stderr 含 `nm_load_status=0/1` |
| `nm module unload ...` | stderr 含 `nm_unload_status=0/1` |
| `nm rule list --json` | JSON 数组（内核支持；WebUI 当前未使用） |

页面：

- **Home**：内核/设备/Android/KPM 版本、KPM 状态、注入模块数。
- **Modules**：列出 `hasInjectable` 模块，热加载/卸载、skip_mount、
  fileCount。
- **Exclusions**：按 UID 排除。
- **Settings**：清规则、清 UID、dump 规则到 logcat、isolated 开关、
  safe mode、主题。

状态文件：

```text
/data/adb/modules_config/NullMountMetaModule/disable
/data/adb/modules_config/NullMountMetaModule/.exclusion_list.json
/data/adb/modules_config/NullMountMetaModule/.block_isolated_uids
/data/adb/modules_config/NullMountMetaModule/theme.json
/data/adb/modules_config/NullMountMetaModule/dump_rules
```

修改 WebUI 时保持这些路径与 `common.sh`、`nm.sh` 一致。

---

## 9. 打包规则（`termux-build-apm.sh`）

- 源目录固定 `apm/`，产物固定仓库根 `NullMountMetaModule_0.1-apm.zip`。
- staging 目录 `.apm-build`，构建结束删除。
- 只复制白名单文件（见 3.3）。
- 目录 0755，文件 0644，脚本/`bin/nm` 0755。
- `zip -r -9 -X`。
- 两次校验，任何失败立即退出非 0。
- `*.kpm` 和 `*.zip` 被 `.gitignore` 忽略；发布前需先本地构建 KPM。

版本升级时要同步：

1. `NullMount.c` 的 `KPM_VERSION`
2. `module.prop` 的 `version` / `versionCode`
3. `termux-build-kpm.sh` 自动读取版本，无需改
4. `termux-build-apm.sh` 中的 `NullMount_0.1.kpm` 和输出文件名
5. `customize.sh` 中的 KPM 源文件名
6. 本文、README、tests 中的文件名/期望版本
7. 重新构建 KPM → 重新打包 ZIP → 重跑测试

---

## 10. 测试

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule
python3 tests/nm_regress.py
```

默认使用 `tests/supercall/supercall` 加载 `apm/kpm/NullMount_0.1.kpm`，
结束时卸载。覆盖范围、环境变量和注意事项见
[`tests/README.md`](tests/README.md)；SuperCall 的构建和认证原理见
[`tests/supercall/AGENT.md`](tests/supercall/AGENT.md)。

可覆盖路径：

```sh
NM_DIR=/path/to/NullMount
NM_SUPERCALL=/path/to/supercall
NM_KPM=/path/to/NullMount_0.1.kpm
NM_TMP=/path/to/writable/tmp
```

通过标准是输出 `FAILED: none`。不要在另一个构建版本的 `NullMount` 已加载
时运行。

## 11. 排障表

| 症状 | 原因 | 处理 |
|---|---|---|
| `/proc/NullMount` 不存在 | KPM 未加载 | 检查 `/data/adb/ap/kpm/NullMount/NullMount.kpm`、目录名/文件名、`disable`、safe mode、内核是否支持 |
| write 成功但没效果 | 没读回输出 | `cat /proc/NullMount` 看 `error:` |
| `nm: ... not found` | KPM 未加载 | 重启或手动 load |
| `error: rule add failed` | 路径/父目录/循环/上限/xattr 不合法 | 先建父目录或改为整目录重定向；检查日志 |
| 模块不出现在 WebUI | 无分区目录 / module.prop 缺失 / 是元模块自身 | 检查模块目录结构；`hasInjectable` 只看分区目录 |
| fileCount 仍 > 0 | 缓存未清 | `rule clear` 不清缓存；重新 load/unload 或清 `$DATA/modules` |
| 开机后模块被禁用 | bootloop 检测 | 看 `/data/adb/modules_config/NullMountMetaModule/disable`、`.booting`、`dmesg` |
| `nm` 用错缓存目录 | 通过自定义符号链接调用且未解析 | 确认 `readlink -f` 存在；`nm.sh` 已处理 |
| 卸载一直等待 | 有进程持有被重定向 fd | 结束进程或重启 |
| WebUI 状态 inactive | `NM_BIN` 路径错 / version 为空 | 检查模块目录和 `bin/nm` 权限 |
| 安装 abort | NoMount 存在 / 非 APatch / 缺 KPM | 卸载 NoMount 重启；用 APatch；先构建 KPM |
| KPM 加载失败 | 符号缺失 / offset 探测失败 / 内核版本不符 | `dmesg`；`PROBE=1`；`GUARDED=1`；换匹配内核 |

---

## 12. 修改守则

必须做：

- 改内核命令 → 同步 `nm.sh` 分派/usage → 同步 WebUI（如使用）→ 同步测试。
- 改路径/名称 → 全仓库搜索 `NullMount`、`/data/adb`、`nm`，逐处确认。
- 改 UID 语义 → 同时改 `nm_uid_match`、`nm_uid_score`、删除过滤、
  `nm.sh`、文档、测试。
- 改模块遍历 → 同时改 load 缓存和 unload 路径，保证可逆。
- 改版本 → 按第 9 节清单全量同步。
- 每次改动：构建 KPM → 跑测试 → 打包 → 检查 ZIP。

禁止做：

- 不要恢复 LKM/insmod/`.ko` 逻辑。
- 不要引入 keyring 或第二控制节点。
- 不要恢复 `status`、`--merge`、`--hide`、`--replace`、强制 `--uid`。
- 不要把 `--uid 0` 改成仅 root；NoMount 语义是 all。
- 不要假设 `/proc` write 成功即命令成功。
- 不要在没有缓存时用“当前虚拟路径是否存在”判断 unload；规则可能改变
  可见性。优先用 `.paths`。
- 不要在 `walk_dir` 外层保留 `set -f`；会破坏 glob，导致模块零规则。
- 不要把 `apm/kpm/` 源码打进 ZIP。
- 不要提交 `*.kpm` / `*.zip`（已被 `.gitignore` 忽略）。
- 不要在元模块之外再装第二个元模块。

---

## 13. 常用命令速查

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule

# 构建
./apm/kpm/termux-build-kpm.sh
./termux-build-apm.sh

# 加载/卸载 KPM（开发期）
tests/supercall/supercall load apm/kpm/NullMount_0.1.kpm
tests/supercall/supercall unload NullMount
# 直接控制
su -c 'printf "version\n" > /proc/NullMount; cat /proc/NullMount'
su -c 'printf "rule list --json\n" > /proc/NullMount; cat /proc/NullMount'
su -c 'printf "clear all\n" > /proc/NullMount; cat /proc/NullMount'

# CLI（不再提供全局 nm 命令）
NM=/data/adb/modules/NullMountMetaModule/bin/nm
$NM version
$NM rule add /system/etc/hosts /data/local/tmp/hosts
$NM rule add --whiteout /system/etc/secret
$NM rule list
$NM rule del /system/etc/hosts
$NM module list --json
$NM module load /data/adb/modules/foo
$NM module unload /data/adb/modules/foo
$NM uid add 10330
$NM uid block_isolated on

# 测试
python3 tests/nm_regress.py

# 日志
dmesg | grep NullMount
logcat -d | grep NullMount
```
