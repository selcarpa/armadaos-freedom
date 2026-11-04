/*
 * elish M3 touch test init.
 *
 * Enumerates /dev/input/event*, logs each device's name and ABS ranges, then
 * draws every active touch/pen contact on the framebuffer and prints the raw
 * coordinates, pressure, tilt and stylus buttons.  Used to validate the
 * Novatek NVT SPI driver and to derive the desktop calibration matrix without
 * a full rootfs.
 *
 * Boot args: armada.reboot_after=<seconds> reboots automatically.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAX_DEV 8
#define MAX_SLOT 10

struct slot {
    int active;
    int x, y, pressure;
    int draw_x, draw_y;
};

struct device {
    int fd;
    char name[128];
    int is_pen;
    int has_mt;
    int min_x, max_x, min_y, max_y;
    int min_p, max_p;
    int cur_slot;
    struct slot slots[MAX_SLOT];
    int pen_x, pen_y, pen_pressure, pen_tilt_x, pen_tilt_y, pen_distance;
    int pen_active;
    int stylus, stylus2;
};

static int kmsg = -1;
static int console = -1;
static uint8_t *fb;
static struct fb_var_screeninfo var;
static struct fb_fix_screeninfo fix;
static size_t fb_len;
static int fb_bpp;
static int status_count;
static int status_pen;
static unsigned status_events;

static void logf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0)
        return;
    if (kmsg >= 0)
        (void)write(kmsg, buf, (size_t)n);
    if (console >= 0)
        (void)write(console, buf, (size_t)n);
    (void)write(1, buf, (size_t)n);
}

static void mount_one(const char *src, const char *dst, const char *type)
{
    mkdir(dst, 0755);
    (void)mount(src, dst, type, 0, NULL);
}

static void put_pixel(int x, int y, uint32_t color)
{
    if (x < 0 || y < 0 || x >= (int)var.xres || y >= (int)var.yres)
        return;
    if (fb_bpp == 32)
        *(uint32_t *)(fb + (size_t)y * fix.line_length + (size_t)x * 4) = color;
    else if (fb_bpp == 16)
        *(uint16_t *)(fb + (size_t)y * fix.line_length + (size_t)x * 2) =
            (uint16_t)(((color >> 19) & 0x1f) << 11 |
                       ((color >> 10) & 0x3f) << 5 |
                       ((color >> 3) & 0x1f));
}

static void fill_rect(int x0, int y0, int w, int h, uint32_t color)
{
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            put_pixel(x, y, color);
}

static void draw_cross(int x, int y, uint32_t color)
{
    fill_rect(x - 10, y - 1, 21, 3, color);
    fill_rect(x - 1, y - 10, 3, 21, color);
    fill_rect(x - 3, y - 3, 7, 7, color);
}

static void clear_point(int x, int y)
{
    fill_rect(x - 11, y - 11, 23, 23, 0x00202020);
}

static int open_fb(void)
{
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        fd = open("/dev/graphics/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0 ||
        ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0) {
        close(fd);
        return -1;
    }
    fb_bpp = (int)var.bits_per_pixel;
    fb_len = (size_t)fix.line_length * var.yres;
    fb = mmap(NULL, fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED) {
        close(fd);
        fb = NULL;
        return -1;
    }
    logf("TOUCHTEST: fb %ux%u bpp=%d stride=%u\n", var.xres, var.yres,
         fb_bpp, fix.line_length);
    return 0;
}

/* Clear the canvas only when a touch device exists; otherwise the kernel's
 * probe log stays on screen for diagnosis. */
static void start_canvas(void)
{
    fill_rect(0, 0, var.xres, var.yres, 0x00202020);
    for (int i = 0; i < (int)var.xres; i += 64) {
        put_pixel(i, 0, 0x00ffffff);
        put_pixel(i, var.yres - 1, 0x00ffffff);
    }
    for (int i = 0; i < (int)var.yres; i += 64) {
        put_pixel(0, i, 0x00ffffff);
        put_pixel(var.xres - 1, i, 0x00ffffff);
    }
}

static void draw_status(void)
{
    /* Bottom strip so the device summary printed above stays readable.
     * Magenta = init executed, green/red = touch device present, yellow =
     * device count, cyan = pen, white = SYN_REPORT counter (events). */
    int y = (int)var.yres - 120;

    fill_rect(0, y, 260, 24, 0x00ff00ff);
    fill_rect(8, y + 32, 72, 72, status_count ? 0x0000ff00 : 0x00ff0000);
    for (int i = 0; i < status_count && i < 8; i++)
        fill_rect(92 + i * 28, y + 32, 24, 24, 0x00ffff00);
    if (status_pen)
        fill_rect(92, y + 64, 24, 24, 0x0000ffff);
    for (unsigned i = 0; i < (status_events % 8U); i++)
        fill_rect(92 + (int)i * 28, y + 96, 24, 24, 0x00ffffff);
}

