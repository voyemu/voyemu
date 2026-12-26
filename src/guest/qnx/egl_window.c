/* Real EGL queries and a CPU presentation boundary using the OEM Screen API. */
extern int screen_get_window_property_iv(void *, int, int *);
extern int screen_set_window_property_iv(void *, int, const int *);
extern int screen_get_window_property_pv(void *, int, void **);
extern int screen_create_window_buffers(void *, int);
extern int screen_destroy_window_buffers(void *);
extern int screen_get_buffer_property_pv(void *, int, void **);
extern int screen_get_buffer_property_iv(void *, int, int *);
extern int screen_post_window(void *, void *, int, const int *, int);
extern void *dlopen(const char *, int);
extern void *dlsym(void *, const char *);
#ifdef QGFX_KANZI_UI
#include "cluster_ui.c"
#endif
/* The guest keeps its display library in the IFS, which it mounts at /proc/boot, while the OEM root
 * it mounts at / carries no libscreen.so.1; one hardcoded path therefore turns a resolvable symbol
 * into a refusal (fail=real-symbol with errno 2). The compile-time path stays first and the IFS
 * copy is the fallback, and the candidate that answered is printed, so the loader's choice is read
 * from the guest instead of assumed. */
static const char *screen_library_paths[] = {
#ifdef QGFX_PASSION_ROOT_IMAGEFS
        "/lib64/libscreen.so.1",
#endif
        "/proc/boot/lib64/libscreen.so.1", 0};

int screen_create_window_buffers(void *window, int count) {
    static int (*native_create)(void *, int);

    if (!native_create) {
        for (unsigned at = 0; screen_library_paths[at] && !native_create; ++at) {
            char note[160];
            void *library = dlopen(screen_library_paths[at], 2);

            if (!library) {
                snprintf(note, sizeof(note), "QG3 SCREEN open-failed path=%s errno=%d\n",
                         screen_library_paths[at], *__get_errno_ptr());
                emit(note);
                continue;
            }

            void *symbol = dlsym(library, "screen_create_window_buffers");

            if (!symbol || symbol == (void *)screen_create_window_buffers) {
                snprintf(note, sizeof(note), "QG3 SCREEN self-symbol path=%s\n",
                         screen_library_paths[at]);
                emit(note);
                continue;
            }

            native_create = (int (*)(void *, int))symbol;
            snprintf(note, sizeof(note), "QG3 SCREEN library=%s\n", screen_library_paths[at]);
            emit(note);
        }
    }

    if (!native_create || native_create == screen_create_window_buffers) {
        emit("QG3 SCREEN fail=real-symbol\n");

        return -1;
    }

    /* Usage and format are the two window properties Screen reads when it builds buffers, so both
     * are set here, before the native create, and not only at the EGL surface boundary: the first
     * create of every window is then already the CPU-readable RGBA one, and eglCreateWindowSurface
     * no longer has to destroy and rebuild it. The original format is printed because it says
     * whether that second build was ever needed. */
    int original = -1, usage = 6, old_format = -1, format = 8;
    int get_rc = screen_get_window_property_iv(window, 0x30, &original),
        get_error = *__get_errno_ptr();
    int get_fmt_rc = screen_get_window_property_iv(window, 0xe, &old_format);
    int set_rc = screen_set_window_property_iv(window, 0x30, &usage),
        set_error = *__get_errno_ptr();
    int set_fmt_rc = screen_set_window_property_iv(window, 0xe, &format);
    char detail[224];
    snprintf(
            detail, sizeof(detail),
            "QG3 SCREEN usage get-rc=%d get-errno=%d old=0x%x set-rc=%d set-errno=%d fmt get-rc=%d "
            "old=%d set-rc=%d new=%d\n",
            get_rc, get_error, original, set_rc, set_error, get_fmt_rc, old_format, set_fmt_rc,
            format);
    emit(detail);

    if (set_rc || set_fmt_rc) {
        return -1;
    }

    int rc = native_create(window, count);
    char text[160];
    snprintf(text, sizeof(text),
             "QG3 SCREEN buffers=%d original-usage=0x%x cpu-usage=6 rc=%d errno=%d\n", count,
             original, rc, *__get_errno_ptr());
    emit(text);

    return rc;
}

