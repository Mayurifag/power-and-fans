#define COBJMACROS
#include <windows.h>

#include <math.h>
#include <powrprof.h>
#include <stdio.h>
#include <wbemidl.h>

enum Mode { QUIET, PERF, CUSTOM };
enum Setting { MINIMUM, MINIMUM_1, MINIMUM_2, EPP, EPP_1, EPP_2, BOOST, WINDOW, COOLING, COUNT };

static const char *const labels[] = {"quiet", "perf", "custom"};
static const GUID schemes[] = {
    [QUIET] = {0x381b4222, 0xf694, 0x41f0, {0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e}},
    [PERF] = {0x97a2c2ba, 0xf72a, 0x4d81, {0xa3, 0xbe, 0xd3, 0xb7, 0x49, 0xc4, 0xcb, 0xc6}},
};

static const struct {
    const char *name;
    GUID id;
    DWORD value[2];
} settings[COUNT] = {
    [MINIMUM] = {"min-base",
                 {0x893dee8e, 0x2bef, 0x41e0, {0x89, 0xc6, 0xb5, 0x5d, 0x09, 0x29, 0x96, 0x4c}},
                 {1, 100}},
    [MINIMUM_1] = {"min-class1",
                   {0x893dee8e, 0x2bef, 0x41e0, {0x89, 0xc6, 0xb5, 0x5d, 0x09, 0x29, 0x96, 0x4d}},
                   {1, 100}},
    [MINIMUM_2] = {"min-class2",
                   {0x893dee8e, 0x2bef, 0x41e0, {0x89, 0xc6, 0xb5, 0x5d, 0x09, 0x29, 0x96, 0x4e}},
                   {1, 100}},
    [EPP] = {"epp-base",
             {0x36687f9e, 0xe3a5, 0x4dbf, {0xb1, 0xdc, 0x15, 0xeb, 0x38, 0x1c, 0x68, 0x63}},
             {50, 0}},
    [EPP_1] = {"epp-class1",
               {0x36687f9e, 0xe3a5, 0x4dbf, {0xb1, 0xdc, 0x15, 0xeb, 0x38, 0x1c, 0x68, 0x64}},
               {50, 0}},
    [EPP_2] = {"epp-class2",
               {0x36687f9e, 0xe3a5, 0x4dbf, {0xb1, 0xdc, 0x15, 0xeb, 0x38, 0x1c, 0x68, 0x65}},
               {50, 0}},
    [BOOST] = {"boost",
               {0xbe337238, 0x0d82, 0x4146, {0xa9, 0x60, 0x4f, 0x37, 0x49, 0xd4, 0x70, 0xc7}},
               {4, 2}},
    [WINDOW] = {"window",
                {0xcfeda3d0, 0x7697, 0x4566, {0xa9, 0x22, 0xa9, 0x08, 0x6c, 0xd4, 0x9d, 0xfa}},
                {250000, 30000}},
    [COOLING] = {"cooling",
                 {0x94d3a615, 0xa899, 0x4ac5, {0xae, 0x2b, 0xe4, 0xd8, 0xf6, 0x34, 0x36, 0x7f}},
                 {0, 1}},
};

typedef struct {
    GUID scheme;
    DWORD ac[COUNT], dc[COUNT];
} Plan;

static void check(DWORD error, const char *operation, const char *name) {
    if (error == ERROR_SUCCESS)
        return;
    fprintf(stderr, "energy: %s %s: Windows error %lu\n", operation, name, error);
    exit(EXIT_FAILURE);
}

static GUID active_scheme(void) {
    GUID *id = NULL;
    check(PowerGetActiveScheme(NULL, &id), "read", "active power scheme");
    GUID result = *id;
    LocalFree(id);
    return result;
}

static Plan read_plan(GUID scheme) {
    Plan plan = {.scheme = scheme};
    for (int i = 0; i < COUNT; ++i) {
        check(PowerReadACValueIndex(NULL, &scheme, &GUID_PROCESSOR_SETTINGS_SUBGROUP, &settings[i].id,
                                    &plan.ac[i]),
              "read AC", settings[i].name);
        check(PowerReadDCValueIndex(NULL, &scheme, &GUID_PROCESSOR_SETTINGS_SUBGROUP, &settings[i].id,
                                    &plan.dc[i]),
              "read DC", settings[i].name);
    }
    return plan;
}

