# NullMount — Agent 构建指南

> 本文档面向新的 AI Agent：从 `boot.img`、精确源码、KernelPatch 和本仓库
> 源码出发，重新构建并验证 `NullMount_0.1.kpm`。不要凭旧会话记忆猜 offset，
> 所有关键布局都必须用 boot.img/source/运行时证据复核。

## 0. 参考项目与链接

先读这些项目，理解边界后再改代码：

| 项目 | 作用 | 链接/位置 |
|---|---|---|
| NoMount | 核心设计来源：VFS 无 mount 重定向、规则/隐藏/目录替换 | https://github.com/maxsteeel/nomount |
| KernelPatch | KPM 运行时、hook/kallsyms/KPM ABI | https://github.com/bmax121/KernelPatch |
| APatch | APatch Manager 的 KPM/APM 安装与 WebUI 宿主 | https://github.com/bmax121/APatch |
| 精确内核源码 | 本机 4.19.325 的 C 结构和 VFS 语义 | https://github.com/FreeAsCrazy/fork_AstideLabs_android_kernel_xiaomi_sm8250 |
| 精确内核提交 | 与 boot.img 对应的源码版本 | `android17-aptusitu` / `4ae1f1e4c89ce26c09846655da746e2e7cd38901` |
| HidePath | proc 控制、生命周期 gate、动态缓冲、offset 探测思路；本机参考实现 | `/data/data/com.termux/files/home/my/Dirty/HidePath` |
| boot.img | 真机二进制与内核版本依据 | `/data/data/com.termux/files/home/my/Dirty/boot.img` |
| 参考 WebUI | APatch 模块 WebUI 的样式和页面来源 | `/data/data/com.termux/files/home/my/Dirty/nomount/module/webroot` |
| KernelPatch 源码 | 构建头文件和 hook ABI | `/data/data/com.termux/files/home/my/Dirty/KernelPatch` |

明确约束：

- 只改 NullMount KPM；不修改 KernelPatch 上游
- 不使用 BTF，不做多内核自动适配
- 不硬编码未由 boot.img/source/运行时验证的 offset
- 正常使用只需要 `NullMount_0.1.kpm`；它由 `../../termux-build-apm.sh` 打进 APatch 元模块 ZIP
- 控制入口只有 `/proc/NullMount`

## 1. 从零构建流程

1. 解包/检查 `boot.img`，记录真实内核版本；`uname` 可能被 KernelSpoof 伪装。
2. 打开精确源码的 `include/linux/fs.h`、`fs/xattr.c`、`fs/namei.c`、
   `fs/open.c`、`fs/attr.c`、`fs/d_path.c`，核对结构/函数签名。
3. 从运行时 KPM 日志确认 `s_op` 布局（目标应为 `evict=48 drop=40 size=280`）。
4. 先构建 `PROBE=1`，只探测符号/偏移，不 patch。
5. 再构建 `GUARDED=1`，只在白名单路径测试。
6. 构建完整版，加载后跑 `../../tests/nm_regress.py`。
7. 任何新功能先写回归，再 commit；加载前 `sync`。

## 2. 项目简述

KernelPatch 模块（KPM），把 NoMount 的 VFS 路径重定向核心移植到 KPM 运行时。
不做 mount，直接替换目标 inode 的 `i_op/i_fop/d_op`，把读写、stat、mmap、
readdir 转发到 backing 文件。

目标内核：Linux 4.19 arm64（CAF），无 BTF，无内核头文件依赖。

真机内核以 `boot.img` 为准。解包得到：

```text
Linux version 4.19.325-cip135-st19-aptusitu-perf-g4ae1f1e4c89c
```

KernelSpoof 会把 `uname` 伪装成 `4.19.157-perf-g8779875ad741`，**不能用
`uname` 去匹配源码**。对应源码为
`FreeAsCrazy/fork_AstideLabs_android_kernel_xiaomi_sm8250` 的
`android17-aptusitu` 分支，commit
`4ae1f1e4c89ce26c09846655da746e2e7cd38901`（与 `uname` 中的
`g4ae1f1e4c89c` 对应）；实际配置以 `/proc/config.gz` 为准。

