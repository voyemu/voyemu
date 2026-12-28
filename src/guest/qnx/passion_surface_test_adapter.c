/* Compile the actual full frontend as C, including its lookup table. */
#define QGFX_PASSION_ROOT_IMAGEFS 1
#define QGFX_WRAPPER_TEST 1
#define QSM_TEST 1
#define QGFX_INITIALIZER
#define QBW_ENTRY_TEST 1
#define QGFX_CAPTURE_ENTRY_TEST 1
#define __asm__(name)
#define write qgfx_test_write
#define usleep qgfx_test_usleep
#define dlopen qgfx_test_dlopen
#define dlsym qgfx_test_dlsym
#define getenv qgfx_test_getenv
/* The QNX aliases of hab_socket_qnx.c exist only on the guest; like hab_socket_qnx.test.c the
 * host adapter routes them to the tested libc replacements above (never into the real system
 * calls the frontend is denied to make) so the guest ABI and every source check stay untouched.
 * qhb_poll and qhb_errno get explicit test bodies below the include: QhbPoll converts to the
 * host pollfd and the guest errno stays the adapter's isolated cell. */
#define QHB_TEST 1
#define qhb_env getenv
#define qhb_dlopen dlopen
#define qhb_dlsym dlsym
#define qhb_close close
#define qhb_read read
#define qhb_write write
#define qhb_sleep usleep
#define qhb_errno __get_errno_ptr
#include "passion_front_entry.c"
#undef qhb_close
#undef qhb_read
#undef qhb_write
#undef getenv
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>

/* QhbPoll and the host pollfd share the pinned 8-byte layout; the wait path of the guest
 * socket backend still goes through the explicit conversion of the checked template. */
int qhb_poll(QhbPoll *p, unsigned n, int timeout) {
    return poll((struct pollfd *)p, n, timeout);
}

static u64 expected_selector, remote_result;
static unsigned calls, last_op, last_count;
static u64 last_args[4];

enum {
    pitch = 7688,
    frame_bytes = 7680 * 720,
    bmp_bytes = 54 + frame_bytes
};
static unsigned char rgba[2][frame_bytes], pixels[2][pitch * 720];
static unsigned char scratch[(bmp_bytes + 4095) & ~4095];
static int width = 1920, height = 720, format = 8, stride = pitch;
static int failed_get, null_pixels, failed_post, nested_swap, failed_alloc;
static unsigned reads, posts, mappings, registrations, exports, drops, failed_op;
static int replacement, destroy_at_get, destroy_at_post, destroy_at_alloc, in_screen;
static void destroy_during_swap(void);
static unsigned readback_drops, unmaps, expected_exports;

char *qgfx_test_getenv(const char *name) {
    return !strcmp(name, "QGFX_PRESENT_EXPORT") ? "1" : 0;
}

void *qgfx_test_dlopen(const char *name, int flags) {
    assert(flags == 2);

    return !strcmp(name, "/lib64/libscreen.so.1") ? window_surfaces : 0;
}

static int unexpected_create(void *window, int count) {
    (void)window;
    (void)count;
    assert(0);

    return -1;
}

void *qgfx_test_dlsym(void *library, const char *name) {
    assert(library == window_surfaces && !strcmp(name, "screen_create_window_buffers"));

    return (void *)unexpected_create;
}

