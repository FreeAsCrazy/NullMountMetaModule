# SuperCall Agent 手册（从零构建）

> 读者是 AI Agent。目标：只读本文和 `helper.c`，就能重建、使用和排障这个
> 开发期 KPM 加载工具。人类用户看 [README.md](README.md)。

---

## 0. 它解决什么问题

APatch 的 supercall 按**调用者的真实 UID**（`current_uid()`）认证管理权限，
不只看 effective UID。普通 `su` shell 的 real UID 是 0，不是 APatch 管理器
的 UID，因此：

```sh
su -c '... load ...'    # real UID 0，KPM_LOAD 返回 EPERM
```

`SuperCall` 做三件事：

1. 找到 APatch 管理器的 UID。
2. 把进程的 **real UID 切换成管理器 UID**，同时让 effective/saved UID
   保持 0。
3. 通过 `syscall(45, ...)` 发送 `HELLO`、`KPM_LOAD`、`KPM_UNLOAD`。

这样内核的 manager UID 检查通过，而打开 KPM 文件时仍是 root 权限。

它只用于开发和测试，不进入 APatch 模块 ZIP，也不参与开机自动加载。
正常安装的 KPM 由 KernelPatch 在 `post-fs-data`/`before` 自动加载。

---

## 1. 文件

```text
tests/supercall/
├── helper.c         ← 全部源码（单文件，无第三方依赖）
├── termux-build.sh  ← Termux/NDK 构建脚本
├── supercall        ← 预编译 aarch64 Android ELF（开发机产物）
├── README.md        ← 人类短文档
└── AGENT.md         ← 本文
```

调用关系：

```text
nm_regress.py
  └─ su -c "tests/supercall/supercall load <kpm>"
       └─ setresuid(manager, 0, 0)
            └─ syscall(45, key, cmd, ...)
                 └─ KernelPatch supercall hook
                      └─ load_module_path() / unload_module()
```

`nm_regress.py` 默认使用 `tests/supercall/supercall`，可用
`NM_SUPERCALL` 覆盖。

---

## 2. 环境

运行端：

- Android arm64（`aarch64`），API 24+
- 已安装 APatch + KernelPatch
- `su` 可用
- 不需要 Termux 的库；预编译产物只依赖 `libc.so`

构建端（任选）：

- Termux：`pkg install clang`
- Android NDK r30（与现有产物一致）
- 任意能产出 Android aarch64 ELF 的 clang

源码只使用 libc 和 `syscall(2)`，不需要内核头文件。

---

## 3. 从零构建

### 3.1 Termux

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule/tests/supercall
./termux-build.sh
# 等价于：cc -O2 -Wall -Wextra -s -o supercall helper.c
```

可覆盖编译器和输出：

```sh
CC=clang OUT=/data/data/com.termux/files/usr/tmp/supercall-test ./termux-build.sh
```

注意：直接运行会覆盖仓库里的 `supercall`。只想验证构建时用 `OUT=` 输出到
临时目录。

### 3.2 Android NDK

```sh
$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang \
  -O2 -Wall -Wextra -s -o supercall helper.c
```

仓库现有二进制由 NDK r30 构建：

```text
ELF 64-bit LSB pie executable, ARM aarch64,
interpreter /system/bin/linker64, for Android 24
```

### 3.3 验证

```sh
file supercall
readelf -h supercall | grep -E 'Class|Machine|Type'
readelf -l supercall | grep interpreter
```

期望：`ELF64`、`AArch64`、`DYN`、`/system/bin/linker64`。

```sh
./supercall
# 退出码 1，打印 usage（在解析 manager UID 之前）
```

---

## 4. 使用

### 4.1 加载

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule/tests/supercall

su -c './supercall load ../../apm/kpm/NullMount_0.1.kpm'
# module loaded
```

带 KPM 参数（第三个参数会作为 `args` 传给模块）：

```sh
su -c './supercall load /abs/path/NullMount_0.1.kpm debug=1'
```

只接受 2 或 3 个位置参数（`load` + 路径 [+ args]），否则打印 usage。

### 4.2 卸载

```sh
su -c './supercall unload NullMount'
# module NullMount unloaded
```

也可以直接传 `.kpm` 文件，工具会从文件里解析 `name=`：