static void console_quiet(void)
{
    int fd = open("/proc/sys/kernel/printk", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)write(fd, "0 4 1 7\n", 8);
        close(fd);
    }
}

/* At 8 s (after probe and any host-download attempt), copy the interesting
 * kernel log lines straight to the console.  The test init lowers the console
 * loglevel once a device exists, so firmware errors would otherwise never
 * reach the screen. */
static void dump_kmsg(void)
{
    static const char *keys[] = {
        "nvt", "NVT", "novatek", "firmware", "gpio-39", "tlmm", "spi4",
        "touch",
    };
    char buf[4096];
    int fd, shown = 0;

    if (console < 0)
        return;
    fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        (void)write(console, "TOUCHTEST: kmsg unavailable\n", 28);
        return;
    }
    while (shown < 80) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        char *line, *nl;
        if (n <= 0)
            break;
        buf[n] = 0;
        line = buf;
        while ((nl = strchr(line, '\n')) != NULL && shown < 80) {
            *nl = 0;
            for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
                if (strstr(line, keys[k]) != NULL) {
                    char out[4352];
                    int len = snprintf(out, sizeof(out),
                                       "TOUCHTEST: KMSG %s\n", line);
                    if (len > 0)
                        (void)write(console, out, (size_t)len);
                    shown++;
                    break;
                }
            }
            line = nl + 1;
        }
    }
    close(fd);
    {
        char out[128];
        int len = snprintf(out, sizeof(out),
                           "TOUCHTEST: kmsg dump done (%d lines)\n", shown);
        if (len > 0)
            (void)write(console, out, (size_t)len);
    }
}

static int open_device(const char *path, struct device *dev)
{
    struct input_absinfo a;
    unsigned long absbits[(ABS_MAX / (8 * sizeof(unsigned long))) + 2] = {0};
    unsigned long keybits[(KEY_MAX / (8 * sizeof(unsigned long))) + 2] = {0};
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

    if (fd < 0)
        return -1;
    memset(dev, 0, sizeof(*dev));
    dev->fd = fd;
    dev->cur_slot = 0;
    (void)ioctl(fd, EVIOCGNAME(sizeof(dev->name) - 1), dev->name);
    if (ioctl(fd, EVIOCGBIT(0, sizeof(absbits)), absbits) < 0) {
        close(fd);
        return -1;
    }
    if (!(absbits[0] & (1UL << EV_ABS))) {
        close(fd);
        return -1;
    }
    dev->has_mt = ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) >= 0 &&
                  (absbits[ABS_MT_POSITION_X / (8 * sizeof(unsigned long))] &
                   (1UL << (ABS_MT_POSITION_X % (8 * sizeof(unsigned long)))));
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &a) == 0) {
        dev->min_x = a.minimum;
        dev->max_x = a.maximum;
    } else if (ioctl(fd, EVIOCGABS(ABS_X), &a) == 0) {
        dev->min_x = a.minimum;
        dev->max_x = a.maximum;
    }
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &a) == 0) {
        dev->min_y = a.minimum;
        dev->max_y = a.maximum;
    } else if (ioctl(fd, EVIOCGABS(ABS_Y), &a) == 0) {
        dev->min_y = a.minimum;
        dev->max_y = a.maximum;
    }
    if (ioctl(fd, EVIOCGABS(ABS_PRESSURE), &a) == 0) {
        dev->min_p = a.minimum;
        dev->max_p = a.maximum;
    }
    (void)ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
    dev->is_pen = (keybits[BTN_TOOL_PEN / (8 * sizeof(unsigned long))] &
                   (1UL << (BTN_TOOL_PEN % (8 * sizeof(unsigned long))))) != 0;
    logf("TOUCHTEST: %s name=%s pen=%d mt=%d x=%d..%d y=%d..%d p=%d..%d\n",
         path, dev->name, dev->is_pen, dev->has_mt, dev->min_x, dev->max_x,
         dev->min_y, dev->max_y, dev->min_p, dev->max_p);
    return 0;
}

static int scale_x(const struct device *dev, int x)
{
    if (dev->max_x <= dev->min_x)
        return x;
    return (int)((int64_t)(x - dev->min_x) * (int)var.xres /
                 (dev->max_x - dev->min_x));
}

