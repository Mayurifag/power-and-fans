#include "cooling.h"
#include "SMCMessage.h"
#include <IOKit/IOKitLib.h>
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

static_assert(sizeof(SMCMessage) == 80, "Unexpected AppleSMC message size");
static_assert(offsetof(SMCMessage, value) == 48, "Unexpected AppleSMC payload offset");

enum { READ = 5, WRITE = 6, INFO = 9, FAN_COUNT = 2 };

typedef struct {
    char name[5];
    SMCMessage request;
} Key;

typedef struct {
    Key mode, target;
    float minimum, maximum;
} Fan;

static io_connect_t connection;
static Fan fans[FAN_COUNT];
static Key cores[] = {
    {.name = "Tp09"}, {.name = "Tp0T"}, {.name = "Tp01"}, {.name = "Tp05"}, {.name = "Tp0D"},
    {.name = "Tp0H"}, {.name = "Tp0L"}, {.name = "Tp0P"}, {.name = "Tp0X"}, {.name = "Tp0b"},
};
enum { CORE_COUNT = sizeof(cores) / sizeof(*cores) };
static_assert(CORE_COUNT == 10, "Expected ten cores");

static bool open_smc(void) {
    char model[64] = {0};
    size_t size = sizeof(model);
    if (sysctlbyname("hw.model", model, &size, NULL, 0) != 0)
        return failure("Read Mac model: %s", strerror(errno));
    if (memcmp(model, "MacBookPro18,1", sizeof("MacBookPro18,1")) != 0)
        return failure("Only MacBookPro18,1 is supported");

    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSMC"));
    if (!service)
        return failure("AppleSMC not found");
    kern_return_t result = IOServiceOpen(service, mach_task_self(), 0, &connection);
    IOObjectRelease(service);
    if (result != KERN_SUCCESS)
        return failure("Open AppleSMC: %d", result);
    for (int i = 0; i < FAN_COUNT; ++i) {
        fans[i].mode = (Key){.name = "F0Md"};
        fans[i].target = (Key){.name = "F0Tg"};
        fans[i].mode.name[1] = fans[i].target.name[1] = (char)('0' + i);
    }
    return true;
}

void cooling_close(void) {
    if (connection)
        IOServiceClose(connection);
    connection = IO_OBJECT_NULL;
}

static bool call(Key *key, uint8_t command, SMCMessage *reply) {
    key->request.command = command;
    *reply = (SMCMessage){0};
    size_t size = sizeof(*reply);
    kern_return_t result =
        IOConnectCallStructMethod(connection, 2, &key->request, sizeof(key->request), reply, &size);
    if (result != KERN_SUCCESS || size != sizeof(*reply) || reply->result != 0)
        return failure("SMC %s command %u: IOKit %d, firmware %u, %zu bytes", key->name, command, result,
                       reply->result, size);
    return true;
}

static uint32_t code(const char name[4]) {
    uint32_t value;
    memcpy(&value, name, sizeof(value));
    return ntohl(value);
}

static bool lookup(Key *key, const char type[4], uint32_t size) {
    if (!key->request.size) {
        key->request.key = code(key->name);
        SMCMessage info;
        if (!call(key, INFO, &info))
            return false;
        if (info.type != code(type) || info.size != size)
            return failure("Unexpected format: %s", key->name);
        key->request.type = info.type;
        key->request.size = info.size;
    }
    return true;
}

static bool read_byte(Key *key, uint8_t *value) {
    SMCMessage reply;
    if (!lookup(key, "ui8 ", 1) || !call(key, READ, &reply))
        return false;
    *value = (uint8_t)reply.value;
    return true;
}

static bool read_number(Key *key, float *value) {
    SMCMessage reply;
    if (!lookup(key, "flt ", sizeof(*value)) || !call(key, READ, &reply))
        return false;
    memcpy(value, &reply.value, sizeof(*value));
    return isfinite(*value) || failure("Invalid reading: %s", key->name);
}

static bool write_value(Key *key, uint32_t value) {
    SMCMessage reply;
    key->request.value = value;
    bool ok = call(key, WRITE, &reply);
    key->request.value = 0;
    return ok;
}

static bool prepare(void) {
    if (!open_smc())
        return false;
    Key count = {.name = "FNum"};
    uint8_t n;
    if (!read_byte(&count, &n))
        return false;
    if (n != FAN_COUNT)
        return failure("Expected two fans");
    for (int i = 0; i < FAN_COUNT; ++i) {
        Fan *fan = &fans[i];
        Key minimum = {.name = "F0Mn"}, maximum = {.name = "F0Mx"};
        minimum.name[1] = maximum.name[1] = (char)('0' + i);
        if (!read_number(&minimum, &fan->minimum) || !read_number(&maximum, &fan->maximum))
            return false;
        if (fan->minimum <= 0 || fan->maximum <= fan->minimum || fan->maximum >= 10000)
            return failure("Invalid fan %d limits: %g...%g", i, fan->minimum, fan->maximum);
    }
    for (int i = 0; i < CORE_COUNT; ++i)
        cores[i].request = (SMCMessage){0};
    return true;
}

