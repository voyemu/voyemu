#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void (*Callback)(void);
typedef struct {
    Callback change, loaded, log;
} OemCallbacks;

static OemCallbacks registered;
static void *(*worker)(void *);
static int allow_observation = 1;
static int native_result;
static int inline_load;
static unsigned init_calls, forwarded_loads, publications;
static const char *expected_name;

static void loaded(void) {
    assert(publications == 0);
    ++forwarded_loads;
}

static void changed(void) {}

static void logged(void) {}

static int native_initialize(void *callbacks, const char *name) {
    assert(!strcmp(name, expected_name));
    registered = *(OemCallbacks *)callbacks;
    ++init_calls;

    if (inline_load && registered.loaded) {
        registered.loaded();
        assert(!worker && !publications);
    }

    return native_result;
}

void *fixture_dlopen(const char *path, int mode) {
    assert((!strcmp(path, "/lib64/libsettingpers.so.0") || !strcmp(path, "/lib64/libmcdif.so.0")) &&
           mode == 2);

    return &registered;
}

static void *hmi_init;

void *fixture_dlsym(void *library, const char *symbol) {
    if (!strcmp(symbol, "Mcdif_init")) {
        return hmi_init;
    }

    assert(library == &registered && !strcmp(symbol, "libsettingpers_initialize"));

    return (void *)native_initialize;
}

char *fixture_getenv(const char *key) {
    return allow_observation && !strcmp(key, "VOYEMU_QNX_SETTING_READY") ? "1" : NULL;
}

int fixture_getpid(void) {
    return 17;
}

int fixture_pthread_create(int *thread, const void *attributes, void *(*entry)(void *),
                           void *argument) {
    assert(!worker && !attributes && !argument);
    assert(init_calls == 1);

    worker = entry;
    *thread = 23;

    return 0;
}

int fixture_pthread_detach(int thread) {
    assert(thread == 23);

    return 0;
}

int fixture_usleep(unsigned micros) {
    assert(micros > 0);

    return 1;
}

static void fixture_emit(const char *line) {
    assert(forwarded_loads == 1);
    assert(!strcmp(line, "QIP SETTING OEM-LOADED pid=17\n"));
    ++publications;
}

static void copy(void *destination, const void *source, unsigned bytes) {
    memcpy(destination, source, bytes);
}

#define QGFX_SETTING_READY 1
#define dlopen fixture_dlopen
#define dlsym fixture_dlsym
#define getenv fixture_getenv
#define getpid fixture_getpid
#define pthread_create fixture_pthread_create
#define pthread_detach fixture_pthread_detach
#define usleep fixture_usleep
#define emit fixture_emit
#define QGFX_HMIG 1
#define pthread_self hmi_tid
typedef unsigned long long u64;
static struct {
    u64 magic, event;
} page = {1, 0}, *hmi_page = &page;

int hmi_tid(void) {
    return 55;
}

#include "setting_trace.c"

static SettingCallbacks received;
static unsigned calls, responses, registrations;
static int callback_rc;

static int native_hmi(const char *name, const SettingCallbacks *callbacks, void *context) {
    assert(!strcmp(name, "HMIG") && !context);
    received = *callbacks;
    ++registrations;

    return 0;
}

static int scene(unsigned message, unsigned source, void *data, unsigned bytes, void *context) {
    assert((message == 41 || message == 42) && context == &page && !(page.event & 7));
    assert(bytes == (message == 41 ? 4u : 0u));
    ++calls;

    if (source && responses) {
        for (unsigned i = 0; i < responses; ++i) {
            hmi_reply(message == 41 ? 62 : 63, 7, 18, 4, data ? *(unsigned *)data : 0, 0);
        }
    }

    return callback_rc;
}

static void observe_scene(void) {
    SettingCallbacks original = {scene, NULL};

    hmi_init = (void *)native_hmi;
    assert(!Mcdif_init("HMIG", &original, NULL) && registrations == 1 && received.message != scene);
    unsigned type = 1;
    assert(!received.message(41, 18, &type, 4, &page) && page.event == 15); // no response
    responses = 1;
    assert(!received.message(41, 18, &type, 4, &page) && page.event == 17);
    type = 2;
    assert(!received.message(41, 18, &type, 4, &page) && page.event == 26);
    assert(!received.message(42, 18, NULL, 0, &page) && page.event == 35);
    type = 1;
    assert(!received.message(41, 7, &type, 4, &page) && page.event == 47);
    callback_rc = -4;
    assert(received.message(41, 18, &type, 4, &page) == -4 && page.event == 55);
    responses = 2;
    assert(received.message(41, 18, &type, 4, &page) == -4 && (page.event & 7) == 7);
    assert(calls == 7 && registrations == 1);
    responses = 1;
    callback_rc = 0;
    assert(!received.message(41, 18, &type, 4, &page) && (page.event & 7) == 1);
    hmi_reply(62, 7, 18, 4, 1, 0); /* no matching callback */
    assert((page.event & 7) == 7 && calls == 8);
    assert(!Mcdif_init("HMIG", &original, NULL) && registrations == 2 && !page.magic);
}

int main(int argc, char **argv) {
    observe_scene();
    assert(argc == 2);
    const char *scenario = argv[1];
    OemCallbacks original = {changed, loaded, logged};
    allow_observation = strcmp(scenario, "disabled") != 0;
    expected_name = !strcmp(scenario, "foreign") ? "other" : "mset";
    const int untouched = !allow_observation || strcmp(expected_name, "mset") != 0;
    const int missing = !strcmp(scenario, "missing");

    inline_load = !strcmp(scenario, "inline") || !strcmp(scenario, "rejected");
    native_result = !strcmp(scenario, "rejected") ? 7 : 0;

    if (missing) {
        original.loaded = NULL;
    }

    assert(libsettingpers_initialize(&original, expected_name) == native_result);
    assert(init_calls == 1);
    assert(registered.change == changed && registered.log == logged);

    if (untouched || missing) {
        assert(registered.loaded == original.loaded && !worker && !publications);

        return 0;
    }

    assert(registered.loaded != original.loaded);
    assert(forwarded_loads == (unsigned)inline_load && !publications);

    if (native_result) {
        assert(!worker);

        return 0;
    }

    assert(worker);

    if (!strcmp(scenario, "delayed")) {
        registered.loaded();
    }

    worker(NULL);
    assert(publications == (unsigned)(strcmp(scenario, "never") != 0));

    if (publications) {
        worker(NULL);
        assert(publications == 1);
    }

    return 0;
}
