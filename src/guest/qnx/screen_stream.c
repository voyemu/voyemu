/* The Screen exporter probes only host challenged identities, never target RPC pages. */
#ifndef QGFX_SCREEN_LIVENESS_TEST
extern int stream_owner_kill(int, int) __asm__("kill");
#else
extern int stream_owner_kill(int, int);
#endif
static u64 stream_owner_reported_generation, stream_owner_reported_challenge;

static void stream_owner_liveness(void) {
    u64 census[44];
    unsigned bytes = 0;

    acquire();
    u64 ok = call(367, 0, 0, 0, 0);

    if (ok && packet && packet->out_len <= sizeof(census)) {
        bytes = packet->out_len;
        copy(census, packet->data, bytes);
    }

    release();

    if (bytes < 32 || bytes % 8 || census[0] != 1 || !census[1] || !census[2] || census[3] > 8 ||
        bytes != 32 + census[3] * 40) {
        return;
    }

    if (census[1] == stream_owner_reported_generation &&
        census[2] == stream_owner_reported_challenge) {
        return;
    }

    /* Validate the complete census before any PID probe or death report. */
    for (u64 i = 0; i < census[3]; i++) {
        const u64 *owner = census + 4 + i * 5;

        if (!owner[0] || !owner[1] || (owner[1] & 4095) || !owner[2] || !owner[3] ||
            owner[3] > 0x7fffffffULL || !owner[4]) {
            return;
        }
    }

    for (u64 i = 0; i < census[3]; i++) {
        const u64 *owner = census + 4 + i * 5;
        const int rc = stream_owner_kill((int)owner[3], 0), error = *__get_errno_ptr();

        if (rc != -1 || error != 3) {
            continue; /* EPERM, EINTR and a reused live PID prove no death. */
        }

        u64 args[] = {census[1], census[2], owner[0], owner[1], owner[2],
                      owner[3],  owner[4],  (u64)-1,  3};
        stream_owner_reported_generation = census[1];
        stream_owner_reported_challenge = census[2];
        acquire();
        (void)call(368, args, 9, 0, 0);
        release();

        return; // One receipt consumes this challenge.
    }
}

static void stream_owner_liveness_after_export(unsigned exported) {
    if (exported) {
        stream_owner_liveness();
    }
}

#ifndef QGFX_SCREEN_LIVENESS_TEST
#include "stream_pacing.h"
/* Verified OEM AArch64 libc: monotonic clock id 2; two 64-bit timespec fields. */
typedef struct {
    u64 seconds, nanoseconds;
} StreamTimespec;
_Static_assert(sizeof(StreamTimespec) == 16 && __builtin_offsetof(StreamTimespec, nanoseconds) == 8,
               "QNX AArch64 timespec ABI");
extern int clock_gettime(int, StreamTimespec *);

static int stream_monotonic_ns(u64 *result) {
    StreamTimespec time;

    return clock_gettime(2, &time) == 0 && stream_time_ns(time.seconds, time.nanoseconds, result);
}

/* Keep the original screenshot's pixmap alive and relay repeated OEM reads. */
static void *captured_display, *captured_buffer;
static unsigned screen_stream_exported;

static unsigned stream_limit(const char *text) {
    if (!text || !*text) {
        return 0;
    }

    unsigned n = 0;

    for (unsigned i = 0; text[i]; i++) {
        if (i >= 6 || text[i] < '0' || text[i] > '9') {
            return 0;
        }

        n = n * 10 + (unsigned)(text[i] - '0');
    }

    return n >= 1 && n <= 216000 ? n : 0;
}

static int stream_continuous(const char *text) {
    static const char expected[] = "continuous";

    if (!text) {
        return 0;
    }

    for (unsigned i = 0; i < sizeof(expected); i++) {
        if (text[i] != expected[i]) {
            return 0;
        }
    }

    return 1;
}

static int stream_frame_enabled(u64 frame, unsigned limit, int continuous) {
    return frame > 0 && frame < 0x100000000ULL && (continuous || frame <= limit);
}