u64 test_remote(Packet *p, u32 op, const u64 *args, unsigned count, const void *input,
                unsigned bytes) {
    if (op == 70) {
        assert(p && count == 1 && args[0] == expected_selector && !input && !bytes);
    }

    last_op = op;
    last_count = count;

    for (unsigned i = 0; i < 4; i++) {
        last_args[i] = i < count ? args[i] : 0;
    }

    calls++;

    switch (op) {
    case 8:
        return (u64)&replacement;
    case 11:
    case 69:
        return op != failed_op;
    case 24:
        assert(count == 7 && args[6] >= 1 && args[6] <= 2);
        reads++;

        return failed_op == op ? 0 : args[2] * args[3] * 4;
    case 40:
        if (args[1]) {
            assert(count == 2 && args[0] == frame_bytes && args[1] == 1 && failed_op == 40);

            return 0;
        }

        assert(count == 2 && args[0] == bmp_bytes && !args[1]);
        registrations++;
        break;
    case 41:
        assert(count == 2 && args[0] == 17 && args[1] == 1 && input && bytes == 16);
        break;
    case 354:
        assert(count == 3 && args[0] == 17 && args[1] == bmp_bytes && !args[2]);
        assert(scratch[54] == rgba[0][2]);
        exports++;
        break;
    case 42:
        if (args[0] == 1) {
            /* Stop at an early drop, before simulating any release. */
            assert(!in_screen && !readback_drops && !unmaps);
            assert(count == 1 && exports == expected_exports && drops == expected_exports);
            readback_drops++;

            return 1;
        }

        assert(count == 1 && args[0] == 17);
        drops++;
        break;
    default:
        return remote_result;
    }

    if (failed_op == op) {
        transport_error = 1;

        return 0;
    }

    return op == 40 ? 17 : 1;
}

static char written[4096];
static usize written_bytes;

long qgfx_test_write(int fd, const void *p, usize bytes) {
    assert(fd == 2 && written_bytes + bytes < sizeof(written));
    memcpy(written + written_bytes, p, bytes);
    written_bytes += bytes;

    return (long)bytes;
}

int qgfx_test_usleep(unsigned delay) {
    (void)delay;
    assert(0);

    return -1;
}

int *__get_errno_ptr(void) {
    static int error;

    return &error;
}

int mem_offset(const void *p, int fd, usize bytes, i64 *address, usize *span) {
    assert(p == scratch && fd == -1 && bytes == bmp_bytes);
    *address = 0x40000000;
    *span = bytes;

    return 0;
}

#define FAIL()                                                                                     \
    do {                                                                                           \
        assert(0);                                                                                 \
        return -1;                                                                                 \
    } while (0)

int qsm_open(const char *n, int f, unsigned m) {
    assert(n == (const char *)-1L && f == 2 && m == 0600);

    if (destroy_at_alloc) {
        assert(api_lock.next == api_lock.serving);
        destroy_at_alloc = 0;
        destroy_during_swap();
    }

    return failed_alloc ? -1 : 7;
}

int qsm_ctl(int f, int c, QsmU64 p, QsmU64 n) {
    assert(f == 7 && c == 1 && !p && (n == sizeof(scratch) || n == frame_bytes));

    return 0;
}

void *qsm_map(void *p, QsmSize n, int prot, int f, int fd, long long o) {
    assert(!p && prot == 0x300 && f == 1 && fd == 7 && !o);

    if (n == frame_bytes) {
        return rgba[0];
    }

    assert(n == sizeof(scratch));
    mappings++;

    return scratch;
}

int qsm_close(int fd) {
    assert(fd == 7);

    return 0;
}

int qsm_unmap(void *p, QsmSize n) {
    /* Record only; the fake mapping always has static storage. */
    assert(p == rgba[0] && n == qsm_extent(frame_bytes));
    assert(!in_screen && readback_drops == (failed_op != 40) && !unmaps);
    assert(window_surfaces[0].window == &window_surfaces[0]);
    assert(api_lock.next == api_lock.serving);
    unmaps++;

    return 0;
}

#define STUB_IV(name)                                                                              \
    int name(void *p, int k, int *v) {                                                             \
        (void)p;                                                                                   \
        (void)k;                                                                                   \
        (void)v;                                                                                   \
        FAIL();                                                                                    \
    }
#define STUB_PV(name)                                                                              \
    int name(void *p, int k, void **v) {                                                           \
        (void)p;                                                                                   \
        (void)k;                                                                                   \
        (void)v;                                                                                   \
        FAIL();                                                                                    \
    }
STUB_IV(screen_get_context_property_iv)
STUB_IV(screen_get_display_property_iv)
STUB_PV(screen_get_context_property_pv)
STUB_PV(screen_get_pixmap_property_pv)

