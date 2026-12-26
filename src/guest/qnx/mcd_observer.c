/* Keep the writable load segment file-backed for the OEM loader. */
static volatile unsigned observer_file_data __attribute__((used)) = 1;
/* Dedicated non-graphics preload: forward OEM Mcdif, export only observations. */
#include "observer_transport.inc"
extern void *dlopen(const char *, int), *dlsym(void *, const char *);
extern char *getenv(const char *);
extern int getpid(void);
extern int pthread_create(int *, const void *, void *(*)(void *), void *),
        pthread_join(int, void **);
/* One read-only observation per polling cycle. Never reuse the RPC packet: its
 * trace drain can block for seconds and the HMI console is redirected. */
#ifdef QGFX_HMIG
typedef struct {
    u64 magic, pid, generation, heartbeat, event;
} HmiPage;
static HmiPage *hmi_page;
static int hmi_thread;
static unsigned hmi_created, hmi_state;
enum {
    HMI_PENDING = 1,
    HMI_ACTIVE,
    HMI_REJECTED
};
extern int hmi_clock(int, u64 *) __asm__("clock_gettime");

/* Published once, never recycled: OEM callbacks can outlive Mcdif_init. A
 * fork inherits neither ownership of the physical page nor a joinable thread. */
static HmiPage *hmi_owner(void) {
    HmiPage *page = __atomic_load_n(&hmi_page, __ATOMIC_ACQUIRE);

    return page && page->pid == (unsigned)getpid() ? page : 0;
}

static int hmi_observing(void) {
    HmiPage *page = hmi_owner();

    return page && __atomic_load_n(&page->magic, __ATOMIC_ACQUIRE);
}

static void hmi_reject(void) {
    __atomic_exchange_n(&hmi_state, HMI_REJECTED, __ATOMIC_ACQ_REL);
    HmiPage *page = hmi_owner();

    if (page) {
        __atomic_store_n(&page->magic, 0, __ATOMIC_RELEASE);
    }
}

static int hmi_announce(HmiPage *page) {
    i64 address = 0;
    usize span = 0;

    if (mem_offset(page, -1, 4096, &address, &span) || span < 4096 || address < 0x40000000LL ||
        address >= 0x240000000LL || (address & 4095)) {
        return 0;
    }

    char marker[128];
    int n = snprintf(marker, sizeof(marker), "QIVI %llx %llu %llu\n", (u64)address, page->pid,
                     page->generation);

    /* Never retry a partial line or hide a second independent OEM owner. */
    return n > 0 && n < (int)sizeof(marker) && hmi_observing() && write(3, marker, (usize)n) == n;
}

static void *hmi_alive(void *arg) {
    HmiPage *page = arg;

    if (!hmi_observing()) {
        return 0;
    }

    /* Materialize the private page after any fork inside OEM initialization,
     * before resolving its physical address. The first sample must be live. */
    __atomic_add_fetch(&page->heartbeat, 1, __ATOMIC_RELEASE);

    if (mlock(page, 4096)) {
        hmi_reject();

        return 0;
    }

    if (!hmi_announce(page)) {
        hmi_reject();
    }

    while (__atomic_load_n(&page->magic, __ATOMIC_ACQUIRE)) {
        usleep(20000);

        if (__atomic_load_n(&page->magic, __ATOMIC_ACQUIRE)) {
            __atomic_add_fetch(&page->heartbeat, 1, __ATOMIC_RELEASE);
        }
    }

    munlock(page, 4096);

    return 0;
}

static int hmi_prepare(void) {
    const char *flag = getenv("QGFX_IVICAST");
    void *memory = 0;
    u64 stamp[2] = {0};
    int pid = getpid();

    if (!flag || flag[0] != '1' || flag[1] || pid <= 0 || hmi_clock(2, stamp) ||
        (!stamp[0] && !stamp[1]) || posix_memalign(&memory, 4096, 4096) || !memory) {
        return 0;
    }

    HmiPage *page = memory;
    *page = (HmiPage){0x3147494d484956ULL, (unsigned)pid, stamp[0] * 1000000000ULL + stamp[1], 0,
                      0};

    __atomic_store_n(&hmi_page, page, __ATOMIC_RELEASE);

    return 1;
}

static void hmi_start(int rc) {
    HmiPage *page = hmi_owner();
    unsigned pending = HMI_PENDING;

    if (rc || !page || !__atomic_load_n(&page->magic, __ATOMIC_ACQUIRE) ||
        !__atomic_compare_exchange_n(&hmi_state, &pending, HMI_ACTIVE, 0, __ATOMIC_ACQ_REL,
                                     __ATOMIC_ACQUIRE) ||
        pthread_create(&hmi_thread, 0, hmi_alive, page)) {
        hmi_reject();

        return;
    }

    __atomic_store_n(&hmi_created, 1, __ATOMIC_RELEASE);
}

__attribute__((destructor)) static void hmi_finish(void) {
    if (hmi_owner()) {
        hmi_reject();

        if (__atomic_exchange_n(&hmi_created, 0, __ATOMIC_ACQ_REL)) {
            pthread_join(hmi_thread, 0);
        }
    }
}

static void hmi_reply(unsigned, unsigned, unsigned, unsigned, unsigned, int);
#endif
#include "mcd_trace.c"
#include "setting_observe.c"
#include "setting_trace.c"
#define QGFX_SETTING_OBSERVER observe_setting_state
#include "mcd_observer_worker.c"