static int scale_y(const struct device *dev, int y)
{
    if (dev->max_y <= dev->min_y)
        return y;
    return (int)((int64_t)(y - dev->min_y) * (int)var.yres /
                 (dev->max_y - dev->min_y));
}

static void handle_abs(struct device *dev, const struct input_event *ev)
{
    int slot = dev->cur_slot;

    if (slot < 0 || slot >= MAX_SLOT)
        slot = 0;
    switch (ev->code) {
    case ABS_MT_SLOT:
        dev->cur_slot = ev->value;
        break;
    case ABS_MT_TRACKING_ID:
        dev->slots[slot].active = ev->value >= 0;
        dev->slots[slot].pressure = 0;
        break;
    case ABS_MT_POSITION_X:
        dev->slots[slot].x = ev->value;
        break;
    case ABS_MT_POSITION_Y:
        dev->slots[slot].y = ev->value;
        break;
    case ABS_MT_PRESSURE:
        dev->slots[slot].pressure = ev->value;
        break;
    case ABS_X:
        dev->slots[slot].x = ev->value;
        dev->slots[slot].active = 1;
        break;
    case ABS_Y:
        dev->slots[slot].y = ev->value;
        dev->slots[slot].active = 1;
        break;
    case ABS_PRESSURE:
        if (dev->is_pen) {
            dev->pen_pressure = ev->value;
            dev->pen_active = ev->value > 0;
        } else {
            dev->slots[slot].pressure = ev->value;
        }
        break;
    case ABS_TILT_X:
        dev->pen_tilt_x = ev->value;
        break;
    case ABS_TILT_Y:
        dev->pen_tilt_y = ev->value;
        break;
    case ABS_DISTANCE:
        dev->pen_distance = ev->value;
        break;
    default:
        break;
    }
}

static void handle_key(struct device *dev, const struct input_event *ev)
{
    switch (ev->code) {
    case BTN_TOUCH:
        if (!dev->is_pen)
            dev->slots[dev->cur_slot].active = ev->value;
        break;
    case BTN_TOOL_PEN:
        dev->pen_active = ev->value;
        break;
    case BTN_STYLUS:
        dev->stylus = ev->value;
        break;
    case BTN_STYLUS2:
        dev->stylus2 = ev->value;
        break;
    default:
        break;
    }
}

static void report_sync(struct device *dev)
{
    status_events++;
    static const uint32_t colors[MAX_SLOT] = {
        0x00ff4040, 0x0040ff40, 0x004040ff, 0x00ffff40, 0x00ff40ff,
        0x0040ffff, 0x00ff8000, 0x0080ff00, 0x0000ff80, 0x008000ff,
    };
    char line[256];
    int off = 0;

    for (int i = 0; i < MAX_SLOT; i++) {
        struct slot *s = &dev->slots[i];
        if (!s->active)
            continue;
        clear_point(s->draw_x, s->draw_y);
        s->draw_x = scale_x(dev, s->x);
        s->draw_y = scale_y(dev, s->y);
        draw_cross(s->draw_x, s->draw_y, colors[i % MAX_SLOT]);
        off += snprintf(line + off, sizeof(line) - (size_t)off,
                        " id=%d x=%d y=%d p=%d", i, s->x, s->y, s->pressure);
        if (off >= (int)sizeof(line) - 32)
            break;
    }
    if (off)
        logf("TOUCHTEST: %s%s\n", dev->name, line);
    if (dev->is_pen) {
        if (dev->pen_active)
            draw_cross(scale_x(dev, dev->pen_x), scale_y(dev, dev->pen_y),
                       0x00ffffff);
        logf("TOUCHTEST: PEN active=%d x=%d y=%d p=%d tilt=%d,%d dist=%d "
             "b1=%d b2=%d\n", dev->pen_active, dev->pen_x, dev->pen_y,
             dev->pen_pressure, dev->pen_tilt_x, dev->pen_tilt_y,
             dev->pen_distance, dev->stylus, dev->stylus2);
    }
}

static void dump_irq_state(void)
{
    FILE *f;
    char line[256];
    int shown = 0;

    mount_one("debugfs", "/sys/kernel/debug", "debugfs");
    f = fopen("/sys/kernel/debug/gpio", "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (strstr(line, "gpio-39") || strstr(line, "gpio39"))
                logf("TOUCHTEST: GPIO %s", line);
        }
        fclose(f);
    } else {
        logf("TOUCHTEST: debugfs gpio unavailable\n");
    }
    f = fopen("/proc/interrupts", "r");
    if (f) {
        while (fgets(line, sizeof(line), f) && shown < 12) {
            if (strstr(line, "tlmm") || strstr(line, "msm") ||
                strstr(line, "gpio") || strstr(line, "nv") ||
                strstr(line, "GIC")) {
                logf("TOUCHTEST: IRQ %s", line);
                shown++;
            }
        }
        fclose(f);
    }
}