static int first_render_buffer(void *window, void **buffer) {
    int count = 0;

    *buffer = 0;

    if (screen_get_window_property_iv(window, 53, &count) || count < 1 || count > 16) {
        return -1;
    }

    void *buffers[16] = {0};

    if (screen_get_window_property_pv(window, 0x25, buffers) || !buffers[0]) {
        return -1;
    }

    *buffer = buffers[0];

    return 0;
}

#include "cached_readback.c"

/* QGFX_PRESENT_EXPORT can relay the real presented GL frame
 * (BGRA, already posted to the Screen window) as one ordered Screen-stream BMP
 * artifact per exported present. This is the honest read-back: pixels that were
 * actually post()-ed, no fabricated scene content. Header/env/sequence logic is
 * unit-tested in present_export.h logic via present_export.test.c. */
static char *qgfx_present_getenv(const char *name) {
    extern char *getenv(const char *);

    return getenv(name);
}

#include "present_export.h"
static unsigned char present_export_busy;

/* Only the scratch owner reads or initializes the cached setting. */
static int present_export_on(void) {
    static unsigned present_export_checked, present_export_active;

#ifdef QGFX_QINGGAN09
    /* The qinggan09 Screen carrier owns the composed frame; individual windows must not claim it.
     */
    const int default_enabled = 0;
#else
    const int default_enabled = 1;
#endif

    if (!present_export_checked) {
        present_export_checked = 1;
        present_export_active = present_export_enabled_value(
                present_export_getenv("QGFX_PRESENT_EXPORT"), default_enabled);
    }

    return present_export_active;
}

/* Never wait for a diagnostic. The owner keeps the snapshot across the Screen post and
 * the complete relay; other windows can still present without touching this mapping. */
static unsigned char *stage_present_frame(const void *pixels, int width, int height, int stride) {
    static unsigned char *bmp;

    if (width != 1920 || height != 720 ||
        __atomic_test_and_set(&present_export_busy, __ATOMIC_ACQUIRE)) {
        return 0;
    }

    if (present_export_on()) {
        /* Allocate lazily: reserving the BMP before Screen creates its buffers can exhaust
         * the guest pool. A failed allocation is retried on the next eligible swap. */
        if (!bmp) {
#ifdef QGFX_PASSION_ROOT_IMAGEFS
            bmp = qsm_allocate(54 + (usize)7680 * 720);
#else
            extern void *malloc(usize);
            bmp = malloc(54 + (usize)7680 * 720);
#endif
        }

        if (present_export_snapshot(bmp, pixels, width, height, stride)) {
            return bmp;
        }
    }

    __atomic_clear(&present_export_busy, __ATOMIC_RELEASE);

    return 0;
}

/* Hold the channel lock from saving the OEM error through cleanup and restoration.
 * A failed diagnostic must neither set nor clear an error from another swap. */
static int export_present_frame(unsigned char *bmp) {
    acquire();
    int saved_error = transport_error;
#ifdef QGFX_PASSION_ROOT_IMAGEFS
    /* Single-copy relay: the scratch was already filled by
     * present_export_snapshot; upload()'s second full-extent copy is gone.
     * Register the scratch mapping itself through the same op40/op41
     * descriptor walk upload() uses, then relay op354 (a[2]==0, outside the
     * carrier's strict sequence namespace) and drop the registration. */
    usize size = 54 + (usize)7680 * 720;
    u64 ra[] = {size, 0};
    u64 id = call(40, ra, 2, 0, 0);

    if (id) {
        usize offset = 0;

        while (offset < size) {
            i64 physical = -1;
            usize span = 0;

            if (mem_offset(bmp + offset, -1, size - offset, &physical, &span) || !span ||
                span > size - offset || physical < 0x40000000LL ||
                (u64)physical + span > 0x31c100000ULL) {
                break;
            }

            u64 descriptors[2] = {(u64)physical, (u64)span};
            u64 da[] = {id, 1};

            if (!call(41, da, 2, descriptors, 16)) {
                break;
            }

            offset += span;
        }

        if (offset < size) {
            /* registration failure: drop the nonzero registration with its own
             * id; never zero. Cleanup result cannot poison the OEM slot. */
            u64 drop[] = {id};
            (void)call(42, drop, 1, 0, 0);
            transport_error = saved_error;
            release();

            return 0;
        }
    }

    if (!id) {
        transport_error = saved_error;
        release();

        return 0;
    }

    u64 args[] = {(u64)id, 54 + 7680u * 720u, 0};
    (void)call(354, args, 3, 0, 0);
    /* restoration order: cleanup first, THEN restore the saved OEM error, so
     * even a failed op42 cannot poison the OEM transport state. */
    u64 da2[] = {id};
    (void)call(42, da2, 1, 0, 0);
    transport_error = saved_error;
    release();

    return 1;
#else
    /* Non-Passion build: exactly the original upload/drop relay path. */
    u64 id = upload(bmp, 54 + 7680 * 720);

    if (!id) {
        transport_error = saved_error;
        release();

        return 0;
    }

    u64 args[] = {(u64)id, 54 + 7680u * 720u, 0};
    (void)call(354, args, 3, 0, 0);
    drop_blob(id);
    transport_error = saved_error;
    release();

    return 1;
#endif
}