static int buffers[2], *selected;

static void destroy_during_swap(void) {
    in_screen = 1;
    assert(eglDestroySurface(0, rgba[0]) == (failed_op != 11));
    assert(!readback_drops && !unmaps);

    if (failed_op == 11) {
        /* The first swap still owns the live surface. A second must not wait or overwrite it. */
        unsigned before = calls;
        assert(!eglSwapBuffers(0, rgba[0]) && calls == before);
    } else {
        assert(eglCreateWindowSurface(0, 0, &replacement, 0) == &replacement);
        assert(window_surfaces[2].remote == &replacement);
        assert(eglDestroySurface(0, &replacement));
    }

    in_screen = 0;
}

int screen_get_window_property_iv(void *p, int k, int *v) {
    if (p == &replacement) {
        assert(k == 5 || k == 53 || k == 0x30 || k == 14);

        if (k == 5) {
            v[0] = width;
            v[1] = height;
        } else {
            *v = k == 53 ? 1 : (k == 14 ? 8 : 6);
        }

        return 0;
    }

    assert(p == &window_surfaces[0] || p == &window_surfaces[1]);
    assert(k == 53 || k == 0x30 || k == 14);
    *v = k == 53 ? 1 : 0;

    return k == failed_get ? -1 : 0;
}

int screen_set_window_property_iv(void *p, int k, const int *v) {
    assert(p == window_surfaces || p == &replacement);
    assert((k == 0x30 && *v == 6) || (k == 14 && *v == 8));

    return p == window_surfaces && k == 14 ? -1 : 0;
}

int screen_get_window_property_pv(void *p, int k, void **v) {
    assert(k == 0x25);
    selected = &buffers[p == &window_surfaces[1]];
    *v = selected;

    return k == failed_get ? -1 : 0;
}

/* Even a failed getter fills in plausible data: its status must be checked. */
int screen_get_buffer_property_iv(void *p, int k, int *v) {
    assert(p == selected);
    assert(k == 5 || k == 14 || k == 44);

    if (k == 5) {
        v[0] = width;
        v[1] = height;
    } else {
        *v = k == 14 ? format : stride;
    }

    return k == failed_get ? -1 : 0;
}

int screen_get_buffer_property_pv(void *p, int k, void **v) {
    assert(p == selected && k == 0x22);
    *v = null_pixels ? 0 : pixels[p == &buffers[1]];

    if (destroy_at_get) {
        destroy_at_get = 0;
        destroy_during_swap();
    }

    return k == failed_get ? -1 : 0;
}

int screen_set_pixmap_property_iv(void *p, int k, const int *v) {
    (void)p;
    (void)k;
    (void)v;
    FAIL();
}

int screen_create_context(void **p, int f) {
    (void)p;
    (void)f;
    FAIL();
}

int screen_destroy_context(void *p) {
    (void)p;
    FAIL();
}

int screen_create_pixmap(void **p, void *c) {
    (void)p;
    (void)c;
    FAIL();
}

int screen_create_pixmap_buffer(void *p) {
    (void)p;
    FAIL();
}

int screen_destroy_window_buffers(void *p) {
    (void)p;
    FAIL();
}

int screen_post_window(void *p, void *b, int n, const int *r, int f) {
    int i = p == &window_surfaces[1];

    assert(b == &buffers[i] && n == 1 && !f && !r[0] && !r[1] && r[2] == 1920 && r[3] == 720);
    assert(pixels[i][0] == rgba[i][2] && !pixels[i][7680]);
    posts++;
    pixels[i][0] = 0; /* Screen may reuse the buffer immediately. */

    if (destroy_at_post) {
        destroy_at_post = 0;
        destroy_during_swap();
    }

    if (!i && nested_swap) {
        /* Deterministically overlap two surfaces while the first snapshot is in flight. */
        unsigned before = registrations;
        assert(eglSwapBuffers(0, window_surfaces[1].remote));
        assert(registrations == before && scratch[54] == rgba[0][2]);
    }

    return failed_post ? -1 : 0;
}

