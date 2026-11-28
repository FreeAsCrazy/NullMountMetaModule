# NullMount KPM

样品！
不可直接使用！！
需要AI Agent帮忙适配！！！
不承担任何责任，仅供学习，后果自负！！！！


什么东西呢？
自用的，一个能隐藏文件，无损替换文件，随时撤销更改的kpm模块，参考nomount
termux-build-kpm.sh直接构建出NullMount_0.1.kpm
通过/proc/NullMount控制

AI写的，凑合看，懒得自己写↓↓↓


## `/proc/NullMount` 控制

仅 root 可读写。写入命令后读取输出；写入成功不代表命令成功，错误以 `error:` 返回。

| 命令 | 说明 |
|---|---|
| `version` | 输出 `1 0.1` |
| `rule add [--whiteout\|--opaque] [UID 选项] <vpath> [<rpath>...]` | 添加文件/目录重定向、隐藏或整目录替换 |
| `rule del [UID 选项] <vpath>...` | 删除规则；不带 UID 删除全部作用域 |
| `rule list [--json]` | 列出规则 |
| `rule clear` | 清空规则 |
| `uid add <uid>...` | 加入不重定向的 UID |
| `uid del <uid>...` | 删除 UID 例外 |
| `uid list` | 输出 UID 例外 JSON 数组 |
| `uid clear` | 清空 UID 例外 |
| `uid block_isolated [on\|off]` | 查询或切换 isolated UID 屏蔽 |
| `clear [all\|rules\|uid]` | 清空全部、仅规则或仅 UID |

示例：

`/proc/NullMount` 只有 root 能控制；路径重定向是否对普通 UID 生效由规则 UID 决定。以下示例彼此独立，执行前先清空规则。

```sh
# 查看 KPM 协议版本，输出 1 0.1
echo version > /proc/NullMount && cat /proc/NullMount

# root 和普通 UID 视角：cat /system/etc/hosts 看到的是 /data/local/tmp/hosts 的内容
echo 'rule add /system/etc/hosts /data/local/tmp/hosts' > /proc/NullMount && cat /proc/NullMount
cat /system/etc/hosts

# root 和普通 UID 视角：ls /system/etc/security 看到的是 /data/local/tmp/security 的内容
echo 'rule add /system/etc/security /data/local/tmp/security' > /proc/NullMount
ls /system/etc/security

# root 和普通 UID 视角：访问 /system/etc/secret 表现为不存在
echo 'rule add --whiteout /system/etc/secret' > /proc/NullMount
ls /system/etc/secret

# root 和普通 UID 视角：ls /system/etc 看到的是 /data/local/tmp/etc 的内容
echo 'rule add --opaque /system/etc /data/local/tmp/etc' > /proc/NullMount
ls /system/etc

# UID 10330 视角：看到临时文件；root 和其他 UID 仍看到原文件
echo 'rule add --uid 10330 /system/etc/hosts /data/local/tmp/hosts' > /proc/NullMount

# root 视角：以 JSON 查看当前规则
echo 'rule list --json' > /proc/NullMount && cat /proc/NullMount

# root 和普通 UID 视角：删除规则后，cat /system/etc/hosts 恢复原内容
echo 'rule del /system/etc/hosts' > /proc/NullMount
cat /system/etc/hosts
```



## 更多

- 深度实现、offset、生命周期、风险：[AGENT.md](AGENT.md)
- 模块/WebUI 与完整构建：[../../README.md](../../README.md)、
  [../../AGENT.md](../../AGENT.md)