static enum Mode mode_of(const Plan *plan) {
    enum Mode mode;
    if (IsEqualGUID(&plan->scheme, &schemes[QUIET]))
        mode = QUIET;
    else if (IsEqualGUID(&plan->scheme, &schemes[PERF]))
        mode = PERF;
    else
        return CUSTOM;
    for (int i = 0; i < COUNT; ++i)
        if (plan->ac[i] != settings[i].value[mode] || plan->dc[i] != settings[i].value[mode])
            return CUSTOM;
    return mode;
}

static void activate(enum Mode mode, const Plan *current) {
    const GUID *scheme = &schemes[mode];
    Plan plan = IsEqualGUID(&current->scheme, scheme) ? *current : read_plan(*scheme);
    WCHAR name[] = L"Energy Perf";
    check(PowerWriteFriendlyName(NULL, &schemes[PERF], NULL, NULL, (UCHAR *)name, sizeof(name)), "rename",
          "performance plan");
    for (int i = 0; i < COUNT; ++i) {
        DWORD value = settings[i].value[mode];
        if (plan.ac[i] != value)
            check(PowerWriteACValueIndex(NULL, scheme, &GUID_PROCESSOR_SETTINGS_SUBGROUP, &settings[i].id,
                                         value),
                  "write AC", settings[i].name);
        if (plan.dc[i] != value)
            check(PowerWriteDCValueIndex(NULL, scheme, &GUID_PROCESSOR_SETTINGS_SUBGROUP, &settings[i].id,
                                         value),
                  "write DC", settings[i].name);
    }
    check(PowerSetActiveScheme(NULL, scheme), "activate", labels[mode]);
    GUID active = active_scheme();
    if (!IsEqualGUID(&active, scheme)) {
        fprintf(stderr, "energy: could not activate the %s power scheme\n", labels[mode]);
        exit(EXIT_FAILURE);
    }
}

static int oem_method(IWbemServices *services, BSTR path, BSTR class_name, int mode) {
    BSTR method = SysAllocString(mode ? L"SetPowerMode" : L"GetPowerMode");
    IWbemClassObject *type = NULL, *signature = NULL, *input = NULL, *output = NULL;
    VARIANT value = {0};
    int result = -1;
    if (!method)
        return -1;
    if (mode) {
        VARIANT power = {.vt = VT_UI1, .bVal = (BYTE)mode};
        if (FAILED(IWbemServices_GetObject(services, class_name, 0, NULL, &type, NULL)) ||
            FAILED(IWbemClassObject_GetMethod(type, method, 0, &signature, NULL)) || !signature ||
            FAILED(IWbemClassObject_SpawnInstance(signature, 0, &input)) ||
            FAILED(IWbemClassObject_Put(input, L"PowerMode", 0, &power, 0)))
            goto cleanup;
    }
    if (SUCCEEDED(IWbemServices_ExecMethod(services, path, method, 0, NULL, input, &output, NULL)) &&
        output &&
        SUCCEEDED(IWbemClassObject_Get(output, mode ? L"ResultStatus" : L"CurrentPowerMode", 0, &value, NULL,
                                       NULL)) &&
        value.vt != VT_NULL && SUCCEEDED(VariantChangeType(&value, &value, 0, VT_I4)))
        result = (int)value.lVal;
cleanup:
    VariantClear(&value);
    if (output)
        IWbemClassObject_Release(output);
    if (input)
        IWbemClassObject_Release(input);
    if (signature)
        IWbemClassObject_Release(signature);
    if (type)
        IWbemClassObject_Release(type);
    SysFreeString(method);
    return result;
}

static int oem_mode(int requested) {
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)))
        return -1;
    IWbemLocator *locator = NULL;
    IWbemServices *services = NULL;
    IEnumWbemClassObject *instances = NULL;
    IWbemClassObject *instance = NULL;
    BSTR space = SysAllocString(L"ROOT\\WMI"), name = SysAllocString(L"PowerSwitchInterface");
    VARIANT path = {0};
    ULONG count = 0;
    int mode = -1;
    if (!space || !name ||
        FAILED(CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT,
                                    RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL)) ||
        FAILED(CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator,
                                (void **)&locator)) ||
        FAILED(IWbemLocator_ConnectServer(locator, space, NULL, NULL, NULL, 0, NULL, NULL, &services)) ||
        FAILED(CoSetProxyBlanket((IUnknown *)services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, NULL,
                                 RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE)) ||
        FAILED(IWbemServices_CreateInstanceEnum(
            services, name, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &instances)) ||
        FAILED(IEnumWbemClassObject_Next(instances, 3000, 1, &instance, &count)) || count != 1 ||
        FAILED(IWbemClassObject_Get(instance, L"__RELPATH", 0, &path, NULL, NULL)) || path.vt != VT_BSTR)
        goto cleanup;
    if (requested) {
        int status = oem_method(services, path.bstrVal, name, requested);
        if (status > 0)
            fprintf(stderr, "energy: OEM SetPowerMode returned %d\n", status);
    }
    mode = oem_method(services, path.bstrVal, name, 0);
