#define _GNU_SOURCE
#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <math.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define UNIT "faex9-fan-quiet"
#define RECOVERY "/run/" UNIT ".pending"
#define EC "/sys/kernel/debug/ec/ec0/io"
#define DMI "/sys/devices/virtual/dmi/id/"

static const unsigned POLL_SECONDS = 2, COOLDOWN_SECONDS = 5;
enum { DUTY_DROP = 4, CONTROL = 0x33, TACH = 0x35 };

typedef struct {
    int *fds;
    size_t count;
} Sensors;

typedef struct {
    double temperature;
    int rpm[2];
} Sample;

static volatile sig_atomic_t stopped;

static void stop(int signum) {
    (void)signum;
    stopped = 1;
}

static double now(void) {
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (double)time.tv_sec + (double)time.tv_nsec / 1e9;
}

static int duty_for(double temperature) {
    static const struct {
        int temperature, duty;
    } curve[] = {{50, 15}, {60, 25}, {70, 45}, {75, 65}, {80, 100}};
    if (temperature <= curve[0].temperature)
        return curve[0].duty;
    for (size_t i = 1; i < sizeof(curve) / sizeof(*curve); ++i) {
        if (temperature <= curve[i].temperature) {
            double rise = (curve[i].duty - curve[i - 1].duty) * (temperature - curve[i - 1].temperature);
            return (int)nearbyint(curve[i - 1].duty +
                                  rise / (curve[i].temperature - curve[i - 1].temperature));
        }
    }
    return 100;
}

static int control_duty(double temperature, int duty, double *decrease_at, double time) {
    int requested = duty_for(temperature);
    if (requested >= duty) {
        *decrease_at = time + COOLDOWN_SECONDS;
        return requested;
    }
    if (time < *decrease_at)
        return duty;
    *decrease_at = time + POLL_SECONDS;
    return requested > duty - DUTY_DROP ? requested : duty - DUTY_DROP;
}

static uint64_t watchdog_value(const char *text) {
    if (!text || *text < '0' || *text > '9')
        return 0;
    char *end;
    uint64_t value = strtoull(text, &end, 10);
    return *end || value == UINT64_MAX ? 0 : value;
}

static int watchdog_socket(void) {
    const char *path = getenv("NOTIFY_SOCKET");
    const char *pid = getenv("WATCHDOG_PID");
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    if (!watchdog_value(getenv("WATCHDOG_USEC")) || (pid && watchdog_value(pid) != (uint64_t)getpid()) ||
        !path || (*path != '/' && *path != '@') || strlen(path) >= sizeof(address.sun_path))
        errx(2, "The fan controller requires systemd watchdog supervision");
    size_t length = strlen(path);
    memcpy(address.sun_path, path, length + 1);
    if (*path == '@')
        address.sun_path[0] = '\0';
    else
        ++length;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || connect(fd, (struct sockaddr *)&address,
                          (socklen_t)(offsetof(struct sockaddr_un, sun_path) + length)) != 0)
        err(1, "Connect to systemd");
    return fd;
}

static bool read_bytes(int fd, void *data, size_t count, off_t offset) {
    ssize_t n = pread(fd, data, count, offset);
    if (n == (ssize_t)count)
        return true;
    if (n < 0)
        warn("Read EC register %#lx", (unsigned long)offset);
    else
        warnx("Incomplete EC reading at %#lx", (unsigned long)offset);
    return false;
}

static bool automatic(int fd) {
    uint8_t controls[2];
    return read_bytes(fd, controls, sizeof(controls), CONTROL) && !controls[0] && !controls[1];
}