```sh
su -c './supercall unload ../../apm/kpm/NullMount_0.1.kpm'
```

### 4.3 环境变量

| 变量 | 默认 | 作用 |
|---|---|---|
| `SUPERCALL_KEY` | `su` | supercall 的 superkey，必须与 APatch 设置一致 |
| `SUPERCALL_MANAGER_UID` | 自动探测 | 强制指定管理器 UID（非 0 十进制） |
| `CC` | `cc` | 构建脚本的编译器 |
| `OUT` | `supercall` | 构建脚本的输出文件 |

示例：

```sh
su -c 'SUPERCALL_MANAGER_UID=10087 ./supercall unload NullMount'
```

### 4.4 退出码

| 码 | 含义 |
|---|---|
| 0 | 成功 |
| 1 | 参数错误、manager UID 找不到、HELLO 失败、load/unload 失败 |

成功时 load 在 stdout 打印内核返回的消息（通常是 `module loaded`）；
失败时在 stderr 打印原因。

---

## 5. 认证原理

### 5.1 系统调用

arm64 的 supercall 号是 **45**：

```c
syscall(45, superkey, cmd, arg1, arg2, arg3);
```

KernelPatch 会 hook 这个系统调用号，读取第二个参数的低 16 位作为命令：

```c
cmd = ver_xx_cmd & 0xFFFF;
```

所以 `helper.c` 直接传 `0x1000`、`0x1020`、`0x1021` 即可，不需要编码版本。

### 5.2 认证路径

KernelPatch 的判定顺序（简化）：

```text
uid = current_uid()                      // real UID
is_authed = (superkey 匹配)
if (is_trusted_manager_uid(uid))          // APatch 管理器
    is_authed = 1
else if (is_su_allow_uid(uid))
    trusted = 1                           // 但不等于 is_authed
if (!trusted) return
...
if (!is_authed) return -EPERM            // KPM_LOAD 需要 is_authed
```

关键点：

- `current_uid()` 是 **real UID**，不是 effective UID。
- 只有 manager UID 或正确的 superkey 能让 `KPM_LOAD` 通过。
- 普通 root（real UID 0）不是 manager，也不是 `is_authed`。

### 5.3 为什么 `setresuid(manager, 0, 0)`

```c
setresuid(manager, 0, 0);   // real=manager, effective=0, saved=0
```

- real UID → 满足 manager 认证。
- effective UID 0 → 内核/文件系统按 root 打开 KPM 路径。
- saved UID 0 → 之后仍可恢复。

`become_manager()` 要求：

- 已经是 manager：直接通过。
- 否则 `geteuid()` 必须是 0，否则提示 `run as root`。
- `setresuid` 只允许 root 或具备 `CAP_SETUID` 的进程；因此工具必须由
  root shell 启动。

### 5.4 superkey

默认 `su`，对应 APatch 的默认 superkey。若 APatch 改过 superkey：

```sh
SUPERCALL_KEY=mykey su -c './supercall load ...'
```

实际上 manager UID 检查已经足够；设置错误的 key 也不会破坏 manager
路径，但 `HELLO` 在非 manager 场景下会失败。

---

## 6. Manager UID 解析

`resolve_manager_uid()` 顺序：

1. `SUPERCALL_MANAGER_UID`
   - 十进制、非 0、整串必须能被完整解析。
2. `/data/system/packages.list`
   - 按行解析 `<package> <uid>`，查找 `me.bmax.apatch`。
3. 目录属主：
   - `/data/user/0/me.bmax.apatch`
   - `/data/data/me.bmax.apatch`

全部失败：

```text
APatch manager UID not found (set SUPERCALL_MANAGER_UID)
```

注意：

- APatch 分支/改包名后，`APATCH_PACKAGE` 常量需要同步修改并重新编译，
  或者用环境变量指定 UID。
- `packages.list` 可能因权限或早期启动不可读；目录属主是兜底。
- 不能用 `id -u` 之类猜测；必须是 APatch 管理器的 UID。

---

## 7. ABI 与常量

以下值必须与 KernelPatch 的
`kernel/patch/include/uapi/scdefs.h` 保持一致：

