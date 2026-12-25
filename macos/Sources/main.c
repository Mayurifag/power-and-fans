#include "cooling.h"
#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <os/log.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/sysctl.h>
#include <unistd.h>

typedef struct {
    struct kinfo_proc *list;
    size_t capacity;
    bool game, controller;
} Applications;

bool failure(const char *format, ...) {
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    os_log_t log = os_log_create("local.dota-fans", "service");
    os_log_error(log, "%{public}s", message);
    os_release(log);
    printf("dota-fans: %s\n", message);
    return false;
}

static bool is_dota(pid_t pid) {
    static const char suffix[] = "/dota2.app/Contents/MacOS/dota2";
    char path[PROC_PIDPATHINFO_MAXSIZE];
    int length = proc_pidpath(pid, path, sizeof(path));
    return length >= (int)sizeof(suffix) - 1 &&
           memcmp(path + length - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) == 0;
}

static bool scan(Applications *apps) {
    int query[] = {CTL_KERN, KERN_PROC, KERN_PROC_ALL, 0};
    size_t size = apps->capacity;
    if (!apps->list || sysctl(query, 4, apps->list, &size, NULL, 0) != 0) {
        if (apps->list && errno != ENOMEM)
            return failure("Read process list: %s", strerror(errno));
        if (sysctl(query, 4, NULL, &size, NULL, 0) != 0)
            return failure("Get process count: %s", strerror(errno));
        size += 32 * sizeof(*apps->list);
        void *list = realloc(apps->list, size);
        if (!list)
            return failure("Allocate process list: %s", strerror(errno));
        apps->list = list;
        apps->capacity = size;
        if (sysctl(query, 4, apps->list, &size, NULL, 0) != 0)
            return failure("Read process list: %s", strerror(errno));
    }
    apps->game = apps->controller = false;
    for (size_t i = 0; i < size / sizeof(*apps->list); ++i) {
        const struct extern_proc *proc = &apps->list[i].kp_proc;
        if (proc->p_stat == SZOMB)
            continue;
        if (memcmp(proc->p_comm, "Macs Fan Control", sizeof("Macs Fan Control") - 1) == 0)
            apps->controller = true;
        else if (memcmp(proc->p_comm, "dota2", sizeof("dota2")) == 0 && is_dota(proc->p_pid))
            apps->game = true;
    }
    return true;
}

static bool status(void) {
    Applications apps = {0};
    bool ok = scan(&apps);
    free(apps.list);
    if (!ok)
        return false;
    printf("dota2.app: %s, Macs Fan Control: %s\n", apps.game ? "true" : "false",
           apps.controller ? "true" : "false");
    return cooling_status();
}

static bool restore(int state, os_log_t log) {
    bool ok = cooling_restore(state);
    cooling_close();
    if (ok)
        os_log(log, "Automatic fan control restored.");
    return ok;
}

static bool monitor(int state, int queue, os_log_t log) {
    const int signals[] = {SIGTERM, SIGINT, SIGHUP};
    for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); ++i) {
        struct kevent change;
        EV_SET(&change, (uintptr_t)signals[i], EVFILT_SIGNAL, EV_ADD, 0, 0, NULL);
        if (kevent(queue, &change, 1, NULL, 0, NULL) < 0 || signal(signals[i], SIG_IGN) == SIG_ERR)
            return failure("Watch signals: %s", strerror(errno));
    }
    Applications apps = {0};
    bool pending = false, ok = false;
    for (;;) {
        if (!scan(&apps))
            break;
        if (apps.game && !apps.controller) {
            bool starting = !pending;
            if (!cooling_update(state, &pending))
                break;
            if (starting && pending)
                os_log(log, "dota2.app running. Fan curve active.");
        } else if (pending) {
            if (!restore(state, log))
                break;
            pending = false;
        }

        struct kevent timer, event;
        EV_SET(&timer, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_SECONDS | (pending ? 0 : NOTE_BACKGROUND),
               pending ? 2 : 15, NULL);
        if (kevent(queue, &timer, 1, &event, 1, NULL) < 0) {
            failure("Wait for events: %s", strerror(errno));
            break;
        }
        if (event.flags & EV_ERROR) {
            failure("Schedule timer: %s", strerror((int)event.data));
            break;
        }
        if (event.filter == EVFILT_SIGNAL) {
            ok = true;
            break;
        }
    }
    free(apps.list);
    if (pending && !restore(state, log))
        return false;
    return ok;
}

static bool controller(bool run) {
    if (geteuid() != 0)
        return failure("Fan control requires root");
    int state =
        open("/private/var/run/local.dota-fans", O_CREAT | O_RDWR | O_EXLOCK | O_NONBLOCK | O_NOFOLLOW, 0600);
    if (state < 0)
        return failure("Lock fan controller: %s", strerror(errno));
    os_log_t log = os_log_create("local.dota-fans", "controller");
    off_t pending = lseek(state, 0, SEEK_END);
    bool ok = pending >= 0 || failure("Read recovery state: %s", strerror(errno));
    if (pending > 0)
        ok = restore(state, log);
    if (ok && run) {
        int queue = kqueue();
        if (queue < 0)
            ok = failure("Create event queue: %s", strerror(errno));
        else {
            ok = monitor(state, queue, log);
            close(queue);
        }
    }
    os_release(log);
    close(state);
    return ok;
}

int main(int argc, char **argv) {
    bool ok;
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "status") == 0))
        ok = status();
    else if (argc == 2 && (strcmp(argv[1], "run") == 0 || strcmp(argv[1], "recover") == 0))
        ok = controller(strcmp(argv[1], "run") == 0);
    else
        ok = failure("Usage: dota-fans [status|run|recover]");
    cooling_close();
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