static bool write_fans(int fd, uint8_t value) {
    bool ok = true;
    for (int i = 0; i < 2; ++i) {
        ssize_t n = pwrite(fd, &value, 1, CONTROL + i);
        if (n != 1) {
            if (n < 0)
                warn("Write fan %d", i + 1);
            else
                warnx("Incomplete fan %d write", i + 1);
            ok = false;
        }
    }
    uint8_t controls[2];
    if (!ok || !read_bytes(fd, controls, sizeof(controls), CONTROL))
        return false;
    if (controls[0] != value || controls[1] != value) {
        warnx("Expected both fan controls to be %#x, read %#x and %#x", value, controls[0], controls[1]);
        return false;
    }
    return true;
}

static bool restore_fans(int fd) {
    if (!write_fans(fd, 0)) {
        warnx("Firmware automatic fan control was not restored");
        return false;
    }
    if (unlink(RECOVERY) != 0) {
        warn("Remove " RECOVERY);
        return false;
    }
    return true;
}

static void read_text(const char *path, char text[128]) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        err(1, "%s", path);
    ssize_t n = read(fd, text, 127);
    if (n < 0)
        err(1, "Read %s", path);
    if (n == 0 || n == 127)
        errx(1, "Invalid value in %s", path);
    close(fd);
    text[n] = '\0';
    text[strcspn(text, "\r\n")] = '\0';
}

static bool file_equals(const char *path, const char *expected) {
    char text[128];
    read_text(path, text);
    return strcmp(text, expected) == 0;
}

static Sensors open_sensors(void) {
    glob_t names = {0};
    if (glob("/sys/class/hwmon/hwmon*/name", GLOB_NOSORT | GLOB_ERR, NULL, &names) != 0)
        errx(1, "Cannot enumerate hardware monitors");
    glob_t inputs = {0};
    int flags = GLOB_NOSORT | GLOB_ERR;
    bool cpu = false, gpu = false;
    for (size_t i = 0; i < names.gl_pathc; ++i) {
        char *path = names.gl_pathv[i];
        char name[128];
        read_text(path, name);
        bool is_cpu = strcmp(name, "k10temp") == 0;
        if (!is_cpu && strcmp(name, "amdgpu") != 0)
            continue;
        *strrchr(path, '/') = '\0';
        char *pattern;
        if (asprintf(&pattern, "%s/temp*_input", path) < 0)
            err(1, "Allocate sensor path");
        int result = glob(pattern, flags, NULL, &inputs);
        flags |= GLOB_APPEND;
        free(pattern);
        if (result != 0 && result != GLOB_NOMATCH)
            errx(1, "Cannot enumerate %s", path);
        if (result == GLOB_NOMATCH)
            continue;
        if (is_cpu)
            cpu = true;
        else
            gpu = true;
    }
    globfree(&names);
    if (!cpu || !gpu)
        errx(2, "Required CPU/GPU temperature sensors unavailable");
    Sensors sensors = {.count = inputs.gl_pathc};
    sensors.fds = calloc(sensors.count, sizeof(*sensors.fds));
    if (!sensors.fds)
        err(1, "Allocate sensor descriptors");
    for (size_t i = 0; i < sensors.count; ++i) {
        sensors.fds[i] = open(inputs.gl_pathv[i], O_RDONLY | O_CLOEXEC);
        if (sensors.fds[i] < 0)
            err(1, "%s", inputs.gl_pathv[i]);
    }
    globfree(&inputs);
    return sensors;
}

static bool wait_for_sample(long nanoseconds) {
    struct timespec delay = {.tv_nsec = nanoseconds};
    while (!stopped) {
        if (nanosleep(&delay, &delay) == 0)
            return !stopped;
        if (errno != EINTR) {
            warn("Wait for sensor sample");
            return false;
        }
    }
    return false;
}

static bool read_rpm(int fd, int rpm[2]) {
    for (int attempt = 0; attempt < 3 && !stopped; ++attempt) {
        uint8_t first[4], second[4];
        if (!read_bytes(fd, first, sizeof(first), TACH))
            continue;
        if (!wait_for_sample(50000000))
            return false;
        if (!read_bytes(fd, second, sizeof(second), TACH))
            continue;
        bool stable = true;
        for (int i = 0; i < 2; ++i) {
            int previous = first[2 * i] * 256 + first[2 * i + 1];
            rpm[i] = second[2 * i] * 256 + second[2 * i + 1];
            if (previous < 1000 || previous > 12000 || rpm[i] < 1000 || rpm[i] > 12000 ||
                abs(previous - rpm[i]) > 400)
                stable = false;
        }
        if (stable)
            return true;
    }
    warnx("Unstable fan telemetry");
    return false;
}