## 构建

```sh
cd NullMount/apm/kpm
./termux-build-kpm.sh                 # 完整版 → apm/kpm/NullMount_0.1.kpm
PROBE=1 ./termux-build-kpm.sh         # 只探测符号/偏移，不 patch
GUARDED=1 ./termux-build-kpm.sh       # 白名单版（只允许本目录路径）
```

默认 KernelPatch 为 `../../../KernelPatch`（即 `Dirty/KernelPatch`），可用
`KP_DIR=/path/to/KernelPatch` 覆盖。KPM 产物由仓库根
`termux-build-apm.sh` 打进模块 ZIP。

定点测试版（只允许一个系统路径）：

```sh
KP=../../KernelPatch/kernel
aarch64-linux-android-gcc -O1 -std=gnu11 -fno-pic -fno-PIC \
  -fno-stack-protector -fno-asynchronous-unwind-tables -fno-unwind-tables \
  -fno-builtin -DNM_GUARDED=1 '-DNM_GUARD_EXACT="/system/etc/hosts"' \
  -I"$KP/." -I"$KP/include" -I"$KP/patch/include" -I"$KP/linux/include" \
  -I"$KP/linux/arch/arm64/include" -I"$KP/linux/tools/arch/arm64/include" \
  -c NullMount.c -o /tmp/nm.o
aarch64-linux-android-gcc -r -nostdlib -Wl,--no-eh-frame-hdr -o out.kpm /tmp/nm.o
llvm-objcopy --remove-section=.eh_frame --remove-section=.eh_frame_hdr \
  --remove-section=.rela.eh_frame out.kpm
```

## 加载 / 卸载

APatch Manager 的 KPM 列表，或用模块内的 `tests/supercall/supercall` 助手：

```sh
cd tests/supercall
su -c './supercall load ../../apm/kpm/NullMount_guarded_0.1.kpm'
su -c './supercall unload NullMount'
```

初始化时会检查 APatch 的卸载标记：

```text
/data/adb/modules/NullMountMetaModule/remove
```

当前 APatch 的 `uninstall_module` 只会创建这个当前模块目录下的标记。

存在 `remove` 时 KPM 返回失败并拒绝加载。原因是 APatch 先触发 KPM 自动
加载，之后才执行 `prune_modules`/`uninstall.sh`；只在卸载脚本里删除文件
来不及阻止本次启动加载。若 `modules_update/NullMountMetaModule` 中存在新版本，
则视为重装，允许加载。

## 初始化预设

`NullMount.c` 里的 `nm_presets[]` 在 KPM 初始化末尾应用，当前条目：

```c
static const struct nm_preset nm_presets[] = {
    /* 隐藏自己的 /proc/<模块名> */
    { 1, 0, NM_FLAG_HIDE, 10000, 0xffffffffU, 0, 0 },
    /* 伪装内核的 KPM 控制接口 */
    { 0, "/proc/KernelSpoof", NM_FLAG_HIDE, 10000, 0xffffffffU, 0, 0 },
};
```

含义：

- UID >= 10000 的普通应用看不到
- UID < 10000 的系统服务/系统应用可见
- root 可见，CLI/WebUI 控制节点仍可用

自己的路径由 `NM_NAME` 拼接，不硬编码 `/proc/NullMount`；
`/proc/KernelSpoof` 是另一个 KPM 的固定接口名，因此作为字面路径加入。

后续条目直接往数组里加，例如：

```c
{ 0, "/system/example", NM_FLAG_HIDE, 0, 0, 0, 0 }
```

KPM 每 100ms 丢弃一次预设路径的 dentry，避免系统侧访问后普通应用通过
dcache 长期看到缓存结果。系统侧 `stat` 后到下一次丢弃之间仍可能有短暂
可见窗口；需要严格无窗口就必须做 per-UID d_revalidate，当前未实现。

## 命令

控制节点 `/proc/NullMount`（0600，仅 root）。推荐使用 `apm/bin/nm.sh`
（安装后为 `bin/nm`）；内核也接受直接写入，命令行支持单/双引号和反斜杠
转义。