static void *screen_original(const char *name) {
    static void *library;

#ifdef QGFX_PASSION_ROOT_IMAGEFS
    if (!library) {
        library = dlopen("/lib64/libscreen.so.1", 2);
    }
#else
    if (!library) {
        library = dlopen("/proc/boot/lib64/libscreen.so.1", 2);
    }
#endif

    return library ? dlsym(library, name) : 0;
}

static void factory_display_once(void);

int screen_read_display(void *display, void *buffer, int count, const int *rects, int flags) {
    int (*native)(void *, void *, int, const int *, int) = screen_original("screen_read_display");

    if (!native || native == screen_read_display) {
        return -1;
    }

    ivc_probe_once();
    factory_display_once(); /* OEM factory self-check switch-on before this frame flows. */
    int rc = native(display, buffer, count, rects, flags);

    if (!rc && (stream_limit(getenv("QGFX_SCREEN_STREAM")) ||
                stream_continuous(getenv("QGFX_SCREEN_STREAM")))) {
        captured_display = display;
        captured_buffer = buffer;
    }

    return rc;
}

static u32 stream_u32(const unsigned char *p) {
    return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static int stream_header(const unsigned char *p) {
    return p[0] == 'B' && p[1] == 'M' && stream_u32(p + 10) == 54 && stream_u32(p + 14) == 40 &&
           stream_u32(p + 18) == 1920 && stream_u32(p + 22) == (u32)-720 && p[26] == 1 && !p[27] &&
           p[28] == 32 && !p[29] && !stream_u32(p + 30);
}

#ifdef QGFX_QINGGAN11_MCU
#include "screen_navigation.h"
_Static_assert(sizeof(struct ScreenNavOffer) == 24, "NAV offer layout");
typedef struct {
    unsigned char *memory;
    usize size;
    u64 handle;
} StreamStorage;

static void stream_discard(StreamStorage *s) {
    if (s->memory) {
        drop_blob(s->handle);
        munlock(s->memory, s->size);
        free(s->memory);
        *s = (StreamStorage){0};
    }
}

static int stream_reserve(StreamStorage *s, usize bytes, int direction) {
    if (s->size == bytes && s->handle) {
        return 1;
    }

    stream_discard(s);
    unsigned char *p = malloc(bytes);

    if (!p) {
        return 0;
    }

    __builtin_memset(p, 0, bytes);

    if (mlock(p, bytes)) {
        free(p);

        return 0;
    }

    *s = (StreamStorage){p, bytes, register_memory(p, bytes, direction)};

    if (!s->handle) {
        stream_discard(s);

        return 0;
    }

    return 1;
}

/* The missing NAV video producer is an ordinary Screen client. gmbackend's
 * surface_load_surface_info parses property 20 using %x, NOT the symbolic
 * name in hmimgr.conf. Only the manager sets visibility, order and opacity. */
typedef struct {
    StreamStorage input;
    void *context, *window;
    int (*destroy_window)(void *), (*destroy_context)(void *);
    u64 show, posted;
    int buffers_failed;
} NavClient;

static int nav_create_buffers(NavClient *nav) {
    nav->buffers_failed = screen_create_window_buffers(nav->window, 2) != 0;

    return !nav->buffers_failed;
}

/* Under the RPC lock. An unconfirmed close can leave the old front on the
 * display, even across pixmaps. Neither retry the handles nor capture it. */
static int nav_close_failed;

static void nav_close(NavClient *nav) {
    if (nav->window && nav->destroy_window(nav->window)) {
        nav_close_failed = 1;
    }

    if (nav->context && nav->destroy_context(nav->context)) {
        nav_close_failed = 1;
    }

    stream_discard(&nav->input);
    *nav = (NavClient){.buffers_failed = nav->buffers_failed && !nav_close_failed};
}

static int nav_open(NavClient *nav, int *size) {
    int (*context)(void **, int) = screen_original("screen_create_context");
    int (*window)(void **, void *) = screen_original("screen_create_window");
    int (*name)(void *, int, int, const char *) = screen_original("screen_set_window_property_cv");
    int (*property)(void *, int, int *) = screen_original("screen_get_context_property_iv");
    nav->destroy_window = screen_original("screen_destroy_window");
    nav->destroy_context = screen_original("screen_destroy_context");
    static const char id[] = "0x10201000";
    int count = 0;

    if (!context || !window || !name || !property || !nav->destroy_window ||
        !nav->destroy_context || context(&nav->context, 0) || !nav->context ||
        property(nav->context, 59, &count) || count != 1 || window(&nav->window, nav->context) ||
        !nav->window || name(nav->window, 20, sizeof(id) - 1, id) ||
        screen_set_window_property_iv(nav->window, 40, size) ||
        screen_set_window_property_iv(nav->window, 5, size) || !nav_create_buffers(nav)) {
        return 0;
    }

    return 1;
}

/* gmbackend only applies START to an existing surface. Late creation loads
 * visibility=0 from hmimgr.conf, not the last START. Register the empty slot
 * without posting a buffer, changing visibility, issuing a read or a receipt. */
static void nav_prepare(NavClient *nav) {
    if (nav_close_failed || transport_error) {
        return;
    }

    const char *p = getenv("QGFX_NAV_INPUT");
    int size[2] = {0};
    nav->buffers_failed = 0;

    for (int i = 0; i < 2; ++i) {
        if (!p || *p < '1' || *p > '9') {
            return;
        }

        while (*p >= '0' && *p <= '9') {
            size[i] = 10 * size[i] + *p++ - '0';

            if (size[i] > (i ? 720 : 1920)) {
                return;
            }
        }

        if (*p++ != (i ? 0 : 'x')) {
            return;
        }
    }

    int (*flush)(void *, int) = screen_original("screen_flush_context");
    int visible = -1;

    if (!flush || !nav_open(nav, size) || flush(nav->context, 0) ||
        screen_get_window_property_iv(nav->window, 54, &visible) || visible) {
        nav_close(nav);
        emit("QG3 NAV slot-unavailable\n");
    } else {
        emit("QG3 NAV slot-empty\n");
    }
}

/* A superseded invitation cannot be retried. Keep the window that received
 * START, but retire any previous front buffer before the next capture. */
static int nav_reset_buffers(NavClient *nav) {
    nav->posted = 0;
    nav->buffers_failed = screen_destroy_window_buffers(nav->window) != 0;

    return !nav->buffers_failed && nav_create_buffers(nav);
}

static int nav_empty(NavClient *nav) {
    return !nav->posted || nav_reset_buffers(nav);
}

/* Runs under the caller's RPC lock BEFORE screen_read_display. The bitmap
 * registration is only a disjointness/sequence fence, never a source. */
static int nav_present(NavClient *nav, struct ScreenNavOffer offer, u64 original, u64 frame,
                       u64 *retried_show) {
    if (!offer.show || !offer.number || !offer.width || offer.width > 1920 || !offer.height ||
        offer.height > 720) {
        return 0;
    }

    const char *input = getenv("QGFX_NAV_INPUT");
    char expected[24];
    snprintf(expected, sizeof(expected), "%ux%u", offer.width, offer.height);

    if (!input || __builtin_strcmp(input, expected) != 0) {
        return 0;
    }

    /* Retry once per show, only on a fresh invitation. The replacement
     * starts hidden; only the manager can give it another START. */
    if (!nav->window && nav->buffers_failed && !transport_error && *retried_show != offer.show) {
        *retried_show = offer.show;
        nav_prepare(nav);
    }

    /* A new offer generation need not imply another manager START.
     * Retire the old front before comparing generation-local numbers. */
    if (!nav->window || (nav->show != offer.show && !nav_empty(nav))) {
        return 0;
    }

    nav->show = offer.show;

    if (nav->posted == offer.number) {
        return 1;
    }

    if (nav->posted > offer.number) {
        return 0;
    }

    if (!stream_reserve(&nav->input, (usize)offer.width * offer.height * 4, 1)) {
        /* Local pressure costs this invitation, not the manager's START. */
        return !transport_error && nav_empty(nav);
    }

    u64 args[] = {nav->input.handle, original, frame, offer.show, offer.number};
    u64 ticket = call(ScreenNavRead, args, 5, 0, 0);
    int size[] = {(int)offer.width, (int)offer.height};

    if (!ticket) {
        return nav_empty(nav);
    }

    void *buffer = 0, *pixels = 0;
    int stride = 0, format = 0, actual[2] = {0};

    if (first_render_buffer(nav->window, &buffer) || !buffer ||
        screen_get_buffer_property_iv(buffer, 5, actual) || actual[0] != size[0] ||
        actual[1] != size[1] || screen_get_buffer_property_iv(buffer, 14, &format) || format != 8 ||
        screen_get_buffer_property_iv(buffer, 44, &stride) || stride <= 0 ||
        screen_get_buffer_property_pv(buffer, 34, &pixels) ||
        !screen_nav_rows(pixels, (unsigned)stride, nav->input.memory, offer.width, offer.height)) {
        return 0;
    }

    u64 check[] = {ticket, screen_nav_checksum(pixels, offer.width, offer.height, stride, 1), 0};
    int rect[] = {0, 0, size[0], size[1]}, visible = 0;

    if (!call(ScreenNavCommit, check, 2, 0, 0)) {
        return nav_empty(nav);
    }

    if (screen_post_window(nav->window, buffer, 1, rect, 0)) {
        return 0;
    }

    check[2] = !screen_get_window_property_iv(nav->window, 54, &visible) && visible == 1;

    if (!call(ScreenNavReceipt, check, 3, 0, 0)) {
        /* Even the first post has a front now, but no accepted number. */
        return !transport_error && nav_reset_buffers(nav);
    }

    nav->posted = offer.number;

    return 1;
}
#endif

int screen_destroy_pixmap(void *pixmap) {
    int (*destroy)(void *) = screen_original("screen_destroy_pixmap");

    if (!destroy || destroy == screen_destroy_pixmap) {
        return -1;
    }

    unsigned frames = stream_limit(getenv("QGFX_SCREEN_STREAM"));
    int continuous = stream_continuous(getenv("QGFX_SCREEN_STREAM"));
    int (*get_pixmap)(void *, int, void **) = screen_original("screen_get_pixmap_property_pv");
    int (*get_pointer)(void *, int, void **) = screen_original("screen_get_buffer_property_pv");
    int (*get_integer)(void *, int, int *) = screen_original("screen_get_buffer_property_iv");
    int (*capture)(void *, void *, int, const int *, int) = screen_original("screen_read_display");
    void *buffer = 0, *pixels = 0;
    int stride = 0, format = 0;

    if ((!frames && !continuous) || !captured_display || !captured_buffer || !get_pixmap ||
        !get_pointer || !get_integer || !capture) {
        return destroy(pixmap);
    }

    if (get_pixmap(pixmap, 37, &buffer) || buffer != captured_buffer ||
        get_pointer(buffer, 34, &pixels) || !pixels || get_integer(buffer, 44, &stride) ||
        stride < 7680 || stride > 65536 || get_integer(buffer, 14, &format) || format != 8) {
        emit("QG3 STREAM fail=buffer\n");

        return destroy(pixmap);
    }

    unsigned char header[54];
    int fd = open("/log/oem-screen.bmp", 0);

    if (fd < 0) {
        return destroy(pixmap);
    }

    long file_size = lseek(fd, 0, 2);
    int valid = file_size == 5529654 && lseek(fd, 0, 0) == 0 && read(fd, header, 54) == 54;
    close(fd);

    if (!valid || !stream_header(header)) {
        emit("QG3 STREAM fail=header\n");

        return destroy(pixmap);
    }

    usize bytes = 5529654;
#ifdef QGFX_PASSION_ROOT_IMAGEFS
    unsigned char *memory = qsm_allocate(bytes);
#else
    unsigned char *memory = malloc(bytes);
#endif

    if (!memory) {
        return destroy(pixmap);
    }

    extern void *memcpy(void *, const void *, usize);
    extern void *memset(void *, int, usize);
    memset(memory, 0, bytes);
    memcpy(memory, header, 54);
    /* Touch and lock the complete owned transfer once; never register arbitrary RAM. */
#ifndef QGFX_PASSION_ROOT_IMAGEFS
    if (mlock(memory, bytes)) {
        free(memory);

        return destroy(pixmap);
    }
#endif
    acquire();
    u64 blob = register_memory(memory, bytes, 0);
    release();
#ifdef QGFX_QINGGAN11_MCU
    NavClient nav = {0};
    int reset_closed = 0, idle = 0;
    u64 retried_show = 0;
    struct ScreenNavOffer offer = {0};
#endif
    StreamPacing pacing = {0};
    unsigned pacing_warned = 0;

    if (blob) {
        for (u64 frame = 1; stream_frame_enabled(frame, frames, continuous); frame++) {
            stream_owner_liveness_after_export(screen_stream_exported);
#ifdef QGFX_QINGGAN11_MCU
            if ((!nav.window && (reset_closed ? idle : frame % 32 == 1)) || offer.show ||
                nav.show) {
                acquire();

                int changed = nav.show && nav.show != offer.show;

                if ((offer.show || nav.show) &&
                    !nav_present(&nav, offer, blob, frame, &retried_show)) {
                    const int reset = nav.window && nav.buffers_failed;
                    nav_close(&nav);
                    reset_closed |= reset && !nav_close_failed && !transport_error;
                }

                /* Register once on the first confirmed idle reply after a reset.
                 * Active offers still use only nav_present's per-show retry. */
                if (!nav.window && (!offer.show || (changed && !nav.buffers_failed))) {
                    reset_closed = 0;
                    nav_prepare(&nav);
                } else if (nav.window) {
                    reset_closed = 0;
                }

                if (nav_close_failed) {
                    release();
                    break;
                }

                release();
            }
#endif

            if (capture(captured_display, buffer, 0, 0, 0)) {
                break;
            }

#ifdef QGFX_QINGGAN11_MCU
            if (frame % 32 == 1) {
                u64 read_ns = 0;
                int timed = stream_monotonic_ns(&read_ns);
                char line[192];
                snprintf(
                        line, sizeof(line),
                        "QG3 MASK read=%u pid=%d stride=%d fmt=%d a=%u qnx_read_ns=%llu level=DEBUG\n",
                        (unsigned)frame, getpid(), stride, format,
                        screen_alpha_signature(pixels, stride, 1920, 720),
                        (unsigned long long)(timed ? read_ns : 0));
                emit(line);
            }
#endif

            for (unsigned y = 0; y < 720; y++) {
                memcpy(memory + 54 + (usize)y * 7680, (unsigned char *)pixels + (usize)y * stride,
                       7680);
            }

            u64 now = 0;
            int clock_ok = stream_monotonic_ns(&now);
            StreamPacingWait wait = stream_pacing_wait(&pacing, clock_ok, now);

            if (wait.failed && !pacing_warned) {
                pacing_warned = 1;
                emit("QG3 STREAM clock-fallback=1\n");
            }

            if (wait.delay_us) {
                usleep(wait.delay_us);
            }

            acquire();
            clock_ok = stream_monotonic_ns(&now);

            if (!stream_pacing_commit(&pacing, clock_ok, now) && !pacing_warned) {
                pacing_warned = 1;
                emit("QG3 STREAM clock-fallback=1\n");
            }

            u64 args[] = {blob, bytes, frame};
            u64 ok = call(354, args, 3, 0, 0);
#ifdef QGFX_QINGGAN11_MCU
            idle = ok && packet && !packet->out_len && !transport_error;
            offer = (struct ScreenNavOffer){0};

            if (ok && packet && packet->out_len == sizeof(offer)) {
                copy(&offer, packet->data, sizeof(offer));
            }
#endif
            release();

            if (!ok) {
                break;
            }

            screen_stream_exported++;
        }
    }

    acquire();
#ifdef QGFX_QINGGAN11_MCU
    nav_close(&nav);
#endif
    drop_blob(blob);
    release();
#ifdef QGFX_PASSION_ROOT_IMAGEFS
    qgfx_memory_release(memory, bytes);
#else
    munlock(memory, bytes);
    free(memory);
#endif

    char line[96];
    snprintf(line, sizeof(line), "QG3 STREAM exported=%u\n", screen_stream_exported);
    emit(line);

    return destroy(pixmap);
}
#endif