static bool telemetry(int fd, const Sensors *sensors, Sample *sample) {
    uint8_t controller;
    if (!read_rpm(fd, sample->rpm) || !read_bytes(fd, &controller, 1, 0x70))
        return false;
    if (controller < 5 || controller > 120) {
        warnx("Invalid controller temperature: %u", controller);
        return false;
    }
    sample->temperature = controller;
    for (size_t i = 0; i < sensors->count; ++i) {
        char text[32], *end;
        ssize_t n = pread(sensors->fds[i], text, sizeof(text) - 1, 0);
        if (n < 0) {
            warn("Read sensor %zu", i);
            return false;
        }
        text[n] = '\0';
        long value = strtol(text, &end, 10);
        if (value < 5000 || value > 120000 || (*end != '\0' && strcmp(end, "\n") != 0)) {
            warnx("Invalid temperature from sensor %zu: %s", i, text);
            return false;
        }
        double temperature = (double)value / 1000;
        if (temperature > sample->temperature)
            sample->temperature = temperature;
    }
    return true;
}

static bool control(int fd, const Sensors *sensors, int watchdog, double initial) {
    int duty = duty_for(initial), logged_duty = -1;
    double decrease_at = now() + COOLDOWN_SECONDS, logged_at = 0;
    int marker = open(RECOVERY, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    if (marker < 0)
        err(1, "Create " RECOVERY);
    close(marker);
    bool ok = true;
    while (!stopped) {
        Sample sample;
        if (!telemetry(fd, sensors, &sample)) {
            ok = stopped != 0;
            break;
        }
        if (stopped)
            break;
        double time = now();
        duty = control_duty(sample.temperature, duty, &decrease_at, time);
        if (!write_fans(fd, (uint8_t)(0x80 | duty))) {
            ok = false;
            break;
        }
        static const char prefix[] = "READY=1\nWATCHDOG=1\nSTATUS=";
        char message[160];
        int length = snprintf(message, sizeof(message), "%stemperature=%.1fC duty=%d%% fan1=%dRPM fan2=%dRPM",
                              prefix, sample.temperature, duty, sample.rpm[0], sample.rpm[1]);
        if (length < 0 || (size_t)length >= sizeof(message) ||
            send(watchdog, message, (size_t)length, 0) != length) {
            warn("Notify systemd");
            ok = false;
            break;
        }
        if (duty != logged_duty || sample.temperature >= 85 || time - logged_at >= 30) {
            puts(message + sizeof(prefix) - 1);
            logged_duty = duty;
            logged_at = time;
        }
        if (!stopped)
            sleep(POLL_SECONDS);
    }
    return restore_fans(fd) && ok;
}

static bool run_service(int fd, const Sensors *sensors, int watchdog) {
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) || sigaction(SIGINT, &action, NULL))
        err(1, "Handle stop signals");
    if (!automatic(fd))
        errx(2, "Another manual fan override is active");
    double deadline = now() + 20;
    Sample sample;
    while (!telemetry(fd, sensors, &sample)) {
        if (stopped)
            return true;
        if (now() >= deadline)
            return false;
        puts("Waiting for valid startup telemetry");
        if (!wait_for_sample(500000000))
            return stopped != 0;
    }
    if (!automatic(fd))
        errx(2, "Another manual fan override is active");
    return stopped || control(fd, sensors, watchdog, sample.temperature);
}

