#!/usr/bin/env python3
import os, sys, shutil, subprocess, mmap, time, shlex, tempfile, traceback, errno

D = os.environ.get("NM_DIR") or os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SC = os.environ.get("NM_SUPERCALL") or os.path.join(D, "tests", "supercall", "supercall")
KPM = os.environ.get("NM_KPM") or os.path.join(D, "apm", "kpm", "NullMount_0.1.kpm")
TMPBASE = os.environ.get("NM_TMP") or tempfile.gettempdir()
ROOT = tempfile.mkdtemp(prefix="nm_regress_", dir=TMPBASE)
FAIL = []
PRESET_VIRTUALS = {"/proc/NullMount", "/proc/KernelSpoof"}

def run(cmd, timeout=60, check=False):
    p = subprocess.run(["su", "-c", cmd], capture_output=True, text=True,
                       timeout=timeout)
    if check and p.returncode != 0:
        raise RuntimeError("root cmd failed (%d): %s\n%s\n%s" %
                           (p.returncode, cmd, p.stdout, p.stderr))
    return p

def proc(line, timeout=60):
    # 将命令写入 /proc/NullMount：printf '%s\n' '<command>'
    cmd = "printf '%%s\\n' %s > /proc/NullMount" % shlex.quote(line)
    return run(cmd, timeout=timeout, check=True)

TERMUX_UID = os.getuid()

def rule_add(args, uid=None):
    """默认给当前(termux)UID 建规则，测试随后用同一身份读路径。"""
    proc("rule add --uid %d %s" % (TERMUX_UID if uid is None else uid, args))

def rootrun(args, check=True):
    """以 root 身份运行工具，和 uid=0 的规则保持一致。"""
    cmd = "PATH=%s:$PATH %s" % (
        shlex.quote(os.path.dirname(shutil.which(args[0]) or "/system/bin/true")),
        " ".join(shlex.quote(a) for a in args))
    return run(cmd, check=check)

def proc_out(line, timeout=60):
    cmd = "printf '%%s\\n' %s > /proc/NullMount; cat /proc/NullMount" % shlex.quote(line)
    return run(cmd, timeout=timeout, check=True)

def version_out():
    return proc_out("version").stdout

def rule_count():
    import json as _json
    out = proc_out("rule list --json").stdout.strip()
    if not out:
        return 0
    try:
        rules = _json.loads(out)
        return sum(1 for r in rules if r.get("virtual") not in PRESET_VIRTUALS)
    except Exception:
        return -1

def load():
    p = run("%s load %s" % (SC, KPM), timeout=60, check=True)
    print("[load]", p.stdout.strip())
    time.sleep(0.5)

def unload(timeout=30):
    p = run("%s unload NullMount" % SC, timeout=timeout)
    print("[unload rc=%d]" % p.returncode, p.stdout.strip(), p.stderr.strip())
    return p

def ok(name, cond, detail=""):
    if cond:
        print("PASS", name)
    else:
        print("FAIL", name, detail)
        FAIL.append(name)

def readfile(path):
    with open(path, "rb") as f:
        return f.read()

def writefile(path, data):
    with open(path, "wb") as f:
        f.write(data)

def rootread(path):
    return run("cat %s" % shlex.quote(path)).stdout

def catpath(path):
    try:
        return readfile(path)
    except FileNotFoundError:
        return None

def show(tag):
    print("[%s] rules=%s" % (tag, rule_count()))

def cleanup():
    try:
        run("echo 'clear all' > /proc/NullMount", timeout=10)
    except Exception:
        pass
    try:
        unload(20)
    except Exception as e:
        print("[cleanup unload]", e)
    shutil.rmtree(ROOT, ignore_errors=True)

