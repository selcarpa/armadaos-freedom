/*
 * init-rootfs.c -- elish (Xiaomi Pad 5 Pro, SM8250/Kona) 的 initramfs init。
 *
 * 职责：找到 rootfs，挂载它，然后 switch_root 进入 /sbin/init。
 *
 * 为什么是自制 init 而不是 dracut：
 *   这颗 SoC 的内核里 UFS 主机驱动（ufs-qcom / ufshcd-core）和 ext4 都是
 *   **内建**的（见 modules.builtin），elish 的设备树也有 UFS 主机节点
 *   ufshc@1d84000。也就是说，从内部 UFS 引导时，initramfs 不需要加载任何
 *   存储模块就能认出 rootfs 分区——这正是 dracut 在这里能提供的大部分价值。
 *   剩下的只是一次挂载 + 一次 switch_root，自制 init 更小、更可控，也不用
 *   ARM64 容器（dracut 路线保留在 build-initramfs.sh 里作为可选升级，理由
 *   是它自带 ostree 支持，将来若改用 btrfs + OSTree 部署就该换过去）。
 *
 * rootfs 定位顺序：
 *   1. 内核命令行 root= 指定的分区（PARTLABEL= / UUID= / LABEL= / 直接设备
 *      路径）。正式安装路径由安装器写 bootloader 的 BLS options，形如
 *      root=PARTLABEL=elish-armada。
 *   2. 命令行没有 root= 时，兜底扫描所有块设备分区，按 ext4 超级块里的
 *      label 匹配 ROOTFS_LABEL（默认 elish-root）。
 *
 * 兼容性：USB 引导形态（U 盘插着、rootfs 在 U 盘上）继续可用——那条路径
 * 就是"root= 没给或给的是 U 盘设备 + label 匹配"。加 elish.usb=1 会在启动
 * 时额外加载 USB PHY/dwc3 模块（elish 的 usb@a6f8800 用的是旧的
 * "qcom,dwc3" 绑定，HS PHY 匹配 qcom,usb-snps-hs-7nm-phy / snps-femto-v2，
 * 不是 qusb2；这两个模块名是 M4.2 实机调试出来的，别改）。
 *
 * switch_root 的顺序是有讲究的（v1-v3 踩过的坑）：
 *   bind mount /dev /proc /sys → chdir(/newroot) → chroot(".") → exec /sbin/init。
 *   早先用 MS_MOVE 搬挂载点，initramfs 里没有对应目录，必然失败。
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef __NR_finit_module
#define __NR_finit_module 273
#endif

#define KVER "7.2.6"

/* 兜底匹配的 ext4 label。正式安装路径由 root=PARTLABEL= 指明，不会走到这里；
 * USB 引导形态沿用 M4.2 已实机验证的 elish-root。 */
#define ROOTFS_LABEL "elish-root"

/* ext4 超级块几何：超级块在分区起始后 1024 字节处。 */
#define EXT4_SUPER_OFFSET 1024
#define EXT4_LABEL_OFFSET 0x78
#define EXT4_UUID_OFFSET 0x68
#define EXT4_MAGIC_OFFSET 0x38
#define EXT4_MAGIC 0xEF53

#define WAIT_SECONDS 90

static int console_fd = -1;

static void logmsg(const char *text)
{
    int fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        dprintf(fd, "ARMADA-ROOTFS: %s\n", text);
        close(fd);
    }
    if (console_fd >= 0)
        dprintf(console_fd, "ARMADA-ROOTFS: %s\n", text);
    else
        dprintf(1, "ARMADA-ROOTFS: %s\n", text);
}

static void log_errno(const char *what)
{
    char buf[256];

    snprintf(buf, sizeof(buf), "%s: %s", what, strerror(errno));
    logmsg(buf);
}

/* ------------------------------------------------------------------ */
/* 内核命令行                                                        */
/* ------------------------------------------------------------------ */

