/* Scoped observers around original mset callbacks/writes; forward each call exactly once. */
extern int strcmp(const char *, const char *);
typedef int (*SettingMessage)(unsigned, unsigned, void *, unsigned, void *);
typedef int (*SettingWork)(unsigned, void *);
typedef struct {
    SettingMessage message;
    SettingWork work;
} SettingCallbacks;
static SettingCallbacks setting_original, setting_proxy;
static unsigned setting_registered;

static int setting_trace_enabled(void) {
    const char *f = getenv("QGFX_SETTING_OBSERVE");

    return f && f[0] == '1' && !f[1];
}

static int setting_message(unsigned message, unsigned source, void *data, unsigned bytes,
                           void *context) {
    unsigned words[2] = {0, 0};

    if (data && bytes == 8) {
        copy(words, data, 8);
    }

    if ((message == 23 || message == 24) && data && bytes == 8 && words[0] == 3 && words[1] <= 1) {
        char text[192];
        snprintf(text, sizeof(text),
                 "QG3 SETTING received-msg=%u source=%u bytes=%u value=%u pid=%d\n", message,
                 source, bytes, words[1], getpid());
        emit(text);
    }

    return setting_original.message(message, source, data, bytes, context);
}

static int setting_work(unsigned state, void *context) {
    char text[128];

    snprintf(text, sizeof(text), "QG3 SETTING work-state=%u pid=%d\n", state, getpid());
    emit(text);

    return setting_original.work(state, context);
}

#ifdef QGFX_HMIG
/* Free 7.3.1: Gauge 18 -> HMIG 7. The reply follows commitChanges but
 * does NOT say that either setter succeeded, or that a frame was seen. */
extern int pthread_self(void);
static SettingCallbacks hmi_original, hmi_proxy;
static unsigned hmi_answer;
static int hmi_caller;

static void hmi_cancel(void) {
    u64 old = __atomic_load_n(&hmi_page->event, __ATOMIC_ACQUIRE);

    if (!__atomic_compare_exchange_n(&hmi_page->event, &old, (old | 7) + 8, 0, __ATOMIC_RELEASE,
                                     __ATOMIC_RELAXED)) {
        /* Concurrent writers make even the event order indeterminate. */
        __atomic_store_n(&hmi_page->magic, 0, __ATOMIC_RELEASE);
    }
}

static void hmi_reply(unsigned msg, unsigned src, unsigned dst, unsigned bytes, unsigned type,
                      int rc) {
    unsigned value = 7;

    if (src == 7 && dst == 18 && bytes == 4 && rc >= 0 &&
        __atomic_load_n(&hmi_caller, __ATOMIC_ACQUIRE) == pthread_self()) {
        if (msg == 62 && (type == 1 || type == 2)) {
            value = type;
        } else if (msg == 63 && !type) {
            value = 3;
        }
    }

    unsigned none = 0;

    if (!__atomic_compare_exchange_n(&hmi_answer, &none, value, 0, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE) ||
        value == 7) {
        hmi_cancel();
    }
}

static int hmi_message(unsigned msg, unsigned src, void *data, unsigned bytes, void *context) {
    if ((msg != 41 && msg != 42) || !hmi_observing()) {
        return hmi_original.message(msg, src, data, bytes, context);
    }

    unsigned type = 0;

    if (src == 18 && msg == 41 && bytes == 4 && data) {
        copy(&type, data, 4);

        if (type != 1 && type != 2) {
            type = 0;
        }
    } else if (src == 18 && msg == 42 && !bytes) {
        type = 3;
    }

    u64 previous = __atomic_load_n(&hmi_page->event, __ATOMIC_ACQUIRE);
    int idle = 0;

    if (!__atomic_compare_exchange_n(&hmi_caller, &idle, pthread_self(), 0, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE)) {
        hmi_cancel();

        return hmi_original.message(msg, src, data, bytes, context);
    }

    __atomic_store_n(&hmi_answer, 0, __ATOMIC_RELEASE);
    u64 busy = (previous & ~7ULL) + 8;

    if (!__atomic_compare_exchange_n(&hmi_page->event, &previous, busy, 0, __ATOMIC_RELEASE,
                                     __ATOMIC_RELAXED)) {
        __atomic_store_n(&hmi_page->magic, 0, __ATOMIC_RELEASE);
    }

    int rc = hmi_original.message(msg, src, data, bytes, context);

    if (!hmi_observing()) {
        return rc;
    }

    unsigned state = !rc && type && __atomic_load_n(&hmi_answer, __ATOMIC_ACQUIRE) == type ? type
                                                                                           : 7;
    __atomic_compare_exchange_n(&hmi_page->event, &busy, busy | state, 0, __ATOMIC_RELEASE,
                                __ATOMIC_RELAXED);
    __atomic_store_n(&hmi_caller, 0, __ATOMIC_RELEASE);

    return rc;
}

