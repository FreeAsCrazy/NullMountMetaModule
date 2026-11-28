# NullMount 回归测试

在干净的 Termux shell 中、具备 root 权限运行：

```sh
python3 tests/nm_regress.py
```

测试会加载 `apm/kpm/NullMount_0.1.kpm`，只使用系统临时目录下的临时文件，
并在清理阶段卸载模块。

默认使用本目录内的 `supercall/supercall`。可用环境变量覆盖：

```sh
NM_DIR=/path/to/NullMount
NM_SUPERCALL=/path/to/supercall
NM_KPM=/path/to/NullMount_0.1.kpm
NM_TMP=/path/to/writable/tmp
```

`SuperCall` 只是开发期加载工具，不进入模块 ZIP。构建与原理见
[`supercall/README.md`](supercall/README.md) 和
[`supercall/AGENT.md`](supercall/AGENT.md)。

覆盖范围：

- `version`、空规则列表、`rule add` 参数校验、多路径 whiteout
- UID 例外表、`uid block_isolated`、`rule list --json`
- 文件 I/O、mmap、readv/writev、lseek
- 隐藏、目录替换、动态目录
- mutation 保护
- 多 UID 优先级（精确 UID > all/default）、backing 权限、size/metadata setattr
- xattr 读写、ACL、capability、SELinux 标签
- 相对/绝对 symlink
- 系统路径重定向
- 跨 sb 目录和多 UID
- dlopen、churn、阻塞卸载、重载

注意：不要在其他构建版本的模块已加载时运行；清理阶段会按名称卸载
`NullMount`。正常测试只需要完整的 `NullMount_0.1.kpm`。