cleanup:
    VariantClear(&path);
    if (instance)
        IWbemClassObject_Release(instance);
    if (instances)
        IEnumWbemClassObject_Release(instances);
    if (services)
        IWbemServices_Release(services);
    if (locator)
        IWbemLocator_Release(locator);
    SysFreeString(name);
    SysFreeString(space);
    CoUninitialize();
    return mode;
}

static void print_value(DWORD index, const char *const *names, size_t count) {
    if (index < count)
        fputs(names[index], stdout);
    else
        printf("%lu", index);
}

static void print_plan(const Plan *plan) {
    DWORD bytes = 0;
    DWORD result = PowerReadFriendlyName(NULL, &plan->scheme, NULL, NULL, NULL, &bytes);
    if (result != ERROR_MORE_DATA)
        check(result, "read", "plan name size");
    WCHAR *name = calloc((size_t)bytes / sizeof(WCHAR) + 1, sizeof(WCHAR));
    if (!name)
        check(ERROR_OUTOFMEMORY, "allocate", "plan name");
    check(PowerReadFriendlyName(NULL, &plan->scheme, NULL, NULL, (UCHAR *)name, &bytes), "read", "plan name");
    printf("energy: %s (", labels[mode_of(plan)]);
    HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(output, &mode)) {
        DWORD length = (DWORD)wcslen(name), written;
        if (fflush(stdout) != 0)
            check(ERROR_WRITE_FAULT, "flush", "standard output");
        if (!WriteConsoleW(output, name, length, &written, NULL))
            check(GetLastError(), "print", "plan name");
        if (written != length)
            check(ERROR_WRITE_FAULT, "print", "plan name");
    } else {
        int size = WideCharToMultiByte(CP_UTF8, 0, name, -1, NULL, 0, NULL, NULL);
        if (!size)
            check(GetLastError(), "encode", "plan name");
        char *utf8 = malloc((size_t)size);
        if (!utf8)
            check(ERROR_OUTOFMEMORY, "allocate", "UTF-8 plan name");
        if (!WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, size, NULL, NULL))
            check(GetLastError(), "encode", "plan name");
        fputs(utf8, stdout);
        free(utf8);
    }
    free(name);
}

static void print_status(const Plan *plan, int oem) {
    static const char *const boost[] = {"disabled", "enabled", "aggressive", "efficient",
                                        "efficient-aggressive"};
    static const char *const cooling[] = {"passive", "active"};
    static const char *const modes[] = {"balance", "performance", "silence"};
    print_plan(plan);
    printf(", min %lu%%/%lu%%, EPP %lu%%/%lu%%, boost ", plan->ac[MINIMUM], plan->dc[MINIMUM], plan->ac[EPP],
           plan->dc[EPP]);
    print_value(plan->ac[BOOST], boost, _countof(boost));
    printf(", CPPC window %.0fms, cooling ", nearbyint(plan->ac[WINDOW] / 1000.0));
    print_value(plan->ac[COOLING], cooling, _countof(cooling));
    if (oem >= 0) {
        printf(", OEM mode ");
        print_value((DWORD)oem, modes, _countof(modes));
    }
    puts(")");
}

int main(int argc, char **argv) {
    if (argc > 2 ||
        (argc == 2 && strcmp(argv[1], "perf") && strcmp(argv[1], "quiet") && strcmp(argv[1], "status"))) {
        fputs("usage: energy [perf|quiet|status]\n", stderr);
        return 2;
    }
    Plan plan = read_plan(active_scheme());
    int oem;
    if (argc == 2 && strcmp(argv[1], "status") == 0) {
        oem = oem_mode(0);
    } else {
        bool performance = argc == 1 ? mode_of(&plan) == QUIET : strcmp(argv[1], "perf") == 0;
        enum Mode mode = performance ? PERF : QUIET;
        activate(mode, &plan);
        oem = oem_mode(performance ? 1 : 2);
        plan = read_plan(active_scheme());
        if (mode_of(&plan) != mode) {
            fprintf(stderr, "energy: %s settings did not take effect\n", labels[mode]);
            return EXIT_FAILURE;
        }
    }
    print_status(&plan, oem);
    return EXIT_SUCCESS;
}