char **qbw_environ;

char *qbw_getenv(const char *n) {
    (void)n;
    assert(0);

    return 0;
}

int qbw_getpid(void) {
    FAIL();
}

int qbw_getppid(void) {
    FAIL();
}

int *qbw_errno(void) {
    assert(0);

    return 0;
}

int qbw_clock(int c, QbwTimespec *t) {
    (void)c;
    (void)t;
    FAIL();
}

int qbw_nanosleep(const QbwTimespec *a, QbwTimespec *b) {
    (void)a;
    (void)b;
    FAIL();
}

int qbw_spawn(int *p, const char *n, const void *a, const void *b, char *const *v, char *const *e) {
    (void)p;
    (void)n;
    (void)a;
    (void)b;
    (void)v;
    (void)e;
    FAIL();
}

int qbw_waitpid(int p, int *s, int f) {
    (void)p;
    (void)s;
    (void)f;
    FAIL();
}

int qbw_kill(int p, int s) {
    (void)p;
    (void)s;
    FAIL();
}

long qbw_write(int f, const void *p, unsigned long n) {
    (void)f;
    (void)p;
    (void)n;
    FAIL();
}

void qbw_exit(int status) {
    (void)status;
    abort();
}

VoyemuCaptureFile *capture_file_open(const char *p, const char *m) {
    (void)p;
    (void)m;
    assert(0);

    return 0;
}

size_t capture_file_write(const void *p, size_t a, size_t b, VoyemuCaptureFile *f) {
    (void)p;
    (void)a;
    (void)b;
    (void)f;
    assert(0);

    return 0;
}

int capture_file_flush(VoyemuCaptureFile *f) {
    (void)f;
    FAIL();
}

int capture_file_close(VoyemuCaptureFile *f) {
    (void)f;
    FAIL();
}

int capture_file_remove(const char *p) {
    (void)p;
    FAIL();
}

const char *capture_environment(const char *p) {
    (void)p;
    assert(0);

    return 0;
}

void capture_process_exit(int status) {
    (void)status;
    abort();
}

void *mcu_file_open(const char *p, const char *m) {
    (void)p;
    (void)m;
    assert(0);

    return 0;
}

usize mcu_file_write(const void *p, usize a, usize b, void *f) {
    (void)p;
    (void)a;
    (void)b;
    (void)f;
    assert(0);

    return 0;
}

int mcu_file_close(void *f) {
    (void)f;
    FAIL();
}

int qpw_spawn(int *p, const char *n, const void *a, const void *b, char *const *v, char *const *e) {
    (void)p;
    (void)n;
    (void)a;
    (void)b;
    (void)v;
    (void)e;
    FAIL();
}

int qpw_wait(int p, int *s, int f) {
    (void)p;
    (void)s;
    (void)f;
    FAIL();
}

int qpw_kill(int p, int s) {
    (void)p;
    (void)s;
    FAIL();
}

int qpw_sleep(unsigned u) {
    (void)u;
    FAIL();
}

int *qpw_errno(void) {
    assert(0);

    return 0;
}

int qpw_pipe(int *p) {
    (void)p;
    FAIL();
}

int qpw_close(int p) {
    (void)p;
    FAIL();
}

long qpw_read(int p, void *b, unsigned long n) {
    (void)p;
    (void)b;
    (void)n;
    FAIL();
}

int qpw_poll(QpwPoll *p, unsigned n, int t) {
    (void)p;
    (void)n;
    (void)t;
    FAIL();
}

int qpw_actions_init(QpwFileActions *a) {
    (void)a;
    FAIL();
}

int qpw_actions_destroy(QpwFileActions *a) {
    (void)a;
    FAIL();
}

int qpw_actions_dup(QpwFileActions *a, int f, int d) {
    (void)a;
    (void)f;
    (void)d;
    FAIL();
}

int qpw_actions_close(QpwFileActions *a, int f) {
    (void)a;
    (void)f;
    FAIL();
}