static bool status(int fd, const Sensors *sensors) {
    Sample sample;
    uint8_t controls[2];
    if (!telemetry(fd, sensors, &sample) || !read_bytes(fd, controls, sizeof(controls), CONTROL))
        return false;
    printf("temperature=%.1fC fan1=%dRPM fan2=%dRPM ", sample.temperature, sample.rpm[0], sample.rpm[1]);
    if (controls[0] || controls[1])
        printf("manual-duty=(%d, %d)%%\n", controls[0] & 127, controls[1] & 127);
    else
        puts("firmware-auto");
    return true;
}

static void command(const char *program, const char *arg1, const char *arg2, const char *arg3) {
    pid_t pid = fork();
    if (pid < 0)
        err(1, "Start %s", program);
    if (pid == 0) {
        execlp(program, program, arg1, arg2, arg3, (char *)NULL);
        err(1, "Execute %s", program);
    }
    int result;
    if (waitpid(pid, &result, 0) < 0)
        err(1, "Wait for %s", program);
    if (!WIFEXITED(result) || WEXITSTATUS(result) != 0)
        errx(1, "%s %s failed", program, arg1);
}

static bool pending(void) {
    if (access(RECOVERY, F_OK) == 0)
        return true;
    if (errno != ENOENT)
        err(1, "Check " RECOVERY);
    return false;
}

int main(int argc, char **argv) {
    const char *action = argc == 2 ? argv[1] : "";
    bool read_only = strcmp(action, "status") == 0;
    bool quiet = strcmp(action, "quiet") == 0;
    bool disable = strcmp(action, "auto") == 0;
    bool restoring = disable || strcmp(action, "restore") == 0;
    bool run = strcmp(action, "run") == 0;
    if (!read_only && !quiet && !restoring && !run) {
        bool help = strcmp(action, "-h") == 0 || strcmp(action, "--help") == 0;
        fprintf(help ? stdout : stderr, "usage: faex9-fanctl {status,quiet,auto,run,restore}\n");
        return help ? 0 : 2;
    }
    if (geteuid() != 0)
        errx(2, "Run with sudo; controller access requires root");
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1) != 0)
        err(1, "Set command path");
    if (quiet || disable) {
        command("systemctl", quiet ? "enable" : "disable", "--now", UNIT ".service");
        if (quiet)
            return 0;
    }
    if (restoring && !pending())
        return 0;
    if (!file_equals(DMI "product_name", "FAEX9"))
        errx(2, "This tool is calibrated only for FEVM FAEX9");
    if (!file_equals(DMI "bios_version", "1.04"))
        errx(2, "This tool is calibrated only for BIOS 1.04");
    int watchdog = run ? watchdog_socket() : -1;
    command("modprobe", "ec_sys", NULL, NULL);
    if (!read_only && !file_equals("/sys/module/ec_sys/parameters/write_support", "Y")) {
        command("modprobe", "-r", "ec_sys", NULL);
        command("modprobe", "ec_sys", "write_support=1", NULL);
    }
    int fd = open(EC, (read_only ? O_RDONLY : O_RDWR) | O_CLOEXEC);
    if (fd < 0)
        err(1, "Open " EC);
    if (!read_only && flock(fd, LOCK_EX | LOCK_NB) != 0)
        err(2, "Lock EC for fan control");
    uint8_t firmware[2];
    if (!read_bytes(fd, firmware, sizeof(firmware), 0) || firmware[0] != 1 || firmware[1] != 6)
        errx(2, "This tool is calibrated only for EC firmware 1.6");
    bool ok = true;
    if (restoring) {
        if (pending()) {
            ok = restore_fans(fd);
            if (ok)
                puts("Firmware automatic fan control restored");
        }
    } else {
        Sensors sensors = open_sensors();
        ok = run ? run_service(fd, &sensors, watchdog) : status(fd, &sensors);
        for (size_t i = 0; i < sensors.count; ++i)
            close(sensors.fds[i]);
        free(sensors.fds);
    }
    close(fd);
    if (watchdog >= 0)
        close(watchdog);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
