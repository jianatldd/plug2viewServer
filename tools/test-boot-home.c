/* Exercise the boot motion against simulated switches and private position files. */
#undef NDEBUG
#include <assert.h>
#include <stdarg.h>
#include <sys/ioctl.h>

static int motor_ioctl(int fd, int cmd, ...);
#define ioctl motor_ioctl
#define main hkctl_main
#define MOTION_GUARD_FILE "motion.guard"
#include "../camera/src/hkctl.c"
#undef main
#undef ioctl

static int pan, tilt, failed_switch, outward;
static int motor_ioctl(int fd, int cmd, ...) {
    assert(fd == -1);
    if (cmd == IOC_STATUS) {
        int bits = (pan == 0 ? LIM_H_A : 0) | (tilt == 0 ? LIM_V_A : 0);
        return bits & ~failed_switch;
    }
    va_list args;
    va_start(args, cmd);
    int axis = va_arg(args, int);
    va_end(args);
    int *pos = axis == AXIS_H ? &pan : &tilt;
    if (cmd == IOC_STEP_A) { if (*pos > 0) --*pos; }
    else { assert(cmd == IOC_STEP_B); ++*pos; ++outward; }
    return 0;
}

int main(void) {
    char dir[] = "/tmp/plug2view-home-XXXXXX";
    assert(mkdtemp(dir) && chdir(dir) == 0);
    POS_RAM = "ram"; POS_FLASH = "flash"; PARK_FLASH = "park";
    save_park(320, 58);
    int px, py, x, y;
    load_park(&px, &py);
    pan = 248; tilt = 80;
    save_pos(px, py); /* Simulate a power cut with stale stored coordinates. */
    assert(neck_home_to(-1, px, py, 0, &x, &y) == 0);
    assert(pan == 320 && tilt == 58 && load_pos(&x, &y) == 0 && x == pan && y == tilt);
    failed_switch = LIM_V_A; outward = 0;
    assert(neck_home_to(-1, px, py, 0, &x, &y) < 0 && outward == 0);
    assert(load_pos(&x, &y) < 0);
    save_park(-1, 58);
    load_park(&px, &py);
    assert(px == (X_MIN_SOFT + X_MAX_SOFT) / 2 && py == (Y_MIN_SOFT + Y_MAX_SOFT) / 2);
    unlink(POS_RAM); unlink(POS_FLASH); unlink(PARK_FLASH); unlink(MOTION_GUARD_FILE);
    assert(chdir("/") == 0 && rmdir(dir) == 0);
    puts("PASS: boot home, stale position, missing switch, invalid park");
    return 0;
}
