#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdarg.h>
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
static void *(*heartbeat)(void *);
static void *heartbeat_page;
static unsigned markers, joins, allocations, registrations, ticks, replies, locks;
static int pid = 17, in_init, short_write;
static const char *ivicast = "1";

static int native_reply(unsigned msg, unsigned src, unsigned dst, void *data, unsigned bytes) {
    assert((msg == 62 || msg == 63) && src == 7 && dst == 18 && data && bytes == 4);
    ++replies;

    return 0;
}

void *fixture_dlsym(void *library, const char *symbol) {
    if (!strcmp(symbol, "Mcdif_init")) {
        return hmi_init;
    }

    if (!strcmp(symbol, "Mcdif_issue_msg")) {
        return (void *)native_reply;
    }

    assert(library == &registered && !strcmp(symbol, "libsettingpers_initialize"));

    return (void *)native_initialize;
}

char *fixture_getenv(const char *key) {
    if (!strcmp(key, "QGFX_IVICAST")) {
        return (char *)ivicast;
    }

    if (!strcmp(key, "QGFX_MCD_TRACE")) {
        return "1";
    }

    return allow_observation && !strcmp(key, "VOYEMU_QNX_SETTING_READY") ? "1" : NULL;
}

int fixture_getpid(void) {
    return pid;
}

int fixture_pthread_create(int *thread, const void *attributes, void *(*entry)(void *),
                           void *argument) {
    if (argument) {
        assert(!heartbeat && !attributes && !in_init);
        heartbeat = entry;
        heartbeat_page = argument;
        *thread = 24;

        return 0;
    }

    assert(!worker && !attributes);
    assert(init_calls == 1);

    worker = entry;
    *thread = 23;

    return 0;
}

int fixture_pthread_detach(int thread) {
    assert(thread == 23);

    return 0;
}

int fixture_pthread_join(int thread, void **result) {
    assert(thread == 24 && !result && pid == 17);
    ++joins;

    return 0;
}

int fixture_snprintf(char *buffer, unsigned long capacity, const char *format, ...) {
    va_list args;

    va_start(args, format);
    int rc = vsnprintf(buffer, capacity, format, args);
    va_end(args);

    return rc;
}

#define QGFX_SETTING_READY 1
#define dlopen fixture_dlopen
#define dlsym fixture_dlsym
#define getenv fixture_getenv
#define getpid fixture_getpid
#define pthread_create fixture_pthread_create
#define pthread_detach fixture_pthread_detach
#define usleep fixture_usleep
#define pthread_join fixture_pthread_join
#define pthread_self hmi_tid
#undef snprintf
#define snprintf fixture_snprintf
#define write fixture_write
#define posix_memalign fixture_memalign
#define mlock fixture_mlock
#define munlock fixture_munlock
#define mem_offset fixture_offset
#define __get_errno_ptr fixture_errno
#define QGFX_HMIG 1
#define QGFX_NAV_TRACE 1
/* Do not bind the guest clock alias to the host C library. */
#define __asm__(symbol) __asm__("fixture_clock")
#include "mcd_observer.c"
#undef __asm__

static HmiPage page;
static SettingCallbacks received, original_hmi;
static unsigned calls, responses;
static int callback_rc, nested;

int hmi_tid(void) {
    return 55;
}

int *fixture_errno(void) {
    return &native_result;
}

int hmi_clock(int clock, u64 *stamp) {
    assert(clock == 2);
    stamp[0] = 1;
    stamp[1] = 2;

    return 0;
}

int fixture_memalign(void **memory, usize alignment, usize size) {
    assert(alignment == 4096 && size == 4096);
    ++allocations;
    *memory = &page;

    return 0;
}

int fixture_mlock(const void *memory, usize bytes) {
    assert(memory == &page && bytes == 4096 && !locks);
    ++locks;

    return 0;
}

int fixture_munlock(const void *memory, usize bytes) {
    assert(memory == &page && bytes == 4096 && locks == 1 && !page.magic);
    --locks;

    return 0;
}

int fixture_offset(const void *memory, int fd, usize bytes, i64 *address, usize *span) {
    assert(memory == &page && fd == -1 && bytes == 4096);
    *address = 0x40001000;
    *span = 4096;

    return 0;
}

long fixture_write(int fd, const void *data, usize bytes) {
    if (fd == 3) {
        const char expected[] = "QIVI 40001000 17 1000000002\n";
        assert(bytes == sizeof(expected) - 1 && !memcmp(data, expected, bytes));
        ++markers;
        assert(!in_init && registrations == 1 && heartbeat && page.heartbeat && locks == 1);
        assert(page.pid == 17 && page.generation == 1000000002 &&
               page.magic == 0x3147494d484956ULL);

        return (long)bytes - short_write;
    }

    assert(fd == 2 && forwarded_loads == 1);
    assert(!strcmp(data, "QIP SETTING OEM-LOADED pid=17\n"));
    ++publications;

    return (long)bytes;
}