#include "screen_pixels.c"

#include "present_logging.h"
typedef struct {
    void *remote, *window;
    int width, height;
    ReadbackCache readback;
    PresentLogState present_log;
    int swapping;
} WindowSurface;
static WindowSurface window_surfaces[16];

/* api_lock protects lookup, publication and ownership. Destroy detaches the remote handle,
 * but the window reserves the slot until the last user has finished disposing the cache. */
static WindowSurface *find_window_surface(EGLSurface surface) {
    for (unsigned i = 0; i < 16; i++) {
        if (surface && window_surfaces[i].remote == surface) {
            return &window_surfaces[i];
        }
    }

    return 0;
}

/* Called without api_lock, only by the exclusive owner of a detached slot. */
static void dispose_window_surface(WindowSurface *w) {
    cache_dispose(&w->readback);
    acquire();
    *w = (WindowSurface){0};
    release();
}

EGLBoolean eglGetConfigs(EGLDisplay d, EGLConfig *configs, EGLint cap, EGLint *count) {
    if (cap < 0 || cap > 256 || !count) {
        return 0;
    }

    acquire();
    u64 a[] = {(u64)d, (u64)cap};
    u64 r = call(60, a, 2, 0, 0);

    if (r && packet->out_len >= 4) {
        copy(count, packet->data, 4);
        int n = *count < cap ? *count : cap;

        if (configs && n > 0 && packet->out_len >= (u32)(4 + n * 8)) {
            copy((void *)configs, packet->data + 4, (usize)n * 8);
        }
    }

    release();

    return r;
}

EGLBoolean eglGetConfigAttrib(EGLDisplay d, EGLConfig cfg, EGLint attr, EGLint *value) {
    acquire();
    u64 a[] = {(u64)d, (u64)cfg, attr};
    u64 r = call(61, a, 3, 0, 0);

    if (r && value && packet->out_len == 4) {
        copy(value, packet->data, 4);
    }

    release();

    return r;
}

EGLContext eglGetCurrentContext(void) {
    acquire();
    u64 r = call(62, 0, 0, 0, 0);
    release();

    return (void *)r;
}

EGLDisplay eglGetCurrentDisplay(void) {
    acquire();
    u64 r = call(63, 0, 0, 0, 0);
    release();

    return (void *)r;
}

#ifdef QGFX_PASSION_ROOT_IMAGEFS
EGLSurface eglGetCurrentSurface(EGLint which) {
    acquire();
    u64 a[] = {(u64)(i64)which};
    u64 r = call(70, a, 1, 0, 0);
    release();

    return (void *)r;
}
#endif

unsigned eglQueryAPI(void) {
    acquire();
    u64 r = call(64, 0, 0, 0, 0);
    release();

    return r;
}

EGLBoolean eglQueryContext(EGLDisplay d, EGLContext ctx, EGLint attr, EGLint *value) {
    acquire();
    u64 a[] = {(u64)d, (u64)ctx, attr};
    u64 r = call(65, a, 3, 0, 0);

    if (r && value && packet->out_len == 4) {
        copy(value, packet->data, 4);
    }

    release();

    return r;
}

EGLBoolean eglQuerySurface(EGLDisplay d, EGLSurface surf, EGLint attr, EGLint *value) {
    acquire();
    u64 a[] = {(u64)d, (u64)surf, attr};
    u64 r = call(66, a, 3, 0, 0);

    if (r && value && packet->out_len == 4) {
        copy(value, packet->data, 4);
    }

    release();

    return r;
}