| 命令 | 说明 |
|---|---|
| `version` | 返回 `1 0.1`（协议号 + KPM 版本） |
| `rule add <vpath> <rpath>` | 合并重定向；默认作用域 `(0,0)` = 所有 UID |
| `rule add --whiteout <vpath>` | 隐藏路径 |
| `rule add --opaque <vdir> <rdir>` | 用 rdir 完整替换 vdir |
| `rule add --uid N ...` | 仅 UID N |
| `rule add --uid-range A-B ...` | UID 闭区间 |
| `rule add --uid-range all ...` | 作用域 `(0,0xffffffff)` |
| `rule add --uid-excluded C-D ...` | 规则内排除 UID 段 |
| `rule del <vpath>` | 删除该路径的全部 UID 作用域 |
| `rule del --uid N <vpath>` | 只删除 `(N,N)` |
| `rule del --uid-range all <vpath>` | 删除 `(0,0xffffffff)` |
| `rule list [--json]` | 文本或 JSON 列表 |
| `rule clear` | 清空全部规则 |
| `uid add|del|list|clear <uid>` | UID 例外表 |
| `uid block_isolated [on|off]` | isolated UID（90000-99999）屏蔽 |
| `clear all` / `rules` / `uid` | 分组清理 |

路径参数：

| 参数 | 含义 |
|---|---|
| `vpath` | 虚拟路径，应用访问的路径 |
| `rpath` / `rdir` | backing 路径 |

UID 语义：

- `(0,0)` 视为 default/all，匹配所有 UID。
- `--uid N` = `(N,N)`；`--uid 0` 也落到 `(0,0)`，因此等于所有 UID。
- `--uid-range all` = `(0,0xffffffff)`。
- 优先级：精确 UID (3) > 范围 (2) > all (1) > default (0)。
- `uid add` 的例外表命中时完全不做重定向。
- `block_isolated` 拦截 UID 90000-99999。

`rule add` 至少需要一个路径；`--whiteout` 单路径，其他模式必须成对。
`rule del` 无 UID 选项时删除该路径的全部作用域；带 UID 选项时只删除恰好匹配的 `(start,end)`。`rule clear`/`clear rules` 删除全部路径的全部规则。

### 示例

```sh
printf '%s\n' 'rule add /system/etc/hosts /data/local/tmp/hosts' > /proc/NullMount
printf '%s\n' 'rule list --json' > /proc/NullMount; cat /proc/NullMount
printf '%s\n' 'rule del /system/etc/hosts' > /proc/NullMount
printf '%s\n' 'clear all' > /proc/NullMount
```

## APatch 元模块

`apm/` 是完整模块目录；`termux-build-apm.sh` 生成
`NullMountMetaModule_0.1-apm.zip`，包含 `bin/nm`、`kpm/NullMount_0.1.kpm` 和
`webroot/`。

- 安装要求 APatch >= **11282** 且 KernelPatch >= **0.13.6**（hex
  `d06`）。APatch 11282 首次包含 KPM 安装管理并内置 KernelPatch
  0.13.9；`customize.sh` 同时校验两者。
- `customize.sh` 把 KPM 复制到 `/data/adb/ap/kpm/NullMount/NullMount.kpm`；
  不创建全局 `nm` 符号链接。
- KernelPatch 在 post-fs-data 前按 `<id>/<id>.kpm` 自动加载。
- `metamount.sh` 在 KPM 就绪后遍历模块树，调用 `nm module load`。
- WebUI 数据目录 `/data/adb/modules_config/NullMountMetaModule`。

详细构建/适配见仓库根 [`../../AGENT.md`](../../AGENT.md)。

## 已验证

- 文件重定向：read / stat / mmap
- `readv` / `writev` / `sendfile` / `splice` / `fsync` / `fallocate` 走 backing
- `lseek`（SET/CUR/END）同步虚拟 `f_pos`（运行时探测 offset 104），
  合成 inode 的 `empty_fops` 不会提供 llseek，因此直接更新 `f_pos`；
  `head`、readv/writev、续写/回读正常