static bool temperature(float *average) {
    float total = 0;
    for (int i = 0; i < CORE_COUNT; ++i) {
        float reading;
        if (!read_number(&cores[i], &reading))
            return false;
        if (reading < 1 || reading > 125) {
            failure("Invalid temperature %s: %g", cores[i].name, reading);
            return false;
        }
        total += reading;
    }
    *average = total / (float)CORE_COUNT;
    return true;
}

static float target(const Fan *fan, float average) {
    float fraction = fminf(1, fmaxf(0, (average - 46) / 32));
    return roundf(fan->minimum + fraction * (fan->maximum - fan->minimum));
}

bool cooling_status(void) {
    float average;
    if (!prepare() || !temperature(&average))
        return false;
    printf("CPU average %.2f°C\n", average);
    for (int i = 0; i < FAN_COUNT; ++i) {
        Key speed = {.name = "F0Ac"};
        speed.name[1] = (char)('0' + i);
        uint8_t mode;
        float actual, current;
        if (!read_byte(&fans[i].mode, &mode) || !read_number(&speed, &actual) ||
            !read_number(&fans[i].target, &current))
            return false;
        printf("Fan %d ", i);
        if (mode)
            printf("manual (%u)", mode);
        else
            printf("automatic");
        printf(": %.0f RPM, target %.0f, curve %.0f\n", actual, current, target(&fans[i], average));
    }
    return true;
}

static bool wait_for_readback(void) {
    struct timespec delay = {.tv_nsec = 100000000};
    while (nanosleep(&delay, &delay) != 0)
        if (errno != EINTR)
            return failure("Wait for fan settings: %s", strerror(errno));
    return true;
}

static bool target_matches(float current, float requested) { return fabsf(current - requested) <= 5; }

static bool verify_targets(const float targets[FAN_COUNT]) {
    for (int attempt = 0; attempt <= 10; ++attempt) {
        if (attempt && !wait_for_readback())
            return false;
        bool matches = true;
        for (int i = 0; i < FAN_COUNT; ++i) {
            uint8_t mode;
            float current;
            if (!read_byte(&fans[i].mode, &mode) || !read_number(&fans[i].target, &current))
                return false;
            if (mode != 1 || !target_matches(current, targets[i]))
                matches = false;
        }
        if (matches)
            return true;
    }
    return failure("Fan mode or target did not take effect");
}

bool cooling_update(int state, bool *pending) {
    bool starting = !*pending;
    float average, targets[FAN_COUNT];
    bool changed[FAN_COUNT];
    if ((starting && !prepare()) || !temperature(&average))
        return false;
    for (int i = 0; i < FAN_COUNT; ++i) {
        uint8_t mode;
        float current;
        if (!read_byte(&fans[i].mode, &mode))
            return false;
        if (starting && mode != 0) {
            cooling_close();
            return true;
        }
        if (!starting && mode != 1)
            return failure("Lost control of fan %d", i);
        if (!read_number(&fans[i].target, &current))
            return false;
        targets[i] = target(&fans[i], average);
        changed[i] = starting || !target_matches(current, targets[i]);
    }
    if (!changed[0] && !changed[1])
        return true;
    if (starting) {
        if (ftruncate(state, 1) != 0)
            return failure("Save recovery state: %s", strerror(errno));
        *pending = true;
    }
    for (int i = 0; i < FAN_COUNT; ++i) {
        if (!changed[i])
            continue;
        uint32_t bits;
        memcpy(&bits, &targets[i], sizeof(bits));
        if ((starting && !write_value(&fans[i].mode, 1)) || !write_value(&fans[i].target, bits))
            return false;
    }
    return verify_targets(targets);
}

static bool restore_fan(int index) {
    Key *key = &fans[index].mode;
    if (!lookup(key, "ui8 ", 1) || !write_value(key, 0))
        return false;
    for (int attempt = 0; attempt <= 10; ++attempt) {
        if (attempt && !wait_for_readback())
            return false;
        uint8_t mode;
        if (!read_byte(key, &mode))
            return false;
        if (!mode)
            return true;
    }
    return failure("Fan %d still in manual mode", index);
}

bool cooling_restore(int state) {
    if (!connection && !open_smc())
        return false;
    bool ok = true;
    for (int i = 0; i < FAN_COUNT; ++i)
        if (!restore_fan(i))
            ok = false;
    if (ok && ftruncate(state, 0) != 0)
        return failure("Save recovery state: %s", strerror(errno));
    return ok;
}
