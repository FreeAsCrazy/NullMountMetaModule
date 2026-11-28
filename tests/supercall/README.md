# SuperCall

开发期加载/卸载 KPM 的小工具。APatch 的 supercall 只信任 APatch 管理器
的真实 UID，普通 root shell 不能直接加载 KPM；这个工具在保留 effective
UID 0 的同时，把 real UID 切成管理器 UID。

```sh
cd /data/data/com.termux/files/home/my/Dirty/NullMountMetaModule/tests/supercall
./termux-build.sh
su -c './supercall load ../../apm/kpm/NullMount_0.1.kpm'
su -c './supercall unload NullMount'
```

- 源码：`helper.c`
- 产物：`supercall`（Android aarch64，动态链接）
- 仅用于开发和测试，不进入模块 ZIP
- 可覆盖：`SUPERCALL_KEY`、`SUPERCALL_MANAGER_UID`、`CC`、`OUT`

原理、ABI、错误码和排障见 [AGENT.md](AGENT.md)。