- `/system/etc/hosts`、`/vendor/build.prop` 定点重定向与还原
- 隐藏、替换目录、目标不存在的路径注入；replace 的未缓存 backing
  名字可直接读取，列表只显示 backing 内容
- 合成 inode 的 LSM 标签：使用 `security_inode_getsecctx` /
  `notifysecctx` / `release_secctx`，并用 `security_inode_getsecid`
  比对源/目标 SID；不一致或获取失败时拒绝创建，旧
  `getsecurity/setsecurity` 仅作为兼容回退
- 通用 xattr 读：hook `vfs_getxattr` 和静态 `listxattr`，虚拟/重定向
  inode 按当前 UID 选择 entry，并把 dentry 参数换成该 entry 的 backing
  path；实际权限、LSM 和文件系统 handler 仍走原生 VFS
- 通用 xattr 写：hook `vfs_setxattr` / `vfs_removexattr`，同样按 UID
  选择 entry，并把 dentry 参数换成 backing path；`user.*`、ACL 等写和
  删除由 backing 文件系统的原生 handler 执行。同 sb 复用外层写引用；
  跨 sb 时额外取得 backing mount 的 `mnt_want_write` 引用。只读外层
  mount 仍会先在原生路径返回 `EROFS`。`security.capability` 在同 sb
  backing 上允许写；跨 sb 时调用者的 `cap_convert_nscap` 只按虚拟 inode
  做过一次转换，返回 `EOPNOTSUPP`，不会把未重解释的 capability 写进
  另一个 sb。
- 已实测：F2FS 的 `app_data_file` 与 ext4 `/system` 的 `system_file`
  合成 inode 的 `ls -Z` / `getfattr security.selinux` 均与 backing 一致
- 普通目录规则的动态解析（`cat <system_dir>/<name>` 走 actual_dir，跨 UID 正确）
- 同一 system_path 的多 UID 规则（termux 与 root 各看各的；精确 UID 优先
  于 default/all，删除一条不影响其他作用域）
- 合成文件和实际 target 重定向的 DAC 委托：`i_op->permission` 按当前 UID
  选择 entry，再使用该 entry 的 pinned backing inode 的
  `generic_permission`；backing chmod 后系统路径权限立即跟随
- 多 UID 且各自 backing 不同时，每个 entry 独立 pin 自己的 backing；
  root 与 termux 可以分别跟随不同 backing 的权限
- 安装权限代理时会清 `IOP_FASTPERM`，否则 `do_inode_permission()` 会绕过
  `i_op->permission` 直接走 generic 检查
- 目标不存在的多 UID 合成文件：合成 inode 会从父目录所有同名条目播种，
  不会把第一个打开者的 backing 固定给所有 UID
- UID 隔离（不同 UID 看到不同内容）
- `dlopen` 加载被重定向的 `.so`（mmap 端到端）
- `clear all` / `del` 完整还原
- 打开 fd / mmap 后卸载：真实 fd 回到原文件，合成 fd 返回 `EIO`，不崩溃
- 合成 inode 注入/删除 churn：无 Oops；卸载/重载正常
- 完整回归：文件读写/readv/writev/mmap、隐藏、replace 列表、动态目录、
  root+termux 多 UID、`/system/etc/hosts`、dlopen、30 次 churn、带 fd
  的阻塞卸载、卸载后重载
- 权限跟随：合成文件和实际 target 重定向在 backing chmod 后都会立即改变
  termux 的访问结果；root 不受影响
- xattr 读：backing 的 `user.nmtest` 可通过系统路径 `getfattr -n` 和
  `getfattr -d` 读到；SELinux 标签读取保持正常
- xattr 写：合成文件和实际 target 的 `setfattr` / `setfattr -x` 都会
  修改 backing；系统路径再次读取能看到新值，backing 上的旧值随删除消失
- `security.capability`：同 sb backing 的 `setcap` / `setcap -r` 正常，
  跨 sb 的 `setcap` 被拒绝且 backing 不产生 capability
