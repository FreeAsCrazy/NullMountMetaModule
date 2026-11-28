/*
 * SuperCall - minimal APatch KPM load/unload helper.
 *
 * Usage:
 *   supercall load <module.kpm> [args]
 *   supercall unload <module.kpm|module-name>
 *
 * APatch's LKM authenticates supercalls by the caller's real UID.  A plain
 * root shell is not the manager, so after reading anything it needs, this
 * helper switches its real UID to the APatch manager UID while keeping the
 * effective UID at 0 for the kernel's file open.
 */
#define _GNU_SOURCE

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef __NR_supercall
#define __NR_supercall 45
#endif

#define SUPERCALL_HELLO          0x1000
#define SUPERCALL_KPM_LOAD       0x1020
#define SUPERCALL_KPM_UNLOAD     0x1021
#define SUPERCALL_HELLO_MAGIC    0x11581158
#define KPM_LOAD_RESULT_MAGIC    0x4b504d52
#define KPM_LOAD_MESSAGE_LEN     160
#define KPM_NAME_LEN             32

#define APATCH_PACKAGE           "me.bmax.apatch"

struct kpm_load_result {
    unsigned int magic;
    unsigned int size;
    int code;
    char message[KPM_LOAD_MESSAGE_LEN];
};

static const char *superkey = "su";

static long sc(long cmd, long a1, long a2, long a3)
{
    return syscall(__NR_supercall, superkey, cmd, a1, a2, a3);
}

static void print_sc_error(const char *what, long ret)
{
    if (ret == -1)
        fprintf(stderr, "%s: %s\n", what, strerror(errno));
    else
        fprintf(stderr, "%s: error %ld\n", what, ret);
}

static int parse_uid(const char *s, uid_t *out)
{
    char *end = NULL;
    unsigned long value;

    if (!s || !*s || *s == '-')
        return -1;

    errno = 0;
    value = strtoul(s, &end, 10);
    if (errno || !end || *end || value == 0 || value > 0xffffffffUL)
        return -1;

    *out = (uid_t)value;
    return 0;
}

static int manager_uid_from_packages(uid_t *out)
{
    FILE *fp;
    char line[512];
    char pkg[256];
    unsigned int uid;

    fp = fopen("/data/system/packages.list", "r");
    if (!fp)
        return -1;

    while (fgets(line, sizeof(line), fp)) {
        if (sscanf(line, "%255s %u", pkg, &uid) == 2 &&
            strcmp(pkg, APATCH_PACKAGE) == 0) {
            fclose(fp);
            *out = (uid_t)uid;
            return 0;
        }
    }

    fclose(fp);
    return -1;
}

static int manager_uid_from_data_dir(uid_t *out)
{
    const char *paths[] = {
        "/data/user/0/" APATCH_PACKAGE,
        "/data/data/" APATCH_PACKAGE,
    };
    struct stat st;
    size_t i;

    for (i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        if (stat(paths[i], &st) == 0) {
            *out = st.st_uid;
            return 0;
        }
    }
    return -1;
}

static int resolve_manager_uid(uid_t *out)
{
    if (parse_uid(getenv("SUPERCALL_MANAGER_UID"), out) == 0)
        return 0;
    if (manager_uid_from_packages(out) == 0)
        return 0;
    return manager_uid_from_data_dir(out);
}

static int valid_name_char(unsigned char c)
{
    return isalnum(c) || c == '_' || c == '-' || c == '.';
}

/*
 * The KPM name lives in the ELF .kpm.info section as "name=...".  Searching
 * the whole file avoids pulling an ELF parser into this tiny helper.
 */
static int module_name_from_file(const char *path, char *out, size_t outlen)
{
    FILE *fp;
    long size;
    char *buf;
    size_t len;
    size_t i;

    if (outlen == 0)
        return -1;

    fp = fopen(path, "rb");
    if (!fp)
        return -1;

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    size = ftell(fp);
    if (size <= 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return -1;
    }

    buf = malloc((size_t)size);
    if (!buf) {
        fclose(fp);
        return -1;
    }

    len = fread(buf, 1, (size_t)size, fp);
    fclose(fp);
    if (len != (size_t)size) {
        free(buf);
        return -1;
    }

    for (i = 0; i + 5 <= len; i++) {
        size_t j;
        size_t n = 0;

        if (memcmp(buf + i, "name=", 5) != 0)
            continue;

        j = i + 5;
        while (j + n < len && buf[j + n] && valid_name_char((unsigned char)buf[j + n]))
            n++;

        if (n > 0 && n < outlen && n < KPM_NAME_LEN) {
            memcpy(out, buf + j, n);
            out[n] = '\0';
            free(buf);
            return 0;
        }
    }

    free(buf);
    return -1;
}