SCALAR(eglSurfaceAttrib, EGLBoolean, 67, (EGLDisplay d, EGLSurface surf, EGLint attr, EGLint value),
       (u64)d, (u64)surf, (u64)attr, (u64)value)
SCALAR(eglSwapInterval, EGLBoolean, 68, (EGLDisplay d, EGLint interval), (u64)d, (u64)interval)

EGLSurface eglCreateWindowSurface(EGLDisplay d, EGLConfig cfg, void *window, const EGLint *attrs) {
    (void)attrs;
    int size[2] = {0, 0}, usage = 6, format = 8;

    if (!window || screen_get_window_property_iv(window, 5, size) || size[0] <= 0 || size[1] <= 0 ||
        size[0] > 4096 || size[1] > 2160) {
        transport_error = 1;

        return 0;
    }

    /* Rebuild the buffers only when the window does not already hold CPU-path ones. The
     * interposed screen_create_window_buffers sets usage 6 and format 8 before every native
     * create, so buffers that are present here were built for this path already; destroying and
     * recreating them spends a second full buffer set of the screen server's pool for nothing,
     * and the third screen_create_window_buffers of a compositor generation is exactly where the
     * server answered ENOMEM(12). */
    void *buffer = 0;
    int current = -1, current_format = -1;
    int have = !first_render_buffer(window, &buffer) && buffer;

    screen_get_window_property_iv(window, 0x30, &current);
    screen_get_window_property_iv(window, 0xe, &current_format);

    if (have && (current != usage || current_format != format)) {
        screen_destroy_window_buffers(window);
        have = 0;
    }

    if (screen_set_window_property_iv(window, 0x30, &usage) ||
        screen_set_window_property_iv(window, 0xe, &format) ||
        (!have && screen_create_window_buffers(window, 2))) {
        transport_error = 1;

        return 0;
    }

    char note[128];
    snprintf(note, sizeof(note), "QG3 SCREEN surface buffers=%s usage=0x%x fmt=%d\n",
             have ? "kept" : "built", current, current_format);
    emit(note);

    int pbuffer[] = {0x3057, size[0], 0x3056, size[1], 0x3038};
    void *surface = eglCreatePbufferSurface(d, cfg, pbuffer);

    if (!surface) {
        return 0;
    }

    acquire();

    for (unsigned i = 0; i < 16; i++) {
        if (!window_surfaces[i].window) {
            window_surfaces[i] = (WindowSurface){
                    .remote = surface, .window = window, .width = size[0], .height = size[1]};
            release();

            return surface;
        }
    }

    release();
    eglDestroySurface(d, surface);
    transport_error = 1;

    return 0;
}

#include "ign_observe.c"
#include "rpc_refresh.c"
#include "theme_relay.c"

#include "mcd_trace.c"

#include "dlt_tail.c"
#include "mcu_input_relay.c"
#ifdef QGFX_QINGGAN11_MCU
#include "native_mcu_qinggan11.c"
#else
#include "native_mcu_copy.c"
#endif
#include "wheel_menu_relay.c"

#include "mcu_fifo_setup.c"
#include "theme_worker.c"

#include "language_relay.c"
#include "manager_observe.c"
#include "mcd_observer_worker.c"

/* Serialize swap errors with export_present_frame's save/restore pair. */
static EGLBoolean fail_present(void) {
    acquire();
    transport_error = 1;
    release();

    return 0;
}