- `security.selinux`：同 sb backing 用系统路径写回相同标签正常，标签由
  backing VFS/LSM 处理
- 跨 sb 多 UID：已用 ext4 `/cache` 的真实目录和逐 UID backing 验证，
  root/termux 分流正确；测试会临时调整 `/cache` 权限/标签并在 finally
  恢复
- 跨 idmap：目标 `unshare -Ur` 返回 `EINVAL`，userns/idmap 测试不可用，
  跨 idmap 语义仍未验证
- setattr：合成文件和实际 target 的 `truncate`、`chmod`、`chown`、
  `utime` 都会作用到 backing；源 inode 锁和 `notify_change2` 路径已实测
- symlink：`i_op->get_link` 代理到 backing symlink；绝对目标原样返回，
  相对目标按 backing symlink 所在目录重写为绝对路径，`readlink` 和
  `cat` 都能继续 follow
- 跨 sb 目录规则：ext4 `/cache` 目录重定向到 f2fs `/data` 目录后，
  `ls`、子文件读取、replace 列表/动态读取和写入 backing 都正常
- 跨 sb 多 UID：同一 ext4 system_dir 上 root 和 termux 分别跟随不同 f2fs
  backing，动态子文件不会把第一个 UID 的 backing 固定给其他 UID
- 命名空间 mutation 保护：hook `security_inode_create/link/unlink/symlink/
  mkdir/rmdir/mknod/rename`；虚拟对象、规则名、重定向目录上的修改返回
  `EPERM`，真实 sibling 仍可正常创建/删除/改名
- `s_op` 代理为每个 sb 持有最近的 real inode 引用（合成父链会向上回溯），
  防止代理驻留期间 sb 被释放；`rule del` / `clear all` 在 synthetic 数量和
  建链计数都为 0 时用 CAS 恢复原 `s_op` 并释放 pin，后续再创建
  synthetic 会重新激活，卸载时统一兜底恢复。synthetic fd 关闭并完成 evict 后，
  `nm-sop` 内核线程会在约 100 ms 内自动 restore。
- LSM context 获取失败、data/length 为空、source SID 为空或
  source/destination SID 不一致时，合成 inode 创建失败关闭
- `lookup` 要求 `inode->i_sb`、`dentry->d_sb`、状态缓存的 `st->sb`
  一致；不一致返回 `EIO`，不创建合成 inode
- 真机日志：`slots evict=48 drop=40`（与 4.19.325 的 `free_inode` 布局一致）

## 已核对的内核布局

以下值不是从旧版 4.19 头文件猜的，而是由真机 `boot.img` 内核、对应源码和
运行时行为共同确认：

- `struct super_operations` 在 4.19.325 增加了 `free_inode`：
  `alloc=0, destroy=8, free_inode=16, dirty=24, write=32, drop=40, evict=48`。
  旧的 4.19.157 才是 `drop=32, evict=40`；不要混用。
- `struct super_block`：`s_op=48`、`s_magic=96`。
- `struct inode`：`i_op=32`、`i_sb=40`、`i_mapping=48`；`i_fop` 由运行时
  探测（当前 368），getattr 槽也由运行时探测（当前 16）。
- `struct file`：`f_pos` 由运行时探测（当前 104）。`synthetic` inode 的
  `empty_fops` 没有 llseek，lseek 必须直接写 `f_pos`，否则后续读写从旧位置
  开始。
- `s_op` 代理不依赖固定 evict 槽：启动时用 `f2fs_evict_inode` /
  `ext4_evict_inode`（含 `.cfi_jt`）扫描原表定位；找不到就拒绝合成 inode。
- `s_op` 复制长度按该内核布局为 280 字节（CONFIG_QUOTA 的 3 个回调 +
  ANDROID_KABI 的 4 个 u64 保留槽）。
- 发布使用本地 64 位 CAS；原表在发布前被其他模块替换时拒绝覆盖。
- 拒绝 `kernfs_sops` 身份，避免在 sysfs/kernfs 上安装超级块代理。
- `drop_inode` 槽在两种布局里都紧挨在 evict 前面；CFI thunk 匹配不到时
  使用 `drop = evict - 8`，并在日志里打印实际值。