static int hmi_work(unsigned state, void *context) {
    if (hmi_observing()) {
        hmi_cancel();
    }

    return hmi_original.work(state, context);
}
#endif

int Mcdif_init(const char *name, const SettingCallbacks *callbacks, void *context) {
    void *library = dlopen("/lib64/libmcdif.so.0", 2);

    int (*native)(const char *, const SettingCallbacks *,
                  void *) = library ? dlsym(library, "Mcdif_init") : 0;

    if (!native || native == Mcdif_init) {
        return -1;
    }

#ifdef QGFX_HMIG
    if (name && !strcmp(name, "HMIG")) {
        unsigned unbound = 0;

        if (!__atomic_compare_exchange_n(&hmi_state, &unbound, HMI_PENDING, 0, __ATOMIC_ACQ_REL,
                                         __ATOMIC_ACQUIRE) ||
            !callbacks || !callbacks->message || context || !hmi_prepare()) {
            hmi_reject();

            return native(name, callbacks, context);
        }

        /* The OEM may call back inline. Only its successful return confirms ownership. */
        hmi_original = *callbacks;
        hmi_proxy = (SettingCallbacks){hmi_message, callbacks->work ? hmi_work : 0};
        int rc = native(name, &hmi_proxy, context);
        hmi_start(rc);

        return rc;
    }
#endif

    if (!setting_trace_enabled() || !name || strcmp(name, "mset") != 0 || !callbacks ||
        setting_registered) {
        return native(name, callbacks, context);
    }

    setting_original = *callbacks;
    setting_proxy.message = callbacks->message ? setting_message : 0;
    setting_proxy.work = callbacks->work ? setting_work : 0;
    setting_registered = 1;
    int rc = native(name, &setting_proxy, context);
    char text[128];
    snprintf(text, sizeof(text), "QG3 SETTING original-init-rc=%d pid=%d\n", rc, getpid());
    emit(text);

    return rc;
}

int libsettingpers_setSettingValue(unsigned item, void *data, unsigned bytes) {
    void *library = dlopen("/lib64/libsettingpers.so.0", 2);

    int (*native)(unsigned, void *,
                  unsigned) = library ? dlsym(library, "libsettingpers_setSettingValue") : 0;

    if (!native || native == libsettingpers_setSettingValue) {
        return -1;
    }

    unsigned value = 0, selected = setting_trace_enabled() && item == 3 && data && bytes >= 1 &&
                                   bytes <= sizeof(value);

    if (selected) {
        copy(&value, data, bytes);
    }

    int rc = native(item, data, bytes);

    if (selected) {
        char text[192];
        snprintf(text, sizeof(text),
                 "QG3 SETTING write-item=%u bytes=%u value=%u original-rc=%d pid=%d\n", item, bytes,
                 value, rc, getpid());
        emit(text);
    }

    return rc;
}

#ifdef QGFX_SETTING_READY
/* The libsettingpers ABI of Free 6.0.3, 6.11.1 and 7.3.1 copies three pointer slots. Only the
 * loaded callback is invoked here; keep the original change and log pointers untouched. */