static int resolve_module_name(const char *arg, char *out, size_t outlen)
{
    struct stat st;

    if (stat(arg, &st) == 0 && S_ISREG(st.st_mode) &&
        module_name_from_file(arg, out, outlen) == 0)
        return 0;

    if (strlen(arg) >= outlen || strlen(arg) >= KPM_NAME_LEN)
        return -1;

    strcpy(out, arg);
    return 0;
}

static int become_manager(uid_t manager)
{
    if (getuid() == manager)
        return 0;

    if (geteuid() != 0) {
        fprintf(stderr, "run as root (or as the APatch manager)\n");
        return -1;
    }

    if (setresuid(manager, 0, 0) != 0) {
        fprintf(stderr, "setresuid(%u): %s\n", (unsigned int)manager,
                strerror(errno));
        return -1;
    }

    return 0;
}

static int check_hello(void)
{
    long ret = sc(SUPERCALL_HELLO, 0, 0, 0);

    if (ret == SUPERCALL_HELLO_MAGIC)
        return 0;

    if (ret == -1)
        fprintf(stderr, "KernelPatch is not available: %s\n", strerror(errno));
    else
        fprintf(stderr, "KernelPatch is not available: 0x%lx\n", (unsigned long)ret);
    return -1;
}

static int do_load(int argc, char **argv)
{
    struct kpm_load_result result;
    const char *args;
    long ret;

    if (argc < 3 || argc > 4) {
        fprintf(stderr, "usage: %s load <module.kpm> [args]\n", argv[0]);
        return 1;
    }

    args = argc == 4 ? argv[3] : "";
    memset(&result, 0, sizeof(result));
    result.magic = KPM_LOAD_RESULT_MAGIC;
    result.size = sizeof(result);

    ret = sc(SUPERCALL_KPM_LOAD, (long)argv[2], (long)args, (long)&result);
    if (ret != 0) {
        if (result.magic == KPM_LOAD_RESULT_MAGIC && result.message[0])
            fprintf(stderr, "load failed: %s\n", result.message);
        else
            print_sc_error("load failed", ret);
        return 1;
    }

    if (result.magic == KPM_LOAD_RESULT_MAGIC && result.message[0])
        puts(result.message);
    else
        puts("module loaded");
    return 0;
}

static int do_unload(int argc, char **argv)
{
    char name[KPM_NAME_LEN];
    long ret;

    if (argc != 3) {
        fprintf(stderr, "usage: %s unload <module.kpm|module-name>\n", argv[0]);
        return 1;
    }

    if (resolve_module_name(argv[2], name, sizeof(name)) != 0) {
        fprintf(stderr, "invalid module name: %s\n", argv[2]);
        return 1;
    }

    ret = sc(SUPERCALL_KPM_UNLOAD, (long)name, 0, 0);
    if (ret != 0) {
        print_sc_error("unload failed", ret);
        return 1;
    }

    printf("module %s unloaded\n", name);
    return 0;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "usage:\n"
            "  %s load <module.kpm> [args]\n"
            "  %s unload <module.kpm|module-name>\n",
            prog, prog);
}

int main(int argc, char **argv)
{
    const char *env_key;
    uid_t manager;
    int ret;

    if (argc < 2) {
        usage(argv[0]);
        return 1;
    }

    env_key = getenv("SUPERCALL_KEY");
    if (env_key && *env_key)
        superkey = env_key;

    if (resolve_manager_uid(&manager) != 0) {
        fprintf(stderr, "APatch manager UID not found (set SUPERCALL_MANAGER_UID)\n");
        return 1;
    }

    if (become_manager(manager) != 0)
        return 1;

    if (check_hello() != 0)
        return 1;

    if (strcmp(argv[1], "load") == 0) {
        ret = do_load(argc, argv);
    } else if (strcmp(argv[1], "unload") == 0) {
        ret = do_unload(argc, argv);
    } else {
        usage(argv[0]);
        ret = 1;
    }

    return ret;
}