static void reject_buffer(void) {
    transport_error = 0;
    assert(!eglSwapBuffers(0, window_surfaces[0].remote) && transport_error);
    assert(!reads && !posts && !mappings && !memcmp(pixels[0], pixels[1], sizeof(pixels[0])));
}

static void test_swap(void) {
    /* Keep full-sized storage even for mismatched metadata. Seed both readback caches so a
     * regression would actually reach the copy and post rather than fail to allocate. */
    for (unsigned i = 0; i < 2; i++) {
        memset(rgba[i], i + 1, frame_bytes);
        window_surfaces[i] = (WindowSurface){.remote = rgba[i],
                                             .window = &window_surfaces[i],
                                             .width = 1920,
                                             .height = 720,
                                             .readback = {rgba[i], frame_bytes, i + 1}};
    }

    width--;
    reject_buffer();
    width++;
    height--;
    reject_buffer();
    height++;
    format = 7;
    reject_buffer();
    format = 8;
    stride = 7679;
    reject_buffer();
    /* One row keeps even the excessive pitch within the backing array. */
    height = window_surfaces[0].height = 1;
    window_surfaces[0].readback.size = 7680;
    stride = 65540;
    reject_buffer();
    height = window_surfaces[0].height = 720;
    window_surfaces[0].readback.size = frame_bytes;
    stride = pitch;
    null_pixels = 1;
    reject_buffer();
    null_pixels = 0;
    const int properties[] = {53, 0x25, 5, 14, 44, 0x22};

    for (unsigned i = 0; i < sizeof(properties) / sizeof(properties[0]); i++) {
        failed_get = properties[i];
        reject_buffer();
    }

    failed_get = 0;
    assert(screen_create_window_buffers(window_surfaces, 2) == -1);
    transport_error = 0;
    failed_alloc = 1;
    assert(eglSwapBuffers(0, rgba[0]) && !transport_error && posts == 1 && !registrations);
    assert(!mappings);
    failed_alloc = 0;
    failed_post = 1;
    assert(!eglSwapBuffers(0, rgba[0]) && transport_error && posts == 2 && !registrations);
    assert(mappings == 1 && scratch[54] == rgba[0][2]);
    failed_post = 0;
    transport_error = 0;
    nested_swap = 1;
    assert(eglSwapBuffers(0, rgba[0]) && !transport_error && posts == 4 && reads == 4);
    assert(mappings == 1 && registrations == 1 && exports == 1 && drops == 1);
    nested_swap = 0;

    /* A rejected registration has no id to drop. Later failures must drop the original id,
     * preserve the transport state and allow the next swap to export. */
    const unsigned failures[] = {40, 41, 354, 42, 0};

    for (unsigned i = 0; i < sizeof(failures) / sizeof(failures[0]); i++) {
        failed_op = failures[i];
        registrations = exports = drops = 0;
        memset(rgba[0], 3 + i, frame_bytes);
        assert(eglSwapBuffers(0, rgba[0]) && !transport_error && posts == 5 + i);
        assert(mappings == 1 && registrations == 1 && drops == (failed_op != 40));
        assert(exports == (failed_op != 40 && failed_op != 41));
    }
}