static int native_hmi(const char *name, const SettingCallbacks *callbacks, void *context) {
    assert(!context);
    ++registrations;

    if (callbacks) {
        received = *callbacks;
    }

    if (callbacks != &original_hmi && callbacks) {
        assert(!strcmp(name, "HMIG") && !heartbeat && !markers && !page.heartbeat);
        in_init = 1;

        if (nested) {
            assert(!Mcdif_init(name, &original_hmi, NULL));
        } else {
            unsigned type = 1;
            assert(!received.message(41, 18, &type, 4, &page));
            assert(calls == 1 && page.event == 15 && !markers && !heartbeat);
        }

        in_init = 0;
    }

    return native_result;
}

static int scene(unsigned message, unsigned source, void *data, unsigned bytes, void *context) {
    assert((message == 41 || message == 42) && context == &page);
    assert(pid != 17 || !(page.event & 7));
    assert(bytes == (message == 41 ? 4u : 0u));
    ++calls;

    if (source && responses) {
        for (unsigned i = 0; i < responses; ++i) {
            unsigned type = data ? *(unsigned *)data : 0;
            assert(!Mcdif_issue_msg(message == 41 ? 62 : 63, 7, 18, &type, 4));
        }
    }

    return callback_rc;
}

static void observe_scene(void) {
    unsigned type = 1;

    assert(page.event == 15 && calls == 1); // inline callback without a response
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
    assert(!Mcdif_issue_msg(62, 7, 18, &type, 4)); /* no matching callback */
    assert((page.event & 7) == 7 && calls == 8 && replies == 9);
    assert(mcd_count == 10 && mcd_records[9].message == 62 && mcd_records[9].pid == 17);
    assert(!mcd_records[9].word0 && !mcd_records[9].word1); // metadata only
    assert(!Mcdif_init("HMIG", &original_hmi, NULL) && registrations == 2 && !page.magic);
    assert(received.message == scene && markers == 1);
}

int fixture_usleep(unsigned micros) {
    assert(micros > 0);

    if (micros != 20000) {
        return 1;
    }

    ++ticks;
    assert(markers == 1 && page.heartbeat == ticks && ticks <= 2);

    if (ticks == 2) {
        observe_scene();
    }

    return 0;
}

static void observe_registration(const char *mode) {
    assert(!markers && !heartbeat && !allocations);
    hmi_init = (void *)native_hmi;
    original_hmi = (SettingCallbacks){scene, NULL};
    const int foreign = !strcmp(mode, "foreign");
    const int missing = !strcmp(mode, "missing");

    if (!strcmp(mode, "absent")) {
        ivicast = NULL;
    } else if (!strcmp(mode, "zero")) {
        ivicast = "0";
    } else if (!strcmp(mode, "disabled")) {
        ivicast = "10";
    }

    const int disabled = !ivicast || strcmp(ivicast, "1") != 0;
    native_result = !strcmp(mode, "rejected") ? -5 : 0;
    nested = !strcmp(mode, "never");
    short_write = !strcmp(mode, "delayed");
    assert(Mcdif_init(foreign ? "HMIG2" : "HMIG", missing ? NULL : &original_hmi, NULL) ==
           native_result);
    assert(registrations == 1u + nested && !markers);

    if (disabled || foreign || missing || native_result || nested) {
        assert(!heartbeat && !page.magic);

        if (disabled || foreign || missing) {
            assert(!allocations && (missing || received.message == scene));
        }

        return;
    }

    assert(heartbeat && heartbeat_page == &page && received.message != scene);
    /* A fork inherits the proxy and thread ID, but not the owner's thread. */
    pid = 18;
    unsigned type = 1;
    responses = 1;
    assert(!received.message(41, 18, &type, 4, &page));
    hmi_finish();
    assert(calls == 2 && replies == 1 && page.event == 15 && page.magic && !joins);
    pid = 17;
    --calls;
    replies = responses = 0;
    heartbeat(heartbeat_page);
    assert(markers == 1 && !locks && !page.magic && ticks == (short_write ? 0u : 2u));
    hmi_finish();
    assert(joins == 1);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    const char *scenario = argv[1];
    observe_registration(scenario);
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

    if (!inline_load && strcmp(scenario, "never") != 0) {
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
