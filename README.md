# NullMount

样品！
不可直接使用！！
需要AI Agent帮忙适配！！！
不承担任何责任，仅供学习，后果自负！！！！

什么东西呢？
自用的APM模块，参考nomount
termux-build-apm.sh直接构建出NullMountMetaModule_0.1-apm.zip

凑合看，懒得写↓↓↓


APatch 元模块 + 自研 KPM：不做 mount，直接把 VFS 路径重定向到另一个 backing。
命令面与 NoMount 一致，`nm` 是 shell CLI，KPM 随模块 ZIP 安装。

## 快速开始

```sh
./apm/kpm/termux-build-kpm.sh
./termux-build-apm.sh
```

产物：`NullMountMetaModule_0.1-apm.zip`。需要 APatch **11282+** 且 KernelPatch
**0.13.6+**（当前 APatch 11282 内置 KernelPatch 0.13.9）。安装前先卸载
NoMount 并重启（APatch 只允许一个元模块），然后在 APatch 管理器中安装
ZIP，再重启。

安装过程中需要在 10 秒内依次按下：音量+、音量-、音量+。任何一次超时
都会取消安装。

常用命令：

```sh
NM=/data/adb/modules/NullMountMetaModule/bin/nm
$NM version
$NM rule add /system/etc/hosts /data/local/tmp/hosts
$NM rule add --whiteout /system/etc/secret
$NM rule list
$NM rule del /system/etc/hosts
```

UID：不带选项 = 所有 UID；`--uid N`；`--uid-range A-B`；`--uid-range all`。

安装位置：模块 `/data/adb/modules/NullMountMetaModule`，KPM
`/data/adb/ap/kpm/NullMount/NullMount.kpm`，数据 `/data/adb/modules_config/NullMountMetaModule`。

数据目录递归创建，已存在则保留；卸载只删除 `NullMount` 子目录，不删除
`modules_config` 父目录。`nm` 不建全局链接，使用上面的 `$NM` 完整路径。
旧版 `/data/adb/NullMount` 不迁移、不读取、不自动删除。卸载请求存在时
KPM 初始化会检查 `remove` 标记并拒绝加载，重启后不会残留。

## 文档

| 文档 | 内容 |
|---|---|
| [AGENT.md](AGENT.md) | 总装、打包、shell CLI、模块脚本、WebUI、排障 |
| [apm/bin/README.md](apm/bin/README.md) | `nm` 命令、模块遍历与缓存 |
| [apm/kpm/README.md](apm/kpm/README.md) | KPM 构建与命令速查 |
| [apm/kpm/AGENT.md](apm/kpm/AGENT.md) | KPM 内核实现、offset、生命周期、风险 |
| [tests/README.md](tests/README.md) | 回归测试 |
| [tests/supercall/README.md](tests/supercall/README.md) | 开发期 KPM 加载工具 |
| [tests/supercall/AGENT.md](tests/supercall/AGENT.md) | supercall 认证与 ABI |

测试：`python3 tests/nm_regress.py`