- 合成 inode 创建后校验 `i_sb == sb`；截断页缓存前校验
  `i_mapping->host == inode`。校验失败就失败关闭，不做危险操作。
- 安全上下文在 `d_add` 前复制；优先 `getsecctx/notifysecctx`，成功后释放
  上下文并比对源/目标 SID，失败才回退到字符串接口。

## 已知限制

- replace 目录按 backing 目录动态解析未显式列出的 backing 名字；添加
  replace 规则时会 `shrink_dcache_parent` 清理旧子 dentry，原目录名字
  不再直接可见。
- 同一 system_path 的多条目录规则共用一个 readdir 句柄（列表内容取最高优先级条目）
- APatch 元模块与 WebUI 见仓库根 `AGENT.md`；它们不进入 KPM 核心构建。
- xattr 写对跨 sb backing 额外取得源 mount 的 `mnt_want_write`；同 sb
  不递归重取，避免与 freezer 互等。只读外层 mount（例如 `/system`）仍会
  在原生路径的 `mnt_want_write` 阶段返回 `EROFS`。
- `security.capability` 写只允许 backing 与虚拟 inode 同 sb；跨 sb 返回
  `EOPNOTSUPP`，因为调用者只对虚拟 dentry 做过一次 `cap_convert_nscap`。
- backing symlink 的相对目标会在 `get_link` 中改写为 backing 目录下的
  绝对路径；`readlink` 因此看到绝对路径，也会暴露 backing 路径。
- 内核不遍历模块树：模块加载/卸载由配套模块的用户态脚本生成普通
  `rule add` / `rule del`，避免在内核里做文件系统遍历
- 自指向规则（system_path 与 actual_path 解析到同一 inode）会被拒绝；backing 已是
  重定向目标的链条也会被拒绝
- 目录规则允许跨文件系统；synthetic inode 留在 system_path 所在 sb，backing
  路径来自 actual_dir 所在 sb。跨 sb 的权限、label、setattr、普通读写、replace、
  xattr 写和多 UID 已实测；更复杂的写入/回调组合仍需更多测试。
- 活动规则上限 8192；规则/子节点总分配上限 8192；quiescent `clear all` / `clear rule`
  会回收 rule/child/state 对象并减少对应 total；未清理时同一路径
  反复 add/del 会复用旧节点。
- 合成 inode 由 `s_op->evict_inode` 代理回收：删除/清空/卸载时失效
  dentry，引用归零后进入我们的 evict，跳过文件系统的私有 evict，再
  `clear_inode`。当前存活数会回到 0。
- 状态对象在 `clear all` / `clear rule` 且 `open=0`、`synth=0`、in-flight 清零时回收
  inactive real state；active/synthetic state 保留。合成 inode 仍先走
  evict，再在后续清理中回收。
- 同一路径反复 add/del 会复用 rule/child/state 的 actual_path/system_path 字符串。
- `clear all` / `clear rule` 会回收 inactive rule/child 的 `actual_path`，规则列表快照在
  `g_rule_lock` 下读取，避免与释放并发。quiescent（`open=0`、`synth=0`、
  in-flight=0）时还会暂停 gate，回收 rule/child/state 对象、entry/state
  字符串和 backing 引用，因此内存占用会下降。非 quiescent 清理保留对象供后续复用。
- 合成 inode 仍先走 evict；evict 后其 state 在后续 quiescent 清理中回收。
- 4 MiB 字符串上限已下沉到 `nm_strdup()`，在自旋锁内检查并计数，是硬
  分配上限。达到上限后新字符串分配失败，已有规则继续工作。
- 未知文件系统、找不到 evict 槽、`i_sb`/`i_mapping` 校验失败时拒绝
  合成 inode，不猜测布局。
- 实际 target 的文件权限检查已委托给 backing；其 inode 标签仍保持原
  target 标签。
- `setattr` 已代理到 backing：
  - size 使用 `vfs_truncate(backing path, size)`
  - mode/uid/gid/atime/mtime 使用源 inode `i_rwsem` +
    `notify_change2`/`notify_change`
  - 实际 target 与合成 inode 都适用
  - 源 inode 锁偏移按 exact source 为 `160`