def main():
    shutil.rmtree(ROOT, ignore_errors=True)
    os.makedirs(ROOT, exist_ok=True)
    load()
    ok("version", version_out() == "1 0.1\n", repr(version_out()))
    ok("empty rule list", rule_count() == 0,
       repr(proc_out("rule list").stdout))

    for bad in (
            "rule add",
            "rule add --uid",
            "rule add --uid 1000 /nonexistent",
            "rule add /nonexistent /nonexistent extra",
            "rule add /nonexistent /nonexistent /nonexistent",
            "rule add --uid=1000 /nonexistent /nonexistent",
            "rule add --json /nonexistent /nonexistent"):
        p = proc_out(bad)
        ok("reject %s" % bad, p.stdout == "error: rule add failed\n",
           repr(p.stdout))

    missing_sys = ROOT + "/missing_sys"
    writefile(missing_sys, b"EXISTS\n")
    p = proc_out("rule add %s %s" %
                 (shlex.quote(missing_sys),
                  shlex.quote(ROOT + "/missing_back")))
    ok("reject missing actual path", p.stdout == "error: rule add failed\n",
       repr(p.stdout))

    p = proc_out("rule del /nonexistent")
    ok("del missing rule", p.stdout == "error: no such rule\n", repr(p.stdout))

    proc("rule add --whiteout /data/local/tmp/nm_wo_a /data/local/tmp/nm_wo_b")
    import json as _json
    p = proc_out("rule list --json")
    try:
        rules = _json.loads(p.stdout)
        whiteouts = sum(1 for r in rules
                        if r.get("whiteout") and r.get("virtual") not in PRESET_VIRTUALS)
    except Exception:
        whiteouts = -1
    ok("multi whiteout", whiteouts == 2, p.stdout)
    proc("clear rules")

    # rule del 的 UID 范围必须同时匹配排除范围。
    deny_v = ROOT + "/deny_v"
    deny_back = ROOT + "/deny_back"
    writefile(deny_back, b"DENY\n")
    proc("rule add --uid-range 1000-2000 --uid-excluded 1500-1600 %s %s" %
         (shlex.quote(deny_v), shlex.quote(deny_back)))
    proc("rule del --uid-range 1000-2000 --uid-excluded 1700-1800 %s" %
         shlex.quote(deny_v))
    p = proc_out("rule list --json")
    rules = _json.loads(p.stdout)
    still = any(r.get("virtual") == deny_v and
                r.get("deny_start") == 1500 and r.get("deny_end") == 1600
                for r in rules)
    ok("rule del keeps different deny scope", still, p.stdout)
    proc("rule del --uid-range 1000-2000 --uid-excluded 1500-1600 %s" %
         shlex.quote(deny_v))
    p = proc_out("rule list --json")
    rules = _json.loads(p.stdout)
    gone = not any(r.get("virtual") == deny_v for r in rules)
    ok("rule del removes matching deny scope", gone, p.stdout)

    proc("uid add 10001 10002")
    ok("uid list", proc_out("uid list").stdout == "[10001,10002]\n",
       repr(proc_out("uid list").stdout))
    proc("uid del 10001")
    ok("uid del", proc_out("uid list").stdout == "[10002]\n",
       repr(proc_out("uid list").stdout))
    ok("block isolated query", proc_out("uid block_isolated").stdout in ("0\n", "1\n"))
    proc("uid block_isolated on")
    ok("block isolated on", proc_out("uid block_isolated").stdout == "1\n")
    proc("uid block_isolated off")
    proc("uid clear")
    ok("uid clear", proc_out("uid list").stdout == "[]\n", repr(proc_out("uid list").stdout))

    # 1. 基础 synthetic 文件：read/stat/write/readv/writev/fsync/lseek/mmap
    back = ROOT + "/back1"
    v = ROOT + "/v1"
    writefile(back, b"BACKING-ONE\n")
    rule_add("%s %s" % (v, back))
    ok("file cat", catpath(v) == b"BACKING-ONE\n", repr(catpath(v)))
    st = os.stat(v)
    ok("file stat size", st.st_size == len(b"BACKING-ONE\n"), str(st.st_size))
    fd = os.open(v, os.O_RDWR)
    try:
        os.lseek(fd, 0, os.SEEK_END)
        os.write(fd, b"WRITE\n")
        os.fsync(fd)
        os.lseek(fd, 0, os.SEEK_SET)
        buf = bytearray(5)
        n = os.readv(fd, [buf])
        ok("readv", n == 5 and bytes(buf) == b"BACKI", (n, bytes(buf)))
        os.lseek(fd, 0, os.SEEK_SET)
        os.writev(fd, [b"HEAD"])
        os.fsync(fd)
        os.lseek(fd, 0, os.SEEK_SET)
        m = mmap.mmap(fd, 0, access=mmap.ACCESS_READ)
        data = m[:5]
        m.close()
        ok("mmap", data == b"HEADI", repr(data))
    finally:
        os.close(fd)
    ok("write backing", readfile(back) == b"HEADING-ONE\nWRITE\n",
       repr(readfile(back)))
    proc("rule del %s" % v)
    show("basic")

    # 1b. 命名空间 mutation 保护
    mut_back = ROOT + "/mut_back"
    mut_v = ROOT + "/mut_v"
    mut_dir_back = ROOT + "/mut_dir_back"
    mut_dir = ROOT + "/mut_dir"
    writefile(mut_back, b"MUT\n")
    os.makedirs(mut_dir_back)
    writefile(mut_dir_back + "/inside", b"INSIDE\n")
    rule_add("%s %s" % (mut_v, mut_back))
    rule_add("%s %s" % (mut_dir, mut_dir_back))
    for name, op in (
        ("unlink virtual", lambda: os.unlink(mut_v)),
        ("rename virtual", lambda: os.rename(mut_v, mut_v + "_x")),
        ("mkdir in redirected dir", lambda: os.mkdir(mut_dir + "/new")),
        ("rename real into redirect", lambda: os.rename(mut_back, mut_dir + "/moved")),
    ):
        try:
            op()
            ok("mutation " + name, False, "operation unexpectedly succeeded")
        except OSError as e:
            ok("mutation " + name, e.errno in (errno.EPERM, errno.EACCES),
               "errno=%r %s" % (e.errno, e))
    lp = subprocess.run(["ln", mut_v, mut_v + "_link"],
                        capture_output=True, text=True)
    ok("mutation link virtual", lp.returncode != 0,
       "ln unexpectedly succeeded")
    # 有规则的父目录下，真实 sibling 仍必须可修改。
    sibling = ROOT + "/real_sibling"
    writefile(sibling, b"SIB\n")
    try:
        os.unlink(sibling)
        ok("mutation real sibling allowed", True)
    except OSError as e:
        ok("mutation real sibling allowed", False, repr(e))
    ok("mutation backing intact", readfile(mut_back) == b"MUT\n",
       repr(readfile(mut_back)))
    proc("rule del %s" % mut_v)
    proc("rule del %s" % mut_dir)

    # 1c. 权限跟随 backing
    pback = ROOT + "/perm_back"
    pv = ROOT + "/perm_v"
    writefile(pback, b"PERM\n")
    os.chmod(pback, 0o644)
    rule_add("%s %s" % (pv, pback))
    os.chmod(pback, 0o000)
    try:
        fd = os.open(pv, os.O_RDONLY)
        os.close(fd)
        ok("permission follows backing", False, "open unexpectedly succeeded")
    except OSError as e:
        ok("permission follows backing", e.errno in (errno.EACCES, errno.EPERM),
           "errno=%r" % e.errno)
    os.chmod(pback, 0o644)
    ok("permission restore", catpath(pv) == b"PERM\n")
    proc("rule del %s" % pv)

    # 1d. size setattr 跟随 backing
    tback = ROOT + "/trunc_back"
    tv = ROOT + "/trunc_v"
    writefile(tback, b"0123456789")
    rule_add("%s %s" % (tv, tback))
    os.truncate(tv, 3)
    ok("truncate backing", readfile(tback) == b"012" and os.stat(tv).st_size == 3,
       repr(readfile(tback)))
    proc("rule del %s" % tv)

    # 1e. metadata setattr 跟随 backing
    mback = ROOT + "/meta_back"
    mv = ROOT + "/meta_v"
    writefile(mback, b"META\n")
    os.chmod(mback, 0o644)
    rule_add("%s %s" % (mv, mback))
    os.chmod(mv, 0o600)
    ok("chmod backing", (os.stat(mback).st_mode & 0o777) == 0o600 and
       (os.stat(mv).st_mode & 0o777) == 0o600)
    os.utime(mv, (1000000000, 1000000000))
    ok("utime backing", int(os.stat(mback).st_mtime) == 1000000000 and
       int(os.stat(mv).st_mtime) == 1000000000)
    proc("rule del %s" % mv)

    # 1f. xattr 读跟随 backing（root 侧，目录也要对 root 可达）
    xdir = ROOT + "/xattr_dir"
    rootrun(["mkdir", "-p", "-m", "755", xdir])
    xback = xdir + "/xattr_back"
    xv = xdir + "/xattr_v"
    rootrun(["sh", "-c", "printf 'XATTR\\n' > %s" % shlex.quote(xback)])
    rootrun(["setfattr", "-n", "user.nmtest", "-v", "hello", xback])
    rule_add("%s %s" % (xv, xback), uid=0)
    rootrun(["setfattr", "-n", "user.nmtest", "-v", "hello", xv])
    xp = run("getfattr --only-values -n user.nmtest %s" % shlex.quote(xv))
    ok("xattr get backing", xp.returncode == 0 and xp.stdout.strip() == "hello",
       xp.stdout + xp.stderr)
    xl = run("getfattr -d %s" % shlex.quote(xv))
    ok("xattr list backing", xl.returncode == 0 and "user.nmtest" in xl.stdout,
       xl.stdout + xl.stderr)
    rootrun(["setfattr", "-n", "user.nmtest", "-v", "world", xv])
    xp = run("getfattr -n user.nmtest %s" % shlex.quote(xback))
    ok("xattr set backing", xp.returncode == 0 and "user.nmtest" in xp.stdout,
       xp.stdout + xp.stderr)
    xp = run("getfattr -n user.nmtest %s" % shlex.quote(xv))
    ok("xattr virtual read after set", xp.returncode == 0 and
       "user.nmtest" in xp.stdout, xp.stdout + xp.stderr)
    rootrun(["setfattr", "-x", "user.nmtest", xv])
    xp = run("getfattr -n user.nmtest %s" % shlex.quote(xback))
    ok("xattr remove backing",
       xp.returncode != 0 or "user.nmtest" not in xp.stdout,
       xp.stdout + xp.stderr)
    xp = run("getfattr -n user.nmtest %s" % shlex.quote(xv))
    ok("xattr virtual read after remove",
       xp.returncode != 0 or "user.nmtest" not in xp.stdout,
       xp.stdout + xp.stderr)
    if shutil.which("setfacl") and shutil.which("getfacl"):
        rootrun(["setfacl", "-m", "u:12345:r", xv])
        gp = subprocess.run(["getfacl", "-n", "-p", xback],
                            capture_output=True, text=True)
        ok("ACL set backing", gp.returncode == 0 and "12345" in gp.stdout,
           gp.stdout + gp.stderr)
        rootrun(["setfacl", "-x", "u:12345", xv])
        gp = subprocess.run(["getfacl", "-n", "-p", xback],
                            capture_output=True, text=True)
        ok("ACL remove backing", "12345" not in gp.stdout,
           gp.stdout + gp.stderr)
    proc("rule del %s" % xv)

    # 1f3. security.capability 仅允许 backing 与虚拟 inode 同 sb。
    capback = ROOT + "/cap_back"
    capv = ROOT + "/cap_v"
    writefile(capback, b"CAP\n")
    os.chmod(capback, 0o755)
    rule_add("%s %s" % (capv, capback), uid=0)
    rootrun(["setcap", "cap_net_bind_service=ep", capv])
    gp = subprocess.run(["getcap", capback], capture_output=True, text=True)
    ok("capability set backing", gp.returncode == 0 and
       "cap_net_bind_service" in gp.stdout, gp.stdout + gp.stderr)
    rootrun(["setcap", "-r", capv])
    gp = subprocess.run(["getcap", capback], capture_output=True, text=True)
    ok("capability remove backing", "cap_net_bind_service" not in gp.stdout,
       gp.stdout + gp.stderr)
    proc("rule del %s" % capv)

    # 1f4. security.selinux 走同一条 xattr 路径。
    secback = ROOT + "/sec_back"
    secv = ROOT + "/sec_v"
    writefile(secback, b"SEC\n")
    label = subprocess.run(["getfattr", "--only-values", "-n",
                            "security.selinux", secback],
                           capture_output=True, text=True)
    label_text = label.stdout.split("\x00", 1)[0].strip()
    if label.returncode == 0 and label_text:
        rule_add("%s %s" % (secv, secback), uid=0)
        run("setfattr -n security.selinux -v %s %s" %
            (shlex.quote(label_text), shlex.quote(secv)),
            check=True)
        got = subprocess.run(["getfattr", "--only-values", "-n",
                              "security.selinux", secback],
                             capture_output=True, text=True)
        got_text = got.stdout.split("\x00", 1)[0].strip()
        ok("security.selinux write backing",
           got.returncode == 0 and got_text == label_text,
           got.stdout + got.stderr)
        proc("rule del %s" % secv)
    else:
        print("SKIP security.selinux: label unavailable")

    # 1f2. 真实 target inode 的 xattr 写（规则只对 root 生效）
    rdir = ROOT + "/xreal_dir"
    rootrun(["mkdir", "-p", "-m", "755", rdir])
    xreal = rdir + "/xattr_real"
    xrback = rdir + "/xattr_real_back"
    rootrun(["sh", "-c", "printf 'REAL-XATTR\\n' > %s" % shlex.quote(xreal)])
    rootrun(["sh", "-c", "printf 'REAL-XATTR-BACK\\n' > %s" % shlex.quote(xrback)])
    rule_add("%s %s" % (xreal, xrback), uid=0)
    rootrun(["setfattr", "-n", "user.nmreal", "-v", "real", xreal])
    xp = run("getfattr -n user.nmreal %s" % shlex.quote(xrback))
    ok("xattr set real backing", xp.returncode == 0 and
       "user.nmreal" in xp.stdout, xp.stdout + xp.stderr)
    rootrun(["setfattr", "-x", "user.nmreal", xreal])
    xp = subprocess.run(["getfattr", "-n", "user.nmreal", xrback],
                        capture_output=True, text=True)
    ok("xattr remove real backing", xp.returncode != 0,
       xp.stdout + xp.stderr)
    proc("rule del %s" % xreal)

    # 1g. symlink readlink/follow
    ltarget = ROOT + "/link_target"
    lback = ROOT + "/link_back"
    lv = ROOT + "/link_v"
    writefile(ltarget, b"LINK-TARGET\n")
    os.symlink(ltarget, lback)
    rule_add("%s %s" % (lv, lback))
    ok("symlink readlink", os.readlink(lv) == ltarget,
       repr(os.readlink(lv)))
    ok("symlink follow", catpath(lv) == b"LINK-TARGET\n",
       repr(catpath(lv)))
    proc("rule del %s" % lv)

    # 1g2. 相对 backing symlink 从 backing 目录解析
    reldir = ROOT + "/rel_dir"
    os.makedirs(reldir)
    writefile(reldir + "/target", b"REL-TARGET\n")
    os.symlink("target", reldir + "/link")
    relv = ROOT + "/rel_v"
    rule_add("%s %s" % (relv, reldir + "/link"))
    ok("relative symlink readlink", os.readlink(relv) == reldir + "/target",
       repr(os.readlink(relv)))
    ok("relative symlink follow", catpath(relv) == b"REL-TARGET\n",
       repr(catpath(relv)))
    proc("rule del %s" % relv)

    # 2. hide
    realw = ROOT + "/real_white"
    writefile(realw, b"REAL-WHITE\n")
    rule_add("--whiteout %s" % realw)
    ok("hide hidden", catpath(realw) is None)
    proc("rule del %s" % realw)
    ok("hide restore", catpath(realw) == b"REAL-WHITE\n", repr(catpath(realw)))
    show("hide")

    # 3. replace 目录
    actual_dir = ROOT + "/actual_dir"
    system_dir = ROOT + "/system_dir"
    os.makedirs(actual_dir); os.makedirs(system_dir)
    writefile(actual_dir + "/a.txt", b"REPLACE-A\n")
    writefile(actual_dir + "/b.txt", b"REPLACE-B\n")
    writefile(system_dir + "/c.txt", b"ORIGINAL-C\n")
    rule_add("--opaque %s %s" % (system_dir, actual_dir))
    names = set(os.listdir(system_dir))
    ok("replace list", names == {"a.txt", "b.txt"}, str(names))
    ok("replace dynamic read", catpath(system_dir + "/a.txt") == b"REPLACE-A\n",
       repr(catpath(system_dir + "/a.txt")))
    ok("replace original hidden", not os.path.exists(system_dir + "/c.txt"))
    proc("rule del %s" % system_dir)
    ok("replace restore", catpath(system_dir + "/c.txt") == b"ORIGINAL-C\n")
    show("replace")

    # 4. 普通目录动态解析
    actual_dir2 = ROOT + "/actual_dir2"; system_dir2 = ROOT + "/system_dir2"
    os.makedirs(actual_dir2); os.makedirs(system_dir2)
    writefile(actual_dir2 + "/new.txt", b"DYNAMIC\n")
    rule_add("%s %s" % (system_dir2, actual_dir2))
    ok("dir dynamic read", catpath(system_dir2 + "/new.txt") == b"DYNAMIC\n")
    ok("dir dynamic list", "new.txt" in os.listdir(system_dir2))
    proc("rule del %s" % system_dir2)
    show("dirdyn")

    # 4b. UID 作用域目录：未命中的 UID 不能看到注入目录内容。
    uid_dir_sys = ROOT + "/uid_dir_sys"
    uid_dir_actual = ROOT + "/uid_dir_actual"
    os.makedirs(uid_dir_sys)
    os.makedirs(uid_dir_actual)
    writefile(uid_dir_sys + "/orig.txt", b"UID-ORIG\n")
    writefile(uid_dir_actual + "/injected.txt", b"UID-INJECTED\n")
    rule_add("%s %s" % (uid_dir_sys, uid_dir_actual))
    ok("uid dir termux sees injected",
       catpath(uid_dir_sys + "/injected.txt") == b"UID-INJECTED\n",
       repr(catpath(uid_dir_sys + "/injected.txt")))
    p = rootrun(["ls", "-1", uid_dir_sys], check=False)
    ok("uid dir root sees original only", p.returncode == 0 and
       p.stdout.split() == ["orig.txt"], p.stdout + p.stderr)
    p = run("cat %s" % shlex.quote(uid_dir_sys + "/injected.txt"))
    ok("uid dir root cannot read injected", p.returncode != 0,
       p.stdout + p.stderr)
    proc("rule del %s" % uid_dir_sys)

    # 5. 多 UID：规则必须显式带 --uid，未命中的 UID 看到原文件
    vb = ROOT + "/vuid"; bterm = ROOT + "/bterm"; bterm2 = ROOT + "/bterm2"
    tuid = os.getuid()
    writefile(vb, b"ORIGINAL\n")
    writefile(bterm, b"TERMUX\n")
    writefile(bterm2, b"TERMUX2\n")
    proc("rule add --uid %d %s %s" % (tuid, vb, bterm))
    ok("uid explicit rootless sees original", rootread(vb) == "ORIGINAL\n",
       repr(rootread(vb)))
    ok("uid explicit match", catpath(vb) == b"TERMUX\n", repr(catpath(vb)))
    proc("rule add --uid %d %s %s" % (tuid, vb, bterm2))
    ok("uid same target replaced", catpath(vb) == b"TERMUX2\n",
       repr(catpath(vb)))
    proc("rule del --uid %d %s" % (tuid, vb))
    ok("uid del restores original", catpath(vb) == b"ORIGINAL\n",
       repr(catpath(vb)))
    ok("uid del keeps root unchanged", rootread(vb) == "ORIGINAL\n",
       repr(rootread(vb)))
    show("uid")

    # 5b. all UID：显式 --uid all，覆盖所有 UID；单独 UID 规则可覆盖 all
    vall = ROOT + "/vall"; ball = ROOT + "/ball"; bapp = ROOT + "/ball_app"
    writefile(vall, b"ORIGINAL\n")
    writefile(ball, b"ALL\n")
    writefile(bapp, b"APP\n")
    proc("rule add --uid-range all %s %s" % (vall, ball))
    ok("uid all root", rootread(vall) == "ALL\n", repr(rootread(vall)))
    ok("uid all termux", catpath(vall) == b"ALL\n", repr(catpath(vall)))
    proc("rule add --uid %d %s %s" % (tuid, vall, bapp))
    ok("uid explicit overrides all", catpath(vall) == b"APP\n",
       repr(catpath(vall)))
    ok("uid explicit keeps root on all", rootread(vall) == "ALL\n",
       repr(rootread(vall)))
    p = proc_out("rule list")
    ok("rule list uid all", "[UID: 0-4294967295]" in p.stdout, p.stdout)
    proc("rule del --uid %d %s" % (tuid, vall))
    ok("uid del explicit keeps all", catpath(vall) == b"ALL\n",
       repr(catpath(vall)))
    proc("rule del --uid-range all %s" % vall)
    ok("uid del all restores original", catpath(vall) == b"ORIGINAL\n",
       repr(catpath(vall)))
    ok("uid del all keeps root unchanged", rootread(vall) == "ORIGINAL\n",
       repr(rootread(vall)))
    show("uidall")

    # 5c. 重叠 UID 范围：精确 UID 必须优先于范围规则，和添加顺序无关。
    vpri = ROOT + "/vpri"; bpri = ROOT + "/bpri"; bpri2 = ROOT + "/bpri2"
    writefile(vpri, b"ORIGINAL\n")
    writefile(bpri, b"RANGE\n")
    writefile(bpri2, b"EXACT\n")
    proc("rule add --uid-range 10000-99999 %s %s" % (vpri, bpri))
    proc("rule add --uid %d %s %s" % (tuid, vpri, bpri2))
    ok("uid exact overrides range", catpath(vpri) == b"EXACT\n",
       repr(catpath(vpri)))
    proc("rule del --uid %d %s" % (tuid, vpri))
    ok("uid range remains after exact delete", catpath(vpri) == b"RANGE\n",
       repr(catpath(vpri)))
    proc("rule add --uid %d %s %s" % (tuid, vpri, bpri2))
    ok("uid exact wins after range was cached", catpath(vpri) == b"EXACT\n",
       repr(catpath(vpri)))
    proc("rule del --uid %d %s" % (tuid, vpri))
    proc("rule del --uid-range 10000-99999 %s" % vpri)
    ok("uid priority cleanup", catpath(vpri) == b"ORIGINAL\n",
       repr(catpath(vpri)))

    # 6. 系统路径重定向/还原（真实 inode，只读）
    sysback = ROOT + "/sys_hosts"
    writefile(sysback, b"127.0.0.1 localhost\n::1 localhost\n")
    orig_hosts = catpath("/system/etc/hosts")
    rule_add("/system/etc/hosts %s" % sysback)
    ok("system hosts redirect", catpath("/system/etc/hosts") == readfile(sysback))
    proc("rule del --uid %d /system/etc/hosts" % TERMUX_UID)
    ok("system hosts restore", catpath("/system/etc/hosts") == orig_hosts)
    show("system")

    # 6b. 跨 sb 目录规则（ext4 /cache -> f2fs /data）
    if os.path.isdir("/cache"):
        cross_v = "/cache/nm_cross_%d" % os.getpid()
        cross_r = ROOT + "/cross_actual_dir"
        os.makedirs(cross_r)
        writefile(cross_r + "/cross.txt", b"CROSS-SB\n")
        run("mkdir -p %s" % shlex.quote(cross_v), check=True)
        run("printf 'ORIGINAL-CROSS\\n' > %s" %
            shlex.quote(cross_v + "/orig.txt"), check=True)
        try:
            rule_add("%s %s" % (cross_v, cross_r), uid=0)
            p = run("cat %s" % shlex.quote(cross_v + "/cross.txt"))
            ok("cross-sb directory read", p.returncode == 0 and
               p.stdout == "CROSS-SB\n", p.stdout + p.stderr)
            proc("rule del %s" % cross_v)
            rule_add("--opaque %s %s" % (cross_v, cross_r), uid=0)
            p = run("ls -1 %s" % shlex.quote(cross_v))
            names = set(p.stdout.split())
            ok("cross-sb replace list", names == {"cross.txt"},
               p.stdout + p.stderr)
            p = run("cat %s" % shlex.quote(cross_v + "/cross.txt"))
            ok("cross-sb replace dynamic read", p.returncode == 0 and
               p.stdout == "CROSS-SB\n", p.stdout + p.stderr)
            run("printf 'CROSS-WRITE\\n' > %s" %
                shlex.quote(cross_v + "/cross.txt"), check=True)
            ok("cross-sb write backing",
               readfile(cross_r + "/cross.txt") == b"CROSS-WRITE\n")
            run("setfattr -n user.nmcross -v cross %s" %
                shlex.quote(cross_v + "/cross.txt"), check=True)
            xp = subprocess.run(["getfattr", "--only-values", "-n",
                                 "user.nmcross", cross_r + "/cross.txt"],
                                capture_output=True, text=True)
            ok("cross-sb xattr write backing", xp.returncode == 0 and
               xp.stdout.strip() == "cross", xp.stdout + xp.stderr)
            xp = run("getfattr --only-values -n user.nmcross %s" %
                     shlex.quote(cross_v + "/cross.txt"))
            ok("cross-sb xattr virtual read", xp.returncode == 0 and
               xp.stdout.strip() == "cross", xp.stdout + xp.stderr)
            run("setfattr -x user.nmcross %s" %
                shlex.quote(cross_v + "/cross.txt"), check=True)
            xp = subprocess.run(["getfattr", "-n", "user.nmcross",
                                 cross_r + "/cross.txt"],
                                capture_output=True, text=True)
            ok("cross-sb xattr remove backing", xp.returncode != 0,
               xp.stdout + xp.stderr)
            p = run("setcap cap_net_bind_service=ep %s" %
                    shlex.quote(cross_v + "/cross.txt"))
            ok("cross-sb capability rejected", p.returncode != 0,
               p.stdout + p.stderr)
            p = run("getcap %s" % shlex.quote(cross_r + "/cross.txt"))
            ok("cross-sb capability not written",
               "cap_net_bind_service" not in p.stdout,
               p.stdout + p.stderr)
            proc("rule del %s" % cross_v)
        finally:
            if os.path.isdir(cross_v):
                run("rm -rf %s" % shlex.quote(cross_v))
    else:
        print("SKIP cross-sb: /cache missing")

    # 6c. 通过真实 ext4 system_dir 验证跨 sb 多 UID 动态子项。
    # /cache 为 0770 system:cache 且标签 cache_file；临时允许 Termux 遍历，
    # 测试后恢复 mode 和标签。
    if os.path.isdir("/cache") and os.path.exists("/system/bin/chcon"):
        cross_mu = "/cache/nm_crossmu_%d" % os.getpid()
        cross_def = ROOT + "/crossmu_def"
        cross_term = ROOT + "/crossmu_term"
        os.makedirs(cross_def)
        os.makedirs(cross_term)
        writefile(cross_def + "/a", b"CROSSMU-DEFAULT\n")
        writefile(cross_term + "/a", b"CROSSMU-TERMUX\n")
        os.chmod(cross_def + "/a", 0o644)
        os.chmod(cross_term + "/a", 0o644)
        changed = False
        try:
            p = run("chmod 771 /cache && chcon u:object_r:shell_data_file:s0 /cache")
            changed = p.returncode == 0
            if changed:
                run("mkdir -p %s && chmod 755 %s && "
                    "chcon u:object_r:shell_data_file:s0 %s" %
                    (shlex.quote(cross_mu), shlex.quote(cross_mu),
                     shlex.quote(cross_mu)), check=True)
                rule_add("%s %s" % (cross_mu, cross_def), uid=0)
                proc("rule add --uid %d %s %s" %
                     (os.getuid(), cross_mu, cross_term))
                ok("cross-sb multi-UID termux",
                   catpath(cross_mu + "/a") == b"CROSSMU-TERMUX\n",
                   repr(catpath(cross_mu + "/a")))
                ok("cross-sb multi-UID root",
                   rootread(cross_mu + "/a") == "CROSSMU-DEFAULT\n",
                   repr(rootread(cross_mu + "/a")))
                proc("rule del --uid %d %s" % (os.getuid(), cross_mu))
                ok("cross-sb root remains", rootread(cross_mu + "/a") == "CROSSMU-DEFAULT\n")
                proc("rule del --uid 0 %s" % cross_mu)
            else:
                print("SKIP cross-sb multi-UID: chmod/chcon failed")
        finally:
            run("echo 'clear all' > /proc/NullMount")
            run("chmod 770 /cache; "
                "chcon u:object_r:cache_file:s0 /cache")
            run("rm -rf %s" % shlex.quote(cross_mu))
    else:
        print("SKIP cross-sb multi-UID: prerequisites missing")

    # 7. dlopen 重定向的 .so
    so_src = ROOT + "/libnmtest.c"
    so_real = ROOT + "/libnmtest_real.so"
    so_v = ROOT + "/libnmtest.so"
    writefile(so_src, b"int nm_answer(void){return 42;}\n")
    cp = subprocess.run(["cc", "-shared", "-fPIC", "-o", so_real, so_src],
                        capture_output=True, text=True)
    if cp.returncode == 0:
        rule_add("%s %s" % (so_v, so_real))
        import ctypes
        try:
            lib = ctypes.CDLL(so_v)
            ok("dlopen/mmaps .so", lib.nm_answer() == 42)
            del lib
            import gc
            gc.collect()
        except Exception as e:
            ok("dlopen/mmaps .so", False, repr(e))
        proc("rule del %s" % so_v)
        time.sleep(0.5)
    else:
        print("SKIP dlopen: cc failed", cp.stderr.strip())
    show("dlopen")

    print("[pre-churn]", rule_count())

    # 8. synthetic inode churn
    chv = ROOT + "/churn"; chb = ROOT + "/churn_back"
    writefile(chb, b"CHURN\n")
    for i in range(30):
        rule_add("%s %s" % (chv, chb))
        if catpath(chv) != b"CHURN\n":
            ok("churn %d read" % i, False); break
        proc("rule del %s" % chv)
    else:
        ok("churn 30x", True)
    time.sleep(0.5)

    # 9. 持有重定向 fd 时卸载
    vfd = ROOT + "/vfd"; bfd = ROOT + "/bfd"
    writefile(bfd, b"FD-HOLD\n")
    rule_add("%s %s" % (vfd, bfd))
    fd = os.open(vfd, os.O_RDONLY)
    p = subprocess.Popen(["su", "-c", "%s unload NullMount" % SC],
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                         text=True, close_fds=True)
    time.sleep(1.5)
    ok("unload blocks on fd", p.poll() is None)
    ok("fd still readable while unload waits", os.read(fd, 8) == b"FD-HOLD\n")
    os.close(fd)
    try:
        out, err = p.communicate(timeout=15)
        ok("unload completes after close", p.returncode == 0,
           "rc=%s out=%r err=%r" % (p.returncode, out, err))
    except subprocess.TimeoutExpired:
        p.kill(); ok("unload completes after close", False, "timeout")

    # 10. 重载并清理
    load()
    ok("reload", version_out() == "1 0.1\n", repr(version_out()))
    proc("clear all")
    ok("clear all clears rules", rule_count() == 0, str(rule_count()))
    sopback = ROOT + "/sop_back"
    sopv = ROOT + "/sop_v"
    writefile(sopback, b"SOP-REACTIVATE\n")
    rule_add("%s %s" % (sopv, sopback))
    ok("s_op reactivates", catpath(sopv) == b"SOP-REACTIVATE\n")
    sopdelv = ROOT + "/sop_del_v"
    rule_add("%s %s" % (sopdelv, sopback))
    ok("single rule add", catpath(sopdelv) == b"SOP-REACTIVATE\n")
    proc("rule del %s" % sopdelv)
    ok("single rule del restores path", catpath(sopdelv) is None)
    proc("clear all")
    ok("clear all after reload", rule_count() == 0, str(rule_count()))

    # 11. clear scope
    strback = ROOT + "/str_back"
    strv = ROOT + "/str_v"
    writefile(strback, b"STR\n")
    rule_add("%s %s" % (strv, strback))
    ok("rule add counted", rule_count() == 1, str(rule_count()))
    proc("clear rules")
    ok("clear rule clears rules", rule_count() == 0, str(rule_count()))
    ok("clear rule restores path", catpath(strv) is None)
    unload(20)

    print("\nFAILED:", FAIL if FAIL else "none")
    return 1 if FAIL else 0

if __name__ == "__main__":
    try:
        rc = main()
    except Exception:
        traceback.print_exc()
        rc = 2
    finally:
        cleanup()
    sys.exit(rc)
