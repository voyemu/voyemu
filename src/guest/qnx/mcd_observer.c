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
static unsigned hmi_done;
extern int hmi_clock(int, u64 *) __asm__("clock_gettime");

static void *hmi_alive(void *arg) {
    HmiPage *page = arg;

    while (!__atomic_load_n(&hmi_done, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&page->heartbeat, 1, __ATOMIC_RELEASE);
        usleep(20000);
    }

    return 0;
}

__attribute__((constructor)) static void hmi_start(void) {
    const char *flag = getenv("QGFX_IVICAST");
    void *memory = 0;
    i64 address = 0;
    usize span = 0;
    u64 stamp[2] = {0};

    extern void free(void *);

    if (!flag || flag[0] != '1' || flag[1] || hmi_clock(2, stamp) ||
        posix_memalign(&memory, 4096, 4096) || !memory) {
        return;
    }

    /* Materialize a private page before resolving its physical address. */
    HmiPage *page = memory;
    *page = (HmiPage){0x3147494d484956ULL, (unsigned)getpid(), stamp[0] * 1000000000ULL + stamp[1],
                      0, 0};

    if (mlock(memory, 4096)) {
        free(memory);

        return;
    }

    if (mem_offset(memory, -1, 4096, &address, &span) || span < 4096 || address < 0x40000000LL ||
        address >= 0x240000000LL || (address & 4095) ||
        pthread_create(&hmi_thread, 0, hmi_alive, page)) {
        munlock(memory, 4096);
        free(memory);

        return;
    }

    hmi_page = page;
    char marker[128];
    int n = snprintf(marker, sizeof(marker), "QIVI %llx %llu %llu\n", (u64)address, page->pid,
                     page->generation);

    if (n > 0 && n < (int)sizeof(marker)) {
        (void)write(3, marker, (usize)n);
    }
}

__attribute__((destructor)) static void hmi_finish(void) {
    if (hmi_page) {
        __atomic_store_n(&hmi_done, 1, __ATOMIC_RELEASE);
        pthread_join(hmi_thread, 0);
        __atomic_store_n(&hmi_page->magic, 0, __ATOMIC_RELEASE);
    }
}

static void hmi_reply(unsigned, unsigned, unsigned, unsigned, unsigned, int);
#endif
#include "mcd_trace.c"
#include "setting_observe.c"
#include "setting_trace.c"
#define QGFX_SETTING_OBSERVER observe_setting_state
#include "mcd_observer_worker.c"