- 未覆盖的边界：跨 idmap 的 UID/GID 重解释、其他 `security.*` 特殊属性
  仍需要更严格测试；目标 userns 不可用，idmap 无法在真机验证。
- xattr 写已代理 `vfs_setxattr` / `vfs_removexattr`，包括同 sb、跨 sb
  和 ACL 写用例；同 sb `security.capability` 已实测，跨 sb 仍拒绝。
- mutation 保护依赖 KernelPatch 导出的 `hook_wrap`/`hook_unwrap_remove`；
  任一 `security_inode_*` 目标缺失或 hook 安装失败时模块拒绝加载。
- `s_op` 代理的 pin 只在该 sb 仍可能有 synthetic inode 时保留。`clear all` / `clear rule`
  会在 synthetic 归零且没有 in-flight 创建时恢复原 `s_op` 并释放 pin；
  如果仍有 fd 持有 synthetic，或创建尚未发布，则本次 `rule del` / `clear all`
  跳过。fd 关闭触发 evict 后由 `nm-sop` 内核线程自动恢复；下一次
  `rule del` / `clear all` 或卸载也会兜底。不在 evict
  回调里直接 `iput(pin)`，避免递归回收。
- `hook_wrap`/`hook_unwrap_remove` 现在是额外的 KPM 未定义符号，必须是
  当前 KernelPatch 导出符号；目标版本已验证可解析。
- `hook_unwrap_remove` 不保证等待已经进入 chain 的在途回调；卸载仍保留
  极小的“已取到回调指针”窗口。这是当前 hook API 的残余风险。
- mutation 保护拒绝虚拟目录上的 create/mkdir/mknod，不代理写；需要写入
  虚拟目录时仍应走 backing 或后续再设计写代理。
- `read_iter/write_iter` 仅支持同步 iocb；异步（AIO/部分 O_DIRECT）
  返回 `-EOPNOTSUPP`
- 只读挂载上的写重定向仍会被 VFS 以 `EROFS` 拒绝（读不受影响）
- 每条规则持有目标与父目录 inode 的引用（规则存在期间 inode 不会被回收）
- getattr/open/iterate 嵌套超过 8 层时回落原函数，防未知环

## 并发与卸载

- `rule add` / `rule del`、`rule clear` / `clear all` 用内核 mutex 串行化
- 读者在自旋锁内复制 `actual_path`/子节点名字，锁外再做会睡眠的
  `kern_path`/`filp_open`；已发布的字符串不再释放
- 状态表只增不删；状态 `igrab` 真实 inode，避免地址复用误匹配
- 卸载是**阻塞式**的：
  1. 置 `unloading`，拒绝新的 `open`/新的 `/proc/NullMount` 打开；
  2. 移除 `/proc/NullMount`；
  3. 等待所有已打开的 **file description** 和 proc 打开归零；
  4. 关闭 gate，等待在途 hook 退出；
  5. 处理 open 表、规则、状态和合成 inode。
- `open_count` 按 file description 计数，因此 `fork`、`dup`、
  `SCM_RIGHTS` 共享同一个 file 时不会提前归零；最后一个持有者关闭后
  才继续卸载。
- epoll、splice、AIO 等内核子系统对同一 file 的引用也会让
  `release` 延后，卸载会一起等待。
- 等待期间：
  - 已有 fd 的 read/write 继续工作；
  - `stat`/lookup/iterate 正常；
  - **新的 open 返回 `EIO`**（卸载进行中）。
- KernelPatch（本机 patch 模式）的 exit 可睡眠、返回值被忽略，退出后
  还会 `synchronize_rcu()`；不能靠返回错误阻止卸载。

### 卸载验证结果

