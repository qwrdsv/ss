#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/mount.h>
#include <sys/sysmacros.h>
#include <linux/netlink.h>

static int uevent_init(void) {                              /* 1. 订阅内核热插拔事件 */
    struct sockaddr_nl sa = { .nl_family = AF_NETLINK, .nl_groups = 1 };
    struct timeval tv = { .tv_sec = 1 };
    int fd = socket(AF_NETLINK, SOCK_DGRAM, NETLINK_KOBJECT_UEVENT);
    if (fd < 0 || bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    return fd;
}
static void parse_uevent(char *b, ssize_t n, char **a, char **dev, char **type, char **path) {
    for (ssize_t i = 0; i < n; i += strlen(b + i) + 1) {    /* 以 '\0' 分隔的 KEY=VALUE */
        if      (!strncmp(b + i, "ACTION=",  7)) *a    = b + i + 7;
        else if (!strncmp(b + i, "DEVNAME=", 8)) *dev  = b + i + 8;
        else if (!strncmp(b + i, "DEVTYPE=", 8)) *type = b + i + 8;
        else if (!strncmp(b + i, "DEVPATH=", 8)) *path = b + i + 8;
    }
}
static int dev_mounted(dev_t dev, char *mnt) {              /* 2. 对比 /proc/self/mountinfo 第 3 列 */
    FILE *f = fopen("/proc/self/mountinfo", "r"); if (!f) return 0;
    char line[1024]; int found = 0, maj, min;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "%*d %*d %d:%d %*s %255s", &maj, &min, mnt) == 3 && makedev(maj, min) == dev) { found = 1; break; }
    fclose(f); return found;
}
static int copy_file(const char *src, const char *dst) {    /* 5/6. 两个方向通用 */
    int in = open(src, O_RDONLY | O_CLOEXEC), out = -1, ret = -1;
    struct stat st; struct statvfs vfs; char buf[256 * 1024]; ssize_t r, w; off_t total = 0;
    if (in < 0 || fstat(in, &st) < 0) goto out;
    if ((out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644)) < 0 || fstatvfs(out, &vfs) < 0) goto out;
    if ((off_t)vfs.f_bavail * vfs.f_frsize < st.st_size + (1 << 20)) { errno = ENOSPC; goto out; }
    for (;;) {
        if ((r = read(in, buf, sizeof buf)) < 0) { if (errno == EINTR) continue; goto out; }
        if (r == 0) break;
        for (ssize_t off = 0; off < r; ) {                  /* write 可能短写，循环写完 */
            if ((w = write(out, buf + off, r - off)) < 0) { if (errno == EINTR) continue; goto out; }
            off += w;
        }
        total += r;
    }
    if (fsync(out) == 0) { if (total == st.st_size) ret = 0; else errno = EIO; }
out:
    if (in >= 0) close(in); if (out >= 0) close(out); return ret;
}
int main(void) {
    int nl = uevent_init(); if (nl < 0) { perror("uevent"); return 1; }
    char buf[8192], mnt[256] = "", cur[64] = "", node[80];
    for (;;) {
        ssize_t n = recv(nl, buf, sizeof buf, 0);           /* 阻塞最多 1 s */
        if (n < 0) { if (errno == EINTR || errno == EAGAIN || errno == ENOBUFS) continue; break; }
        char *a = NULL, *dev = NULL, *type = NULL, *path = NULL;
        parse_uevent(buf, n, &a, &dev, &type, &path);
        if (!a || !dev || !type || !path || !strstr(path, "/usb")) continue;
        snprintf(node, sizeof node, "/dev/%s", dev);

        if (!strcmp(a, "add") && !strcmp(type, "partition")) {
            struct stat st; int i;
            for (i = 0; i < 50 && access(node, F_OK) < 0; i++) usleep(100 * 1000);   /* 等节点就绪 */
            if (i == 50 || stat(node, &st) < 0) continue;
            if (!dev_mounted(st.st_rdev, mnt)) {                                      /* 未挂载则挂载 */
                mkdir("/mnt/udisk", 0755);
                /* fstype 来自 blkid；NTFS 读写改为 posix_spawn 调 /bin/mount -t ntfs-3g */
                if (mount(node, "/mnt/udisk", "vfat", MS_NOSUID | MS_NODEV | MS_NOEXEC,
                          "iocharset=utf8,shortname=mixed,umask=022,flush") < 0) { perror("mount"); continue; }
                snprintf(mnt, sizeof mnt, "/mnt/udisk"); snprintf(cur, sizeof cur, "%s", dev);
            }
            if (copy_file("/mnt/udisk/a.txt", "/data/a.txt") ||      /* U 盘 → 本地 */
                copy_file("/data/b.bin", "/mnt/udisk/b.bin")) perror("copy");   /* 本地 → U 盘 */
            int dfd = open(mnt, O_RDONLY | O_DIRECTORY); if (dfd >= 0) { syncfs(dfd); close(dfd); }
            if (umount(mnt) < 0) perror("umount");
        } else if (!strcmp(a, "remove") && cur[0] && !strncmp(dev, cur, strlen(dev))) {
            umount2(mnt, MNT_DETACH);                     /* 拔出：立即卸载，未 fsync 的数据会丢 */
        }
    }
    close(nl); return 0;fhjksdjkfhskdhfghfggdfgdfgdfg
}