static void test_destroy_during_swap(void) {
    /* Reuse only the synthetic fixture, never a released mapping. */
    const WindowSurface initial = window_surfaces[0];

    written_bytes = 0;
    failed_op = 69;
    assert(!eglSwapBuffers(0, rgba[0]));

    /* Successful destroy at post (success and failure), or before a failed readback/getter. */
    for (unsigned i = 0; i < 4; i++) {
        if (i) {
            window_surfaces[0] = initial;
        }

        transport_error = 0;
        readback_drops = unmaps = exports = drops = reads = posts = 0;
        expected_exports = i == 0;
        destroy_at_post = i < 2;
        destroy_at_get = i >= 2;
        failed_post = i == 1;
        failed_op = i == 2 ? 24 : 0;
        failed_get = i == 3 ? 0x22 : 0;
        assert(eglSwapBuffers(0, rgba[0]) == (i == 0));
        assert(!destroy_at_post && !destroy_at_get && transport_error == (i != 0));
        assert(reads == (i < 3) && posts == (i < 2));
        assert(readback_drops == 1 && unmaps == 1);
        assert(!window_surfaces[0].window && !window_surfaces[0].readback.memory);
        assert(eglCreateWindowSurface(0, 0, &replacement, 0) == &replacement);
        assert(window_surfaces[0].remote == &replacement);
        assert(eglDestroySurface(0, &replacement));
    }

    /* The first readback can also overlap destroy, before any registration exists. */
    failed_get = 0;
    readback_drops = unmaps = exports = drops = 0;

    for (unsigned mapped = 0; mapped < 2; mapped++) {
        window_surfaces[0] = initial;
        window_surfaces[0].readback = (ReadbackCache){0};
        transport_error = 0;
        destroy_at_alloc = 1;
        failed_alloc = !mapped;
        failed_op = mapped ? 40 : 0;
        assert(!eglSwapBuffers(0, rgba[0]) && transport_error && !destroy_at_alloc);
        assert(!window_surfaces[0].window && !readback_drops && unmaps == mapped);
    }

    window_surfaces[0] = initial;
    unmaps = transport_error = 0;
    failed_op = 11;
    destroy_at_post = 1;
    assert(eglSwapBuffers(0, rgba[0]) && !destroy_at_post);
    assert(!readback_drops && !unmaps);
    failed_op = 0;
    assert(eglSwapBuffers(0, rgba[0]));
    expected_exports = 2;
    assert(eglDestroySurface(0, rgba[0]));
    assert(readback_drops == 1 && unmaps == 1 && !window_surfaces[0].window);
}

int qgfx_passion_surface_test(void) {
    assert(eglGetProcAddress("eglGetCurrentSurface") == (Proc)eglGetCurrentSurface);
    assert(eglGetProcAddress("eglGetDisplay") == (Proc)eglGetDisplay);
    assert(eglGetProcAddress("unknown-valid-name") == 0);
    assert(!strcmp(written, "QG3 PROC unknown=unknown-valid-name level=DEBUG\n"));
    const usize logged = written_bytes;
    EGLSurface (*current)(EGLint) =
            (EGLSurface (*)(EGLint))eglGetProcAddress("eglGetCurrentSurface");
    expected_selector = 0x3059;
    remote_result = 0x123456789abcdef0ULL;
    assert((u64)current(0x3059) == remote_result && calls == 1);
    expected_selector = 0x305a;
    remote_result = 0;
    assert(!current(0x305a) && calls == 2);
    expected_selector = (u64)(i64)-1;
    remote_result = 0;
    assert(!current(-1) && calls == 3);
    /* Qt sets every vec2 uniform through the vector form, and the wire carries vec2 uniforms only
       in the scalar form: untranslated, the call would bypass the shim and the host would keep the
       zero default. */
    assert(eglGetProcAddress("glUniform2fv") == (Proc)glUniform2fv &&
           eglGetProcAddress("glUniform2f") == (Proc)glUniform2f);
    float pair[4] = {0.5f, -0.25f, 1.0f, 2.0f};
    calls = 0;
    glUniform2fv(7, 2, pair);
    assert(calls == 2 && last_op == 188 && last_count == 3 && (i64)last_args[0] == 8 &&
           last_args[1] == fbits(1.0f) && last_args[2] == fbits(2.0f));
    glUniform2fv(9, 0, pair);
    glUniform2fv(9, -1, pair);
    assert(calls == 2);
    transport_error = 0;
    glUniform2fv(0x7fffffff, 2, pair);
    assert(calls == 2 && transport_error);
    transport_error = 0;
    glUniform2fv(5, 1, pair + 2);
    assert(calls == 3 && last_op == 188 && last_count == 3 && (i64)last_args[0] == 5 &&
           last_args[1] == fbits(1.0f) && last_args[2] == fbits(2.0f));
    assert(written_bytes == logged);
    test_swap();
    test_destroy_during_swap();

    return 0;
}