static unsigned parse_reboot_after(void)
{
    char cmdline[1024] = {0};
    int fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
    const char *p;

    if (fd < 0)
        return 0;
    ssize_t n = read(fd, cmdline, sizeof(cmdline) - 1);
    close(fd);
    if (n <= 0)
        return 0;
    p = strstr(cmdline, "armada.reboot_after=");
    return p ? (unsigned)strtoul(p + strlen("armada.reboot_after="), NULL, 0) : 0;
}

int main(void)
{
    struct device devs[MAX_DEV];
    struct pollfd pfds[MAX_DEV + 1];
    int count = 0;
    DIR *dir;
    struct dirent *entry;
    unsigned reboot_after;
    time_t start;
    int kmsg_done = 0;
    int kmsg_done2 = 0;

    mount_one("devtmpfs", "/dev", "devtmpfs");
    mount_one("proc", "/proc", "proc");
    mount_one("sysfs", "/sys", "sysfs");
    kmsg = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    console = open("/dev/console", O_WRONLY | O_CLOEXEC);
    if (console < 0)
        console = open("/dev/tty0", O_WRONLY | O_CLOEXEC);
    logf("TOUCHTEST: init reached\n");

    if (open_fb() != 0)
        logf("TOUCHTEST: framebuffer unavailable\n");

    dir = opendir("/dev/input");
    if (dir) {
        while ((entry = readdir(dir)) != NULL && count < MAX_DEV) {
            char path[300];
            if (strncmp(entry->d_name, "event", 5) != 0)
                continue;
            snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
            if (open_device(path, &devs[count]) == 0)
                count++;
        }
        closedir(dir);
    }
    logf("TOUCHTEST: %d input device(s)\n", count);
    status_count = count;
    for (int i = 0; i < count; i++)
        if (devs[i].is_pen)
            status_pen++;
    if (count > 0) {
        console_quiet();
        start_canvas();
        for (int i = 0; i < count; i++)
            logf("TOUCHTEST: dev%d %s pen=%d x=%d..%d y=%d..%d\n", i,
                 devs[i].name, devs[i].is_pen, devs[i].min_x, devs[i].max_x,
                 devs[i].min_y, devs[i].max_y);
        logf("TOUCHTEST: ready, devices=%d, touch the screen now\n", count);
        dump_irq_state();
    } else {
        logf("TOUCHTEST: no input device; keeping kernel probe log\n");
    }
    draw_status();

    for (int i = 0; i < count; i++) {
        pfds[i].fd = devs[i].fd;
        pfds[i].events = POLLIN;
    }
    pfds[count].fd = -1;

    reboot_after = parse_reboot_after();
    if (reboot_after)
        logf("TOUCHTEST: rebooting in %u s\n", reboot_after);
    start = time(NULL);

    draw_status();
    for (;;) {
        int n = poll(pfds, (nfds_t)count, 1000);
        draw_status();
        if (!kmsg_done && (unsigned)(time(NULL) - start) >= 8) {
            kmsg_done = 1;
            dump_kmsg();
        }
        if (!kmsg_done2 && (unsigned)(time(NULL) - start) >= 22) {
            kmsg_done2 = 1;
            dump_kmsg();
        }
        if (n > 0) {
            for (int i = 0; i < count; i++) {
                struct input_event ev;
                ssize_t got;
                if (!(pfds[i].revents & POLLIN))
                    continue;
                while ((got = read(devs[i].fd, &ev, sizeof(ev))) ==
                       (ssize_t)sizeof(ev)) {
                    if (ev.type == EV_ABS) {
                        handle_abs(&devs[i], &ev);
                        if (ev.code == ABS_X)
                            devs[i].pen_x = ev.value;
                        if (ev.code == ABS_Y)
                            devs[i].pen_y = ev.value;
                    } else if (ev.type == EV_KEY) {
                        handle_key(&devs[i], &ev);
                    } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                        report_sync(&devs[i]);
                    }
                }
                if (got < 0 && errno != EAGAIN)
                    (void)got;
            }
        }
        if (reboot_after && (unsigned)(time(NULL) - start) >= reboot_after) {
            logf("TOUCHTEST: rebooting\n");
            sync();
            reboot(RB_AUTOBOOT);
        }
    }
    return 0;
}