typedef void (*SettingLoaded)(void);
typedef struct {
    SettingLoaded change, loaded, log;
} SettingPersistenceCallbacks;
_Static_assert(sizeof(SettingPersistenceCallbacks) == 3 * sizeof(SettingLoaded),
               "Free settings callback ABI");
extern int pthread_detach(int);

enum {
    SETTING_BOUND = 1,
    SETTING_LOADED = 2,
    SETTING_INITIALIZED = 4,
    SETTING_REJECTED = 8,
    SETTING_REPORTED = 16
};
static unsigned persistence_state;
static SettingLoaded persistence_loaded;
static SettingPersistenceCallbacks persistence_callbacks;

static void setting_loaded(void) {
    persistence_loaded();
    __atomic_fetch_or(&persistence_state, SETTING_LOADED, __ATOMIC_RELEASE);
}

void *voyemu_qnx_setting_ready_v1(void *argument) {
    (void)argument;
    const unsigned ready = SETTING_BOUND | SETTING_LOADED | SETTING_INITIALIZED;

    for (unsigned attempt = 0; attempt < 160; ++attempt) {
        unsigned state = __atomic_load_n(&persistence_state, __ATOMIC_ACQUIRE);

        if (state == ready &&
            __atomic_compare_exchange_n(&persistence_state, &state, ready | SETTING_REPORTED, 0,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            char text[64];
            snprintf(text, sizeof(text), "QIP SETTING OEM-LOADED pid=%d\n", getpid());
            emit(text);

            break;
        }

        if ((state & (SETTING_REPORTED | SETTING_REJECTED)) || usleep(25000)) {
            break;
        }
    }

    return 0;
}

static void *setting_ready_bind(void *callbacks, const char *name) {
    const char *enabled = getenv("VOYEMU_QNX_SETTING_READY");
    const SettingPersistenceCallbacks *original = callbacks;

    if (!enabled || strcmp(enabled, "1") != 0 || !name || strcmp(name, "mset") != 0 || !original ||
        !original->loaded) {
        return callbacks;
    }

    unsigned unbound = 0;

    if (!__atomic_compare_exchange_n(&persistence_state, &unbound, SETTING_BOUND, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_or(&persistence_state, SETTING_REJECTED, __ATOMIC_RELEASE);

        return callbacks;
    }

    persistence_loaded = original->loaded;
    persistence_callbacks = *original;
    persistence_callbacks.loaded = setting_loaded;

    return &persistence_callbacks;
}

static void setting_ready_initialized(void *callbacks, int rc) {
    if (callbacks != &persistence_callbacks) {
        return;
    }

    __atomic_fetch_or(&persistence_state, rc ? SETTING_REJECTED : SETTING_INITIALIZED,
                      __ATOMIC_RELEASE);

    if (!rc) {
        int worker;

        if (!pthread_create(&worker, 0, voyemu_qnx_setting_ready_v1, 0)) {
            (void)pthread_detach(worker);
        }
    }
}
#endif

int libsettingpers_initialize(void *callbacks, const char *name) {
    void *library = dlopen("/lib64/libsettingpers.so.0", 2);

    int (*native)(void *, const char *) = library ? dlsym(library, "libsettingpers_initialize") : 0;

    if (!native || native == libsettingpers_initialize) {
        return -1;
    }

    unsigned selected = setting_trace_enabled();

    if (selected) {
        char text[128];
        snprintf(text, sizeof(text), "QG3 SETTING pers-init=enter pid=%d\n", getpid());
        emit(text);
    }

#ifdef QGFX_SETTING_READY
    callbacks = setting_ready_bind(callbacks, name);
#endif
    int rc = native(callbacks, name);
#ifdef QGFX_SETTING_READY
    setting_ready_initialized(callbacks, rc);
#endif

    if (selected) {
        char text[128];
        snprintf(text, sizeof(text), "QG3 SETTING pers-init=exit original-rc=%d pid=%d\n", rc,
                 getpid());
        emit(text);
    }

    return rc;
}