| 名称 | 值 |
|---|---|
| `__NR_supercall` | 45 |
| `SUPERCALL_HELLO` | `0x1000` |
| `SUPERCALL_HELLO_MAGIC` | `0x11581158` |
| `SUPERCALL_KPM_LOAD` | `0x1020` |
| `SUPERCALL_KPM_UNLOAD` | `0x1021` |
| `KPM_LOAD_RESULT_MAGIC` | `0x4b504d52` |
| `KPM_LOAD_MESSAGE_LEN` | 160 |
| `KPM_NAME_LEN` | 32 |

加载结果结构：

```c
struct kpm_load_result {
    unsigned int magic;      // 0x4b504d52
    unsigned int size;       // sizeof(struct kpm_load_result)
    int code;
    char message[160];       // NUL 结尾
};
```

`do_load()` 在调用前填充 `magic` 和 `size`，内核成功/失败时写回消息。
`ret != 0` 时优先显示 `message`，否则显示 errno/返回值。

---

## 8. `load` 流程

```text
main
├─ 解析 SUPERCALL_KEY
├─ resolve_manager_uid()
├─ become_manager()
├─ check_hello()                 // HELLO 必须是 0x11581158
└─ do_load()
   ├─ argc 必须是 3 或 4
   ├─ args = argv[3] 或 ""
   ├─ result.magic = 0x4b504d52
   ├─ result.size  = sizeof(result)
   ├─ syscall(45, key, 0x1020, path, args, &result)
   ├─ ret != 0 → 打印 message 或错误，返回 1
   └─ ret == 0 → 打印 message 或 "module loaded"
```

注意事项：

- `path` 原样传给内核；相对路径取决于调用时的 cwd。`su -c` 不改变 cwd，
  但不同 `su` 实现可能有差异，脚本里建议用绝对路径。
- KPM 文件必须存在且可读。
- 内核会检查 `KPM_NAME`、版本和重定位；这些错误通过 `message` 返回。
- `HELLO` 失败时不会尝试加载，避免把“内核不支持”误报成模块错误。

---

## 9. `unload` 流程

```text
do_unload
├─ argc 必须正好是 3
├─ resolve_module_name(argv[2], name, 32)
│  ├─ 如果是普通文件：扫描整个文件里的 "name="
│  └─ 否则：把参数当模块名
├─ syscall(45, key, 0x1021, name, 0, 0)
└─ ret == 0 → "module <name> unloaded"
```

`name=` 解析规则：

- 逐字节扫描文件，查找字面量 `name=`。
- 后续只接受 `[A-Za-z0-9_.-]`。
- 长度必须 `> 0` 且 `< 32`。
- 找到第一个合法值就返回。

KPM 的 `KPM_NAME("NullMount")` 会被编译器放进 ELF 的
`.kpm.info` 段，内容是 `name=NullMount`。因此不需要 ELF 解析器。

边界：

- 如果文件里恰好有更早的 `name=`（例如调试字符串），可能误取。用
  `strings NullMount.kpm | grep name=` 确认。
- 直接传模块名最可靠。
- 模块未加载时内核返回错误，工具打印 `unload failed: ...`。

---

## 10. 与回归测试集成

`tests/nm_regress.py`：

```python
SC = os.environ.get("NM_SUPERCALL") or os.path.join(D, "tests", "supercall", "supercall")
```

测试流程：

1. `supercall load <KPM>`。
2. 如果已加载（例如上次异常退出），先 `unload NullMount` 再重试。
3. 通过 `/proc/NullMount` 执行全部用例。
4. 清理阶段 `supercall unload NullMount`。

手动复现：

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule

tests/supercall/supercall load apm/kpm/NullMount_0.1.kpm
python3 tests/nm_regress.py
tests/supercall/supercall unload NullMount
```

注意：`nm_regress.py` 自己会加载/卸载；不要在其他构建版本已加载时运行。
用 `NM_SUPERCALL` 可以指向另一份构建：

```sh
NM_SUPERCALL=/tmp/supercall python3 tests/nm_regress.py
```

---

## 11. 错误信息

| 输出 | 原因 | 处理 |
|---|---|---|
| `run as root (or as the APatch manager)` | 非 root 且 real UID 不是 manager | 用 `su -c` 启动 |
| `APatch manager UID not found (set SUPERCALL_MANAGER_UID)` | 包名不匹配/`packages.list` 不可读/目录不存在 | 设置 `SUPERCALL_MANAGER_UID` |
| `setresuid(N): ...` | 无权限或 UID 非法 | 确认 root 和 UID |
| `KernelPatch is not available: ...` | 没有 APatch/KernelPatch，或 syscall 未 hook | 检查 APatch 是否安装并重启 |
| `KernelPatch is not available: 0x...` | HELLO 返回了非 magic 值 | 内核不匹配或 superkey 错误 |
| `load failed: ...` | KPM 名称/版本/重定位/路径错误 | 看内核返回的 message；`dmesg` |
| `unload failed: ...` | 名称不对/未加载/仍有引用 | 用 `KPM_NAME` 的值；检查 fd |
| `invalid module name: ...` | 名称过长或含非法字符 | 用实际模块名 |
| `usage: ...` | 参数数量不对 | 按第 4 节调用 |

---

## 12. 排障

### 12.1 manager 找到了但 load 仍 EPERM

- APatch 的 `/data/adb/ap/package_config` 未包含管理器 UID：
  打开一次 APatch 管理器或重启，让 KernelPatch 调
  `load_ap_package_config()`。
- 使用了改包名的 APatch 分支：修改 `APATCH_PACKAGE` 并重编译，或设置
  `SUPERCALL_MANAGER_UID`。
- 进程 real UID 被其他机制改回：确认没有在 `su` 之后再嵌套 `setuid`。

### 12.2 HELLO 失败

- 设备没有 APatch，或 KernelPatch 未加载。
- superkey 不是 `su`：设置 `SUPERCALL_KEY`。
- 内核版本与 KernelPatch 不匹配，syscall hook 未安装。

### 12.3 load 报文件相关错误

- 用绝对路径；确认 `su` 没有切换 cwd。
- 确认 KPM 是 aarch64、无未解析符号、无 ABS64 重定位。
- 用 `SuperCall` 能加载而 APatch 自动加载失败时，检查
  `/data/adb/ap/kpm/<id>/<id>.kpm` 布局和 `disable` 文件。

### 12.4 unload 名称不匹配

```sh
strings apm/kpm/NullMount_0.1.kpm | grep '^name='
```

`KPM_NAME()` 的值必须与传给 `unload` 的名字一致。目录名、文件名不影响
内核里的模块名。

### 12.5 二进制不能执行

```sh
file supercall
readelf -l supercall | grep interpreter
```

- 必须是 AArch64 Android ELF。
- 必须可执行（`chmod 700 supercall` 当前即可）。
- 在 Termux 里用 NDK 的 `aarch64-linux-android24-clang`，不要用
  `gcc` 的 Linux 目标。

---

## 13. 修改清单

修改 `helper.c` 时：

1. 如果 APatch 包名变化：改 `APATCH_PACKAGE`。
2. 如果 KernelPatch ABI 变化：同步第 7 节所有常量和 `struct` 布局。
3. 加新命令：
   - 在 `main` 里加分派；
   - 在 `usage` 里加说明；
   - 确认该命令在 `is_authed` 之后才被内核处理；
   - 同步本文和 README。
4. 重新构建，先 `OUT=/tmp/supercall ./termux-build.sh` 验证。
5. 用 `load` + `unload` 做冒烟；再跑 `tests/nm_regress.py`。
6. 不要把这个二进制打包进 APatch 模块。

安全边界：

- 该工具能让调用者以 APatch 管理器身份加载任意 KPM，等价于内核级
  root。只放在开发目录，不要放到 `/data/adb/ap/bin` 等全局 PATH。
- 不要把 manager UID 或 superkey 写死到公开脚本。
- 测试结束后卸载 KPM，避免留下持久的内核修改。

---

## 14. 从零验收

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule/tests/supercall

# 1. 构建到临时目录
OUT=/data/data/com.termux/files/usr/tmp/supercall-check ./termux-build.sh
file /data/data/com.termux/files/usr/tmp/supercall-check

# 2. 使用仓库二进制加载
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule
tests/supercall/supercall load apm/kpm/NullMount_0.1.kpm
# 期望：module loaded

# 3. 验证 KPM
su -c 'printf "version\n" > /proc/NullMount; cat /proc/NullMount'
# 期望：1 0.1

# 4. 卸载
tests/supercall/supercall unload NullMount
# 期望：module NullMount unloaded

# 5. 回归
python3 tests/nm_regress.py
# 期望：FAILED: none
```