/* 从 /proc/cmdline 里取 "key=" 的值。返回 0 表示找到。 */
static int cmdline_value(const char *key, char *out, size_t out_size)
{
    FILE *f = fopen("/proc/cmdline", "r");
    char line[2048];
    const char *p;
    size_t key_len = strlen(key);
    size_t n = 0;

    if (!f)
        return 0;
    if (!fgets(line, sizeof(line), f)) {
        fclose(f);
        return 0;
    }
    fclose(f);

    p = line;
    while (*p) {
        while (*p == ' ')
            p++;
        if (strncmp(p, key, key_len) == 0 && p[key_len] == '=') {
            p += key_len + 1;
            while (*p && *p != ' ' && *p != '\n' && n + 1 < out_size)
                out[n++] = *p++;
            out[n] = '\0';
            return n > 0;
        }
        while (*p && *p != ' ')
            p++;
    }
    return 0;
}

/* 命令行里有没有某个裸开关（如 elish.usb）。 */
static int cmdline_flag(const char *flag)
{
    FILE *f = fopen("/proc/cmdline", "r");
    char line[2048];
    char *token;
    char *save = NULL;
    int found = 0;

    if (!f)
        return 0;
    if (!fgets(line, sizeof(line), f)) {
        fclose(f);
        return 0;
    }
    fclose(f);

    for (token = strtok_r(line, " \t\n", &save); token;
         token = strtok_r(NULL, " \t\n", &save)) {
        if (strcmp(token, flag) == 0) {
            found = 1;
            break;
        }
    }
    return found;
}

/* ------------------------------------------------------------------ */
/* 块设备枚举                                                        */
/* ------------------------------------------------------------------ */

struct block_dev {
    char name[64];   /* 例如 sda1 */
    char dev[80];    /* 例如 /dev/sda1 */
    char partlabel[64];
    char partuuid[64];
};

/* 从 /sys/class/block/<name>/uevent 里取 PARTLABEL= / PARTUUID=。 */
static void read_sysfs_labels(struct block_dev *bd)
{
    char path[160];
    FILE *f;
    char line[512];
    const char *value;
    size_t value_len;

    bd->partlabel[0] = '\0';
    bd->partuuid[0] = '\0';

    snprintf(path, sizeof(path), "/sys/class/block/%s/uevent", bd->name);
    f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        if (strncmp(line, "PARTLABEL=", 10) == 0) {
            value = line + 10;
            value_len = strcspn(value, "\n");
            if (value_len >= sizeof(bd->partlabel))
                value_len = sizeof(bd->partlabel) - 1;
            memcpy(bd->partlabel, value, value_len);
            bd->partlabel[value_len] = '\0';
        } else if (strncmp(line, "PARTUUID=", 9) == 0) {
            value = line + 9;
            value_len = strcspn(value, "\n");
            if (value_len >= sizeof(bd->partuuid))
                value_len = sizeof(bd->partuuid) - 1;
            memcpy(bd->partuuid, value, value_len);
            bd->partuuid[value_len] = '\0';
        }
    }
    fclose(f);
}

/*
 * 枚举所有分区设备。内部 UFS 与 USB 挂盘在 Linux 里都叫 sd*（M4.2 的
 * 教训：不能按设备名区分，只能按分区标识区分），所以这里把两类都收进来，
 * 由匹配条件决定用哪个。
 */
static int enumerate_block_devices(struct block_dev *out, int max)
{
    DIR *d = opendir("/sys/class/block");
    struct dirent *de;
    int count = 0;

    if (!d)
        return 0;
    while ((de = readdir(d)) != NULL && count < max) {
        const char *name = de->d_name;
        size_t len = strlen(name);
        struct stat st;

        if (name[0] == '.')
            continue;
        /* 只看分区（名字以数字结尾）和整盘（sdX / nvme0n1 / mmcblk0）。 */
        if (len < 3)
            continue;
        if (!(strncmp(name, "sd", 2) == 0 ||
              strncmp(name, "nvme", 4) == 0 ||
              strncmp(name, "mmcblk", 6) == 0))
            continue;
        if (name[len - 1] >= '0' && name[len - 1] <= '9') {
            /* 整盘（sdX、nvme0n1）不算分区。 */
            int only_digits = 1;
            size_t i;
            for (i = 2; i < len; i++) {
                if (name[i] < '0' || name[i] > '9') {
                    only_digits = 0;
                    break;
                }
            }
            if (only_digits)
                continue;
        }

        memcpy(out[count].dev, "/dev/", 5);
        memcpy(out[count].dev + 5, name, len + 1);
        if (stat(out[count].dev, &st) != 0 || !S_ISBLK(st.st_mode))
            continue;

        memcpy(out[count].name, name, len + 1);
        read_sysfs_labels(&out[count]);
        count++;
    }
    closedir(d);
    return count;
}