static EGLBoolean swap_buffers(EGLDisplay d, EGLSurface surface, WindowSurface *w) {
    start_theme_worker();
    start_language_worker();
    refresh_native_mcu();
    observe_ign();
    acquire();
    u64 a[] = {(u64)d, (u64)surface};
    /* A destroy during worker startup may already have retired this handle. */
    u64 ok = w && !w->remote ? 0 : call(69, a, 2, 0, 0);
    release();

    if (!ok || !w) {
        return ok;
    }

    int trace = present_trace_enabled(&w->present_log);

    if (trace) {
        emit("QG3 PRESENT begin-buffer level=DEBUG\n");
    }

    void *buffer = 0, *pixels = 0;
    int size[2] = {0}, format = 0, stride = 0;

    /* The window's requested layout need not describe the selected render buffer. */
    if (first_render_buffer(w->window, &buffer) || screen_get_buffer_property_iv(buffer, 5, size) ||
        size[0] != w->width || size[1] != w->height ||
        screen_get_buffer_property_iv(buffer, 0xe, &format) || format != 8 ||
        screen_get_buffer_property_iv(buffer, 0x2c, &stride) || stride < w->width * 4 ||
        stride > 65536 || (usize)stride * w->height > MAX_BULK ||
        screen_get_buffer_property_pv(buffer, 0x22, &pixels) || !pixels) {
        emit("QG3 PRESENT fail=buffer-property level=ERROR\n");

        return fail_present();
    }

    if (trace) {
        emit("QG3 PRESENT buffer-ready level=DEBUG\n");
    }

    if (!cache_read(&w->readback, w->width, w->height)) {
        return 0;
    }

    void *temporary = w->readback.memory;

    /* OEM Screen's 32-bit software path uses BGRA bytes, with alpha at byte3. */
    if (!screen_copy_rgba(pixels, stride, temporary, w->width, w->height)) {
        return fail_present();
    }

    /* Snapshot before screen_post_window returns the pixels to the compositor. */
    unsigned char *staged = stage_present_frame(pixels, w->width, w->height, stride);

    if (trace) {
        emit("QG3 PRESENT before-post level=DEBUG\n");
    }

    int rect[] = {0, 0, w->width, w->height};
#ifdef QGFX_QINGGAN11_MCU
    static unsigned posts;
    unsigned post = __atomic_add_fetch(&posts, 1, __ATOMIC_RELAXED);
    int sample = post % 32 == 1;
    unsigned alpha = sample ? screen_alpha_signature(pixels, stride, w->width, w->height) : 0;
#endif
    int posted = screen_post_window(w->window, buffer, 1, rect, 0);
#ifdef QGFX_QINGGAN11_MCU
    if (sample) {
        int saved = *__get_errno_ptr();
        char line[192];
        snprintf(line, sizeof(line),
                 "QG3 MASK post=%u pid=%d blob=%llu size=%dx%d stride=%d a=%u rc=%d level=DEBUG\n",
                 post, getpid(), (unsigned long long)w->readback.blob, w->width, w->height, stride,
                 alpha, posted);
        emit(line);
        *__get_errno_ptr() = saved;
    }
#endif
    const char *level = present_summary_level(&w->present_log, posted);

    if (level) {
        const char *suffix = level[0] == 'I'   ? ""
                             : level[0] == 'E' ? " level=ERROR"
                                               : " level=DEBUG";
        char line[128];
        snprintf(line, sizeof(line), "QG3 PRESENT size=%dx%d stride=%d post-rc=%d errno=%d%s\n",
                 w->width, w->height, stride, posted, *__get_errno_ptr(), suffix);
        emit(line);
    }

    if (staged) {
        if (!posted) {
            (void)export_present_frame(staged);
        }

        __atomic_clear(&present_export_busy, __ATOMIC_RELEASE);
    }

    if (posted) {
        return fail_present();
    }

#ifdef QGFX_KANZI_UI
    kanzi_snapshot(packet, w->width, w->height);
#endif

    return 1;
}

EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface surface) {
    acquire();
    WindowSurface *w = find_window_surface(surface);

    if (w) {
        /* Do not wait for a reentrant swap or let it overwrite the active readback. */
        if (w->swapping) {
            release();

            return 0;
        }

        w->swapping = 1;
    }

    release();
    EGLBoolean ok = swap_buffers(d, surface, w);

    if (w) {
        acquire();
        w->swapping = 0;
        int detached = !w->remote;
        release();

        if (detached) {
            dispose_window_surface(w);
        }
    }

    return ok;
}

EGLBoolean eglCopyBuffers(EGLDisplay d, EGLSurface s, void *pixmap) {
    (void)d;
    (void)s;
    (void)pixmap;
    unsupported("eglCopyBuffers");

    return 0;
}

EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface surface) {
    acquire();
    u64 args[] = {(u64)d, (u64)surface};
    u64 ok = call(11, args, 2, 0, 0);

    WindowSurface *w = ok ? find_window_surface(surface) : 0;

    if (w) {
        w->remote = 0;
    }

    int dispose = w && !w->swapping;
    release();

    if (dispose) {
        dispose_window_surface(w);
    }

    return ok;
}