- 无持有者：立即完成。
- 普通 fd：`opens=1` 阻塞，关闭后完成。
- `fork` 继承：子进程关闭后完成。
- `SCM_RIGHTS` 传递：接收进程关闭后完成。
- 目录 fd、`/proc/NullMount`：关闭后完成。
- fd + mmap：fd 关闭后完成，映射前后内容一致。
- epoll 持有：epoll 关闭后完成。
- `SIGSTOP` 后 `SIGKILL`：进程退出后完成。
- 未验证：D 状态、Android freezer、永不释放的内核引用；这些情况卸载
  会一直阻塞，管理员应重启。

### 卸载注意

- **不要从持有被重定向 fd 的进程执行卸载**。卸载进程自身持有的 fd 也
  会被等待，形成自锁；请从 APatch 管理器或干净的 shell 执行。

## 合成 inode 生命周期与 s_op 代理

早期版本用 `new_inode(system_dir_sb)` 创建合成 inode，规则删除后 dentry 释放，
inode 引用归零，F2FS 的 `f2fs_evict_inode` 会作用在一个**从未初始化
f2fs 私有字段**的 inode 上，破坏 F2FS 内部结构并 panic。

现在按文件系统实例安装 `s_op` 代理：

- 只在需要合成 inode 的 sb 上替换 `s_op`；原表复制 256 字节，只改
  `evict_inode`（以及能定位到的 `drop_inode`）两个槽。
- 对合成 inode：我们的 evict 清状态、截断空 mapping、`clear_inode`，
  **不调用文件系统原 evict**；真实 inode 原样转调原 evict。
- 删除/清空/卸载时 `d_find_alias + d_invalidate + dput`，引用归零后走
  上述代理回收；卸载会等待合成 inode 归零。
- `rule del` / `clear all` 在 `soplive=0` 且没有 in-flight synthetic 创建时，
  把该 sb 的 `s_op` CAS 回原表并释放 pin；fake 表保留，后续创建
  synthetic 时重新 CAS 发布。真实 inode 在 restore 前拿到旧 fake 指针时，
  evict/drop 会回退到当前 `s_op` 查找 original 槽位，不调用 synthetic 路径。
- 如果还有 fd 持有 synthetic，`soplive` 不为 0，本次 `rule del` / `clear all`
  不恢复；不会在 evict 回调里递归 `iput(pin)`。最后引用释放后，
  `nm-sop` 内核线程周期性检查 idle 状态并调用同一恢复路径。
- 内核线程只在符号齐全时启动；缺失时自动恢复不可用，仍可用
  `rule del` / `clear all` / 卸载恢复。
- 目标不存在的规则在 `nm_rule` 里没有 inode；合成状态记录父 inode/名字，
  删除时按父/名字找到并释放，避免 dentry 已失效时留下引用。
- 合成 inode 的所有同名 UID 条目在创建时一次播种；不能把第一个打开者
  的 backing 固定给所有 UID。
- 重复 add 时如果解析到的是自己的合成 inode，不当成实际 target，仍按
  “目标不存在”处理，防止把 synthetic 状态误转成非 synthetic。
- 布局按运行时符号扫描，不写死旧版槽位；找不到 evict 槽就拒绝。
- `clear_inode()` 只在 VFS evict 已置 `I_FREEING` 时调用（实测
  `i_state=0x20`）；之前 offset 40 实际打到 drop，`i_state=0`，才会 BUG。
- 卸载时 open 表记录 `inode/orig_fop/synthetic`：真实文件恢复
  `orig_fop`，合成文件切到内核 bad ops，然后 `fput` backing file。

## 风险提示

直接改内核 VFS 行为，错误会导致 panic。调试时优先用 `PROBE=1` 和
`GUARDED=1`。

`/data` 是 F2FS，挂载参数含 `fsync_mode=nobarrier`、`lazytime`：硬复位会
丢掉最近写入，文件可能变成全 NUL（`NullMount.c`、`README.md`、`.git/index`
都中过）。因此：

- `termux-build-kpm.sh` 在结束时会自动 `sync`
- 手写文件/改完源码后，**加载 KPM 前先执行 `sync`**
- 每次改动后立即 `git commit`，再 `sync`
- 文件损坏时用 `git checkout -- <file>` 恢复；git index 坏了用
  `rm -f .git/index && git reset`