/* ------------------------------------------------------------------ */
/* ext4 超级块读取                                                  */
/* ------------------------------------------------------------------ */

/* 读 ext4 的 label（16 字节，不是 NUL 结尾）。 */
static int read_ext4_label(const char *dev, char *out, size_t out_size)
{
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    char buf[17];
    ssize_t n;

    if (fd < 0)
        return -1;
    n = pread(fd, buf, sizeof(buf), EXT4_SUPER_OFFSET + EXT4_LABEL_OFFSET);
    close(fd);
    if (n < 16)
        return -1;
    buf[16] = '\0';
    snprintf(out, out_size, "%s", buf);
    return 0;
}

/* 读 ext4 的 filesystem UUID（16 字节二进制），转成 8-4-4-4-12 文本。 */
static int read_ext4_uuid(const char *dev, char *out, size_t out_size)
{
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    unsigned char raw[16];
    ssize_t n;

    if (fd < 0)
        return -1;
    n = pread(fd, raw, sizeof(raw), EXT4_SUPER_OFFSET + EXT4_UUID_OFFSET);
    close(fd);
    if (n < 16)
        return -1;
    snprintf(out, out_size,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7],
             raw[8], raw[9], raw[10], raw[11], raw[12], raw[13], raw[14], raw[15]);
    return 0;
}

/* 是不是 ext4（超级块魔数）。 */
static int is_ext4(const char *dev)
{
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    unsigned short magic = 0;
    ssize_t n;

    if (fd < 0)
        return 0;
    n = pread(fd, &magic, sizeof(magic),
              EXT4_SUPER_OFFSET + EXT4_MAGIC_OFFSET);
    close(fd);
    return n == (ssize_t)sizeof(magic) && magic == EXT4_MAGIC;
}

/* ------------------------------------------------------------------ */
/* 挂载与 switch_root                                               */
/* ------------------------------------------------------------------ */

static int mkdir_p(const char *path)
{
    char tmp[256];
    size_t len = strlen(path);
    size_t i;

    if (len == 0 || len >= sizeof(tmp))
        return -1;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (i = 1; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
                return -1;
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
        return -1;
    return 0;
}

/* 挂上并确认里面有 init。成功返回 0。 */
static int try_mount(const char *dev, const char *fstype)
{
    if (access(dev, F_OK) != 0)
        return -1;
    /* 挂之前先确认是 ext4：M4.2 踩过内部 UFS 与 USB 盘都叫 sd* 的坑，
     * 挂错分区会让 switch_root 进到一个没有 init 的系统里。 */
    if (strcmp(fstype, "ext4") == 0 && !is_ext4(dev))
        return -1;
    if (mount(dev, "/newroot", fstype, 0, "") != 0)
        return -1;
    if (access("/newroot/sbin/init", F_OK) == 0)
        return 0;
    umount("/newroot");
    return -1;
}

static int mount_rootfs(const char *dev, const char *fstype, const char *how)
{
    char buf[256];

    if (try_mount(dev, fstype) != 0)
        return -1;
    snprintf(buf, sizeof(buf), "mounted root %s (%s, %s)", dev, fstype, how);
    logmsg(buf);
    return 0;
}

/* 按内核命令行的 root= 找 rootfs。 */
static int find_root_from_cmdline(const char *fstype)
{
    char spec[128];
    char buf[256];
    struct block_dev devs[128];
    int count;
    int i;

    if (!cmdline_value("root=", spec, sizeof(spec)))
        return -1;

    if (strncmp(spec, "PARTLABEL=", 10) == 0) {
        const char *want = spec + 10;
        count = enumerate_block_devices(devs, 128);
        for (i = 0; i < count; i++) {
            if (devs[i].partlabel[0] == '\0')
                continue;
            if (strcmp(devs[i].partlabel, want) != 0)
                continue;
            snprintf(buf, sizeof(buf), "root=PARTLABEL=%s -> %s", want,
                     devs[i].dev);
            logmsg(buf);
            if (mount_rootfs(devs[i].dev, fstype, "PARTLABEL") == 0)
                return 0;
        }
        snprintf(buf, sizeof(buf), "no partition with PARTLABEL=%s", want);
        logmsg(buf);
        return -1;
    }

    if (strncmp(spec, "UUID=", 5) == 0) {
        const char *want = spec + 5;
        char uuid[40];
        count = enumerate_block_devices(devs, 128);
        for (i = 0; i < count; i++) {
            if (read_ext4_uuid(devs[i].dev, uuid, sizeof(uuid)) != 0)
                continue;
            if (strcmp(uuid, want) != 0)
                continue;
            snprintf(buf, sizeof(buf), "root=UUID=%s -> %s", want, devs[i].dev);
            logmsg(buf);
            if (mount_rootfs(devs[i].dev, fstype, "UUID") == 0)
                return 0;
        }
        snprintf(buf, sizeof(buf), "no ext4 partition with UUID=%s", want);
        logmsg(buf);
        return -1;
    }

    if (strncmp(spec, "LABEL=", 6) == 0) {
        const char *want = spec + 6;
        char label[64];
        count = enumerate_block_devices(devs, 128);
        for (i = 0; i < count; i++) {
            if (read_ext4_label(devs[i].dev, label, sizeof(label)) != 0)
                continue;
            if (strcmp(label, want) != 0)
                continue;
            snprintf(buf, sizeof(buf), "root=LABEL=%s -> %s", want, devs[i].dev);
            logmsg(buf);
            if (mount_rootfs(devs[i].dev, fstype, "LABEL") == 0)
                return 0;
        }
        snprintf(buf, sizeof(buf), "no ext4 partition with LABEL=%s", want);
        logmsg(buf);
        return -1;
    }

    /* 直接的设备路径。 */
    if (spec[0] == '/') {
        snprintf(buf, sizeof(buf), "root=%s (device path)", spec);
        logmsg(buf);
        return mount_rootfs(spec, fstype, "device");
    }

    snprintf(buf, sizeof(buf), "unsupported root= spec: %s", spec);
    logmsg(buf);
    return -1;
}

/* 兜底：按 ext4 label 扫全盘分区。 */
static int find_root_by_label(const char *want, const char *fstype)
{
    struct block_dev devs[128];
    char label[64];
    char buf[256];
    int count = enumerate_block_devices(devs, 128);
    int i;

    for (i = 0; i < count; i++) {
        if (read_ext4_label(devs[i].dev, label, sizeof(label)) != 0)
            continue;
        if (strcmp(label, want) != 0)
            continue;
        snprintf(buf, sizeof(buf), "label %s -> %s", want, devs[i].dev);
        logmsg(buf);
        if (mount_rootfs(devs[i].dev, fstype, "label") == 0)
            return 0;
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* USB（可选，USB 引导形态）                                        */
/* ------------------------------------------------------------------ */

static int load_module(const char *path)
{
    int fd;
    long ret;
    char buf[256];

    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(buf, sizeof(buf), "open module %s failed", path);
        log_errno(buf);
        return -1;
    }
    errno = 0;
    ret = syscall(__NR_finit_module, fd, "", 0);
    close(fd);
    if (ret == 0) {
        snprintf(buf, sizeof(buf), "loaded %s", path);
        logmsg(buf);
        return 0;
    }
    if (errno == EEXIST) {
        snprintf(buf, sizeof(buf), "module already loaded: %s", path);
        logmsg(buf);
        return 0;
    }
    snprintf(buf, sizeof(buf), "finit_module %s failed", path);
    log_errno(buf);
    return -1;
}

static void load_usb_stack(void)
{
    /* elish 的 usb@a6f8800 用旧的 "qcom,dwc3" 绑定（需要 dwc3-qcom-legacy）；
     * HS PHY 是 qcom,usb-snps-hs-7nm-phy（snps-femto-v2），不是 qusb2。
     * 这两个模块名是 M4.2 实机调试出来的。 */
    load_module("/lib/modules/" KVER "/kernel/drivers/phy/qualcomm/phy-qcom-snps-femto-v2.ko");
    load_module("/lib/modules/" KVER "/kernel/drivers/usb/dwc3/dwc3-qcom-legacy.ko");
    load_module("/lib/modules/" KVER "/kernel/drivers/usb/dwc3/dwc3-qcom.ko");
}

/* ------------------------------------------------------------------ */
/* main                                                              */
/* ------------------------------------------------------------------ */

static void log_block_devices(void)
{
    struct block_dev devs[128];
    char buf[256];
    int count = enumerate_block_devices(devs, 128);
    int i;

    snprintf(buf, sizeof(buf), "block devices=%d", count);
    logmsg(buf);
    for (i = 0; i < count && i < 40; i++) {
        char label[64] = "";
        if (read_ext4_label(devs[i].dev, label, sizeof(label)) != 0)
            label[0] = '\0';
        snprintf(buf, sizeof(buf), "  %s partlabel=%s ext4label=%s",
                 devs[i].dev,
                 devs[i].partlabel[0] ? devs[i].partlabel : "-",
                 label[0] ? label : "-");
        logmsg(buf);
    }
}

int main(void)
{
    char buf[256];
    char fstype[32] = "ext4";
    char *argv[] = { "init", NULL };
    char *envp[] = {
        "HOME=/", "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "TERM=linux", "LANG=C", NULL
    };
    int elapsed;
    int want_usb;

    mkdir("/dev", 0755);
    mkdir("/proc", 0755);
    mkdir("/sys", 0755);
    mkdir("/newroot", 0755);

    console_fd = open("/dev/console", O_WRONLY | O_CLOEXEC);
    if (mount("devtmpfs", "/dev", "devtmpfs", 0, "mode=0755") != 0)
        log_errno("mount devtmpfs");
    if (mount("proc", "/proc", "proc", 0, "") != 0)
        log_errno("mount proc");
    if (mount("sysfs", "/sys", "sysfs", 0, "") != 0)
        log_errno("mount sysfs");
    if (console_fd < 0)
        console_fd = open("/dev/console", O_WRONLY | O_CLOEXEC);

    logmsg("init started");

    if (cmdline_value("rootfstype=", fstype, sizeof(fstype)) && fstype[0] == '\0')
        snprintf(fstype, sizeof(fstype), "ext4");

    want_usb = cmdline_flag("elish.usb");
    if (want_usb) {
        logmsg("elish.usb=1: loading the USB PHY/dwc3 stack");
        load_usb_stack();
    }

    for (elapsed = 0; elapsed < WAIT_SECONDS; elapsed++) {
        if (find_root_from_cmdline(fstype) == 0)
            break;
        if (find_root_by_label(ROOTFS_LABEL, fstype) == 0)
            break;
        if (elapsed % 5 == 0) {
            snprintf(buf, sizeof(buf),
                     "waiting for rootfs (rootfstype=%s, %ds)", fstype, elapsed);
            logmsg(buf);
        }
        if (elapsed == 0 || elapsed == 15)
            log_block_devices();
        sleep(1);
    }

    if (access("/newroot/sbin/init", F_OK) != 0) {
        logmsg("no rootfs found; sleeping");
        for (;;)
            sleep(60);
    }

    /* rootfs 镜像可能没有空的挂载点目录，别依赖它。 */
    mkdir_p("/newroot/dev");
    mkdir_p("/newroot/proc");
    mkdir_p("/newroot/sys");
    mkdir_p("/newroot/run");

    if (mount("/dev", "/newroot/dev", NULL, MS_BIND | MS_REC, NULL) == 0)
        logmsg("bind-mounted /dev");
    else
        log_errno("bind /dev");
    if (mount("/proc", "/newroot/proc", NULL, MS_BIND | MS_REC, NULL) == 0)
        logmsg("bind-mounted /proc");
    else
        log_errno("bind /proc");
    if (mount("/sys", "/newroot/sys", NULL, MS_BIND | MS_REC, NULL) == 0)
        logmsg("bind-mounted /sys");
    else
        log_errno("bind /sys");

    /* switch_root：chdir 到挂载点，chroot(".")，再 exec。顺序不能换。 */
    if (chdir("/newroot") != 0) {
        log_errno("chdir /newroot");
        for (;;)
            sleep(60);
    }
    if (chroot(".") != 0 || chdir("/") != 0) {
        log_errno("chroot");
        for (;;)
            sleep(60);
    }

    logmsg("exec /sbin/init");
    execve("/sbin/init", argv, envp);
    log_errno("exec /sbin/init");
    execve("/usr/lib/systemd/systemd", argv, envp);
    log_errno("exec systemd");
    for (;;)
        sleep(60);
}
