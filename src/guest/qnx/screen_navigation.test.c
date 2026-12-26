/* Host fixture: run the production destroy-pixmap loop, not a model of its decisions. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "screen_navigation.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef unsigned long long u64;
typedef unsigned u32;
typedef size_t usize;
static struct {
    unsigned out_len;
    unsigned char data[3840];
} reply, *packet = &reply;
static int locked, contexts, windows, opens, buffers, pins, blobs, sleeps, captures, front;
static unsigned char display[720 * 7680], back[4], *input;
static unsigned frame, reads, commits, receipts, posts, invited, committed;
static struct ScreenNavOffer offer;
static u64 current;
static int started, allocations, transport_error, accepted, resets, rejected;
static int creates, visible_receipts;
static unsigned reserves, failed_frame;
static const char *mode;
#define is(s) (!strcmp(mode, s))
static int destroy_case, window_closes, context_closes, failed_close, unsafe_captures,
        hidden_checks;
static unsigned last_failure;

static int close_fault(void) {
    return is("destroy-window") || is("destroy-context") || is("destroy-both");
}

static unsigned idle_open;

static unsigned manager_start(void) {
    return is("destroy-early-start") ? 10 : is("destroy-next-start") ? 34 : 0;
}

static int resume_after_stop(void) {
    return is("destroy-resume") || manager_start();
}

static int long_stop(void) {
    return is("destroy-stop") || resume_after_stop();
}

static int rejects(unsigned f) {
    if (!destroy_case || is("destroy-read") || is("destroy-commit") || is("destroy-gen")) {
        return 0;
    }

    if (is("destroy-initial")) {
        return f == 1;
    }

    return f == 2 || ((is("destroy-always") || is("destroy-budget")) && f >= 3 && f <= 4);
}

static void acquire(void) {
    assert(!locked);
    locked = 1;
}

static void release(void) {
    assert(locked);
    locked = 0;
}

static int *__get_errno_ptr(void) {
    static int e;

    return &e;
}

#define copy memcpy

static u64 register_memory(void *p, usize n, int direction) {
    assert(locked && n == (direction ? 4 : 5529654));

    if (direction) {
        assert(!input);
        input = p;
    }

    ++blobs;

    return 1 + direction;
}

static void drop_blob(u64 id) {
    assert(locked && blobs > 0);

    if (id == 2) {
        assert(input);
        input = NULL;

        if (is("destroy-drop")) {
            transport_error = 1;
        }
    }

    --blobs;
}

static u64 call(unsigned op, const u64 *a, unsigned n, const void *data, unsigned bytes) {
    assert(locked && !data && !bytes);
    packet->out_len = 0;

    if (op == 367) {
        return 0;
    }

    if (op == 354) {
        assert(n == 3 && a[0] == 1 && a[2] == frame + 1 && !committed);
        ++frame;
        invited = 0;

        if (frame == 1 || (frame == 4 && (is("restart") || is("destroy-restart")))) {
            started = windows;
        }

        if (is("startup-wait")) {
            if (frame < 34) {
                return 1;
            }

            if (frame == 34) {
                started = windows;
            }
        }

        if (long_stop() && frame >= 3 && frame <= 34) {
            assert(!front && !input && posts == 2 && reads == 2 && commits == 2 && receipts == 2);

            if (frame == manager_start()) {
                assert(!started);
                started = windows;
            }

            if (frame == 10 || frame == 34) {
                printf(" [354=%u slot=%d START=%d]", frame, windows, frame == manager_start());
            }
        }

        if (frame == 3 && is("destroy-break")) {
            return 0;
        }

        if (frame >= 3 && long_stop() && (is("destroy-stop") || frame < 34)) {
            return 1;
        }

        if (frame == 3 && is("destroy-late-fault")) {
            transport_error = 1;
        }

        if (frame == 3 && (is("break") || is("lost") || is("receipt-break"))) {
            return 0;
        }

        if (frame >= 3 && (is("stop") || is("revoked") || is("receipt-stop"))) {
            return 1;
        }

        offer = (struct ScreenNavOffer){1, frame, 1, 1};

        if (frame >= 4 && is("budget")) {
            offer.show = 10;
        }

        if (frame >= 3 &&
            (is("retry-generation") || is("generation") || is("equal") || is("hidden"))) {
            if (is("hidden")) {
                started = 0;
            }

            offer.show = 10;
            offer.number -= is("equal") ? 1 : 2;
        }

        if (is("retry-same") && frame >= 3) {
            offer.number = 2;
        }

        if (is("same") && frame >= 3) {
            offer.number = 2;
        }

        if (is("reserve-same") && frame == 2) {
            offer.number = 1;
        }

        if (is("reserve-gen") && frame >= 2) {
            offer.show = 10;
            --offer.number;
        }

        if (is("destroy-same") && frame >= 3) {
            offer.number = 2;
        }

        if ((is("destroy-gen") && frame >= 3) || (is("destroy-budget") && frame >= 5) ||
            (resume_after_stop() && frame >= 34)) {
            offer.show = 10;
        }

        if (is("destroy-invalid") && frame == 3) {
            offer.width = 2;
        }

        current = offer.number;
        memcpy(packet->data, &offer, sizeof(offer));
        packet->out_len = sizeof(offer);
        invited = 1;

        return 1;
    }

    assert(frame != failed_frame && frame != last_failure && !failed_close && windows && buffers);

    if (destroy_case) {
        assert(!transport_error && hidden_checks == opens);
    }

    if (op == ScreenNavRead) {
        assert(invited && n == 5 && a[0] == 2 && a[1] == 1 && a[2] == frame + 1);
        assert(a[3] == offer.show && a[4] == offer.number && input);

        if (offer.show == 10 && frame == 3 && !is("reserve-gen")) {
            assert(!front);
        }

        invited = 0;
        ++reads;

        if (((is("read") || is("destroy-read")) && frame == 2) || (is("first") && frame == 1)) {
            ++current;
        }

        if (a[4] != current) {
            return 0;
        }

        memcpy(input, (unsigned char[]){frame, 17, 33, 255}, 4);

        return frame + 100;
    }

    assert(a[0] == frame + 100 && a[1] == screen_nav_checksum(input, 1, 1, 4, 0));

    if (op == ScreenNavCommit) {
        assert(n == 2 && !committed);
        ++commits;

        if ((frame == 2 && (is("commit") || is("reset-error") || is("retry-commit"))) ||
            is("churn")) {
            ++current;
        }

        if (frame == 2 && (is("revoked") || is("lost") || is("destroy-commit"))) {
            current = 0;
        }

        if (offer.number != current) {
            return 0;
        }

        committed = frame;

        return 1;
    }

    assert(op == ScreenNavReceipt && n == 3 && committed == frame && front == (int)frame);
    assert(a[2] == (u64)started);

    if (resume_after_stop() && frame >= 34) {
        printf(" [373 visible=%llu]", a[2]);
    }

    visible_receipts += started;
    committed = 0;
    ++receipts;

    if (rejects(frame)) {
        ++current;
    }

    if (frame == 2 && is("fault")) {
        transport_error = 1;
    }

    if ((frame == 2 && (is("budget") || is("retry") || is("retry-same") || is("restart"))) ||
        is("always") || (frame == 1 && is("initial")) ||
        (frame == 2 && (is("receipt") || is("receipt-reset") || is("recreate")))) {
        ++current;
    }

    if (frame == 2 && (is("receipt-stop") || is("receipt-break") || is("same"))) {
        current = 0;
    }

    if (transport_error || offer.number != current) {
        ++rejected;

        return 0;
    }

    accepted = front;

    return 1;
}

static int context(void **out, int flags) {
    assert(locked && !flags && !contexts && !failed_close && !windows && !front && !input &&
           !started);

    if (destroy_case && opens) {
        assert(last_failure && !transport_error && window_closes == opens &&
               context_closes == opens);

        if (long_stop() && !invited) {
            assert(last_failure == 2 && opens == 1 && !input);
            idle_open = frame;
            printf(" [idle after 354=%u]", frame);
        } else if (last_failure >= frame || !invited || offer.width != 1) {
            ++unsafe_captures;
        }
    }

    *out = &contexts;

    return contexts++;
}

static int property(void *c, int id, int *v) {
    assert(c == &contexts && id == 59);
    *v = 1;

    return 0;
}

static int window(void **out, void *c) {
    assert(c == &contexts && !windows);
    *out = &windows;
    ++opens;

    return windows++;
}

static int name(void *w, int id, int n, const char *s) {
    assert(w == &windows && id == 20 && n == 10 && !strcmp(s, "0x10201000"));

    return 0;
}

static int flush(void *c, int flags) {
    assert(c == &contexts && !flags);

    return 0;
}

static int destroy_window(void *w) {
    assert(locked && w == &windows && windows && contexts && window_closes == context_closes);
    ++window_closes;

    if (is("destroy-window") || is("destroy-both")) {
        assert(last_failure == frame && front == 2 && buffers);
        failed_close = 1;

        return -1; /* Do not simulate a successful removal of the old front. */
    }

    started = windows = buffers = front = 0;

    return 0;
}

static int destroy_context(void *c) {
    assert(locked && c == &contexts && contexts && (!windows || failed_close));
    ++context_closes;
    assert(window_closes == context_closes);

    if (is("destroy-context") || is("destroy-both")) {
        failed_close = 1;

        return -1;
    }

    contexts = 0;

    return 0;
}

static int screen_set_window_property_iv(void *w, int id, const int *v) {
    assert(w == &windows && (id == 40 || id == 5) && *v == 1);

    return 0;
}

static int screen_get_window_property_iv(void *w, int id, int *v) {
    assert(w == &windows && windows && id == 54 && buffers);

    if (!front) {
        assert(!started);
        ++hidden_checks;
    }

    *v = started;

    return 0;
}

static int screen_create_window_buffers(void *w, int n) {
    assert(w == &windows && n == 2 && !buffers);
    ++creates;

    if ((is("budget") && (creates == 2 || creates == 3)) ||
        (creates == 2 && is("retry-generation")) ||
        (creates == 1 && (is("startup") || is("startup-wait"))) || (resets && is("recreate")) ||
        (creates == 2 && is("destroy-create")) ||
        (creates == 2 &&
         (is("retry") || is("retry-same") || is("restart") || is("retry-commit")))) {
        return -1;
    }

    buffers = n;

    return 0;
}

int screen_destroy_window_buffers(void *w) {
    assert(w == &windows && buffers && front && locked);
    ++resets;

    if ((destroy_case && (resets == 1 || is("destroy-always") || is("destroy-budget"))) ||
        is("reset-error") || is("receipt-reset") || is("reserve-reset")) {
        assert(last_failure < frame);
        last_failure = frame;

        if (is("destroy-fault")) {
            transport_error = 1;
        }

        return -1;
    }

    buffers = front = 0;

    return 0;
}

static int first_render_buffer(void *w, void **b) {
    assert(w == &windows && buffers);
    *b = back;

    return 0;
}

static int screen_get_buffer_property_iv(void *b, int id, int *v) {
    if (id == 5) {
        v[0] = v[1] = 1;
    } else {
        *v = id == 14 ? 8 : b == back ? 4 : 7680;
    }

    return 0;
}

static int screen_get_buffer_property_pv(void *b, int id, void **p) {
    assert(id == 34);
    *p = b;

    return 0;
}

static int screen_post_window(void *w, void *b, int n, const int *r, int f) {
    assert(w == &windows && b == back && n == 1 && r[2] == 1 && !f && committed == frame);
    assert(offer.number == current);
    assert(back[2] == frame && back[0] == 33 && back[3] == 255);
    ++posts;
    front = frame;

    return 0;
}

static int capture(void *d, void *b, int n, const int *r, int f) {
    assert(d == display && b == display && !n && !r && !f && !locked);

    if (failed_close) {
        ++unsafe_captures;
    } else {
        assert(!front ||
               (front == accepted &&
                (front == (int)frame ||
                 ((is("same") || is("retry-same") || is("destroy-same")) && front == 3))));

        if (last_failure == frame && frame) {
            assert(!started && !front && !input);

            if (windows || contexts) {
                ++unsafe_captures;
            }
        }
    }

    if (transport_error) {
        assert(!windows && !input);
    }

    if (frame == 3 && (is("stop") || is("receipt-stop"))) {
        assert(!front && !input && !started);
    }

    ++captures;
    printf(" %d", front);

    return 0;
}

static int pixmap(void *p, int id, void **b) {
    assert(p == display && id == 37);
    *b = display;

    return 0;
}

static int destroy(void *p) {
    assert(p == display);

    return 0;
}

static void *symbol(const char *s) {
#define SYM(key, fn)                                                                               \
    if (!strcmp(s, "screen_" #key))                                                                \
    return (void *)fn
    SYM(create_context, context);
    SYM(create_window, window);
    SYM(set_window_property_cv, name);
    SYM(get_context_property_iv, property);
    SYM(destroy_context, destroy_context);
    SYM(destroy_window, destroy_window);
    SYM(flush_context, flush);
    SYM(read_display, capture);
    SYM(get_pixmap_property_pv, pixmap);
    SYM(destroy_pixmap, destroy);
    SYM(get_buffer_property_iv, screen_get_buffer_property_iv);
    SYM(get_buffer_property_pv, screen_get_buffer_property_pv);
    abort();
}

static int fixture_header(unsigned char *p) {
    const unsigned char h[54] = {'B', 'M', [10] = 54, [14] = 40, [18] = 128, 7, [22] = 48,
                                 253, 255, 255,       1,         0,          32};

    memcpy(p, h, sizeof(h));

    return 54;
}

static void *allocate(usize n) {
    if (n == 4) {
        ++reserves;
    }

    if (n == 4 && reserves && !strncmp(mode, "reserve-", 8) &&
        (reserves == 1 || is("reserve-always"))) {
        assert(locked && frame && failed_frame != frame);
        failed_frame = frame;

        if (is("reserve-fault")) {
            transport_error = 1;
        }

        return NULL;
    }

    ++allocations;

    return malloc(n);
}

#define malloc(n) allocate(n)
#define free(p) (--allocations, free(p))
#define QGFX_QINGGAN11_MCU 1
#define dlopen(...) display
#define dlsym(lib, s) symbol(s)
#define getenv(s)                                                                                  \
    (!strcmp(s, "QGFX_NAV_INPUT") ? "1x1" : (long_stop() || is("startup-wait")) ? "36" : "6")
#undef memcpy
#undef memset
#define clock_gettime fixture_clock
#define usleep(us)                                                                                 \
    do {                                                                                           \
        assert((us) == 16667 && !locked);                                                          \
        ++sleeps;                                                                                  \
    } while (0)
#define getpid() 17
#define emit(s) ((void)(s))
#define screen_alpha_signature(...) 0u
#define mlock(p, n) (++pins, 0)
#define munlock(p, n) ((void)--pins)
#define open(...) 3
#define lseek(fd, pos, whence) ((void)(fd), (whence) ? 5529654 : 0)
#define read(fd, p, n) fixture_header(p)
#define close(fd) ((void)(fd))
#define ivc_probe_once() ((void)0)

static void factory_display_once(void) {}

#include "screen_stream.c"

int stream_owner_kill(int pid, int sig) {
    (void)pid;
    (void)sig;
    abort();
}

int fixture_clock(int id, StreamTimespec *t) {
    assert(id == 2);
    *t = (StreamTimespec){0};

    return 0;
}

static int destroy_result(void) {
    int fault = is("destroy-fault") || is("destroy-drop") || is("destroy-late-fault");
    int blocked = close_fault() || fault || is("destroy-break");
    int expected = close_fault() ? 2 : is("destroy-break") ? 3 : long_stop() ? 36 : 6;
    unsigned count = (blocked || is("destroy-stop") || is("destroy-create")) ? 2
                     : (is("destroy-same") || is("destroy-always"))          ? 3
                     : (is("destroy-gen") || is("destroy-invalid") || resume_after_stop() ||
                        is("destroy-budget"))
                             ? 4
                             : 5;
    int lost_before_post = is("destroy-read") || is("destroy-commit");
    int failures = (is("destroy-always") || is("destroy-budget")) ? 2 : 1;
    int visible = (is("destroy-initial") || lost_before_post)  ? 1
                  : (is("destroy-restart") || manager_start()) ? 4
                                                               : 2;

    if (long_stop() && idle_open != 3) {
        return 1;
    }

    printf("close=%d/%d failed=%d residual=%d/%d front=%d unsafe=%d hidden=%d fault=%d\n",
           window_closes, context_closes, failed_close, windows, contexts, front, unsafe_captures,
           hidden_checks, transport_error);
    assert(window_closes == opens && context_closes == opens);

    if (hidden_checks != opens - is("destroy-create")) {
        return 1;
    }

    assert(windows == (is("destroy-window") || is("destroy-both")) && front == 2 * windows &&
           buffers == 2 * windows);
    assert(contexts == (is("destroy-context") || is("destroy-both")) &&
           failed_close == close_fault());

    if (failed_close && captures == 2) {
        /* A second pixmap in this process must not acquire a second slot. */
        assert(!screen_destroy_pixmap(display));
        assert(captures == 2 && opens == 1 && !allocations && !pins && !blobs && !input && !locked);
    }

    return unsafe_captures || captures != expected || transport_error != fault ||
           opens != (blocked                ? 1
                     : is("destroy-budget") ? 3
                                            : 2) ||
           creates != opens || resets != failures || visible_receipts != visible ||
           reads != count || commits != count - is("destroy-read") ||
           posts != count - lost_before_post ||
           rejected != ((lost_before_post || is("destroy-gen")) ? 0 : failures);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    mode = argv[1];
    destroy_case = !strncmp(mode, "destroy-", 8);

    if (is("reserve-front") || is("reserve-reset")) {
        NavClient nav = {0};
        u64 retried = 0;
        acquire();
        nav_prepare(&nav);
        nav.show = nav.posted = started = front = 1;
        frame = 2;
        int keep = nav_present(&nav, (struct ScreenNavOffer){1, 2, 1, 1}, 1, 3, &retried);

        if (!keep) {
            nav_close(&nav);
        }

        printf("%s keep=%d resets=%d front=%d started=%d\n", mode, keep, resets, front, started);
        int bad = keep != is("reserve-front") || started != keep || resets != 1 || front ||
                  nav.posted;
        nav_close(&nav);
        release();
        assert(!reads && !commits && !receipts && !posts && !windows && !contexts && reserves == 1);

        return bad;
    }

    captured_display = captured_buffer = display;
    printf("%s front:", mode);
    assert(!screen_destroy_pixmap(display));
    printf(" opens=%d reads=%u commits=%u posts=%u attempts=%u accepted=%u resets=%d waits=%d creates=%d visible=%d\n",
           opens, reads, commits, posts, receipts, receipts - rejected, resets, sleeps, creates,
           visible_receipts);
    assert(!allocations && !locked && !pins && !blobs && !input);
    assert(sleeps == captures - 1 && posts == receipts && !committed && (int)frame == captures);

    if (destroy_case) {
        return destroy_result();
    }

    assert(!windows && !contexts && !buffers);

    if (is("startup-wait")) {
        return captures != 36 || opens != 2 || creates != 2 || posts != 2 || visible_receipts != 2;
    }

    assert(captures == ((is("break") || is("lost") || is("receipt-break")) ? 3 : 6));

    if (is("reset-error") || is("receipt-reset")) {
        int receipt = is("receipt-reset");

        return opens != 2 || creates != 2 || reads != 5 || commits != 5 || resets != 1 ||
               posts != 4u + receipt || rejected != receipt || visible_receipts != 1 + receipt;
    }

    if (!strncmp(mode, "reserve-", 8)) {
        unsigned expected = (is("reserve-always") || is("reserve-fault")) ? 0 : 4;
        printf("reserves=%u\n", reserves);

        return reserves != (is("reserve-always")  ? 5u
                            : is("reserve-fault") ? 1u
                                                  : 2u) ||
               reads != expected || commits != expected || posts != expected || rejected ||
               visible_receipts != (int)expected || opens != 1 || resets;
    }

    if (is("budget")) {
        return opens != 3 || creates != 4 || posts != 4 || reads != 4 || rejected != 1 ||
               visible_receipts != 2;
    }

    if (is("retry-generation")) {
        return opens != 2 || creates != 3 || posts != 4 || reads != 4 || rejected ||
               visible_receipts != 2;
    }

    if (is("startup")) {
        return opens != 2 || creates != 2 || posts != 5 || visible_receipts;
    }

    if (is("recreate")) {
        return opens != 2 || creates != 3 || reads != 2 || posts != 2 || rejected != 1;
    }

    if (is("retry") || is("retry-same") || is("restart") || is("retry-commit")) {
        unsigned count = is("retry-same") ? 3 : 5;

        return opens != 2 || creates != 3 || reads != count || commits != count || resets != 1 ||
               posts != count - is("retry-commit") || rejected != !is("retry-commit") ||
               visible_receipts != (is("restart")        ? 4
                                    : is("retry-commit") ? 1
                                                         : 2);
    }

    if (is("stop") || is("break")) {
        return posts != 2 || reads != 2;
    }

    if (is("generation") || is("equal") || is("hidden")) {
        return opens != 1 || posts != 5 || reads != 5 || resets != 1 || rejected;
    }

    if (is("receipt") || is("initial") || is("always") || is("same")) {
        int expected = is("always") ? 5 : 1;

        return opens != 1 || posts != (is("same") ? 3u : 5u) || reads != posts ||
               commits != posts || resets != expected || rejected != expected;
    }

    if (is("receipt-stop") || is("receipt-break") || is("fault")) {
        return posts != 2 || reads != 2 || rejected != 1 || resets != !is("fault") ||
               opens != (is("receipt-stop") ? 2 : 1);
    }

    if (is("lost") || is("revoked")) {
        return posts != 1 || reads != 2;
    }

    if (is("churn")) {
        return opens != 1 || posts || reads != 5;
    }

    return opens != 1 || posts != 4 || reads != 5 || commits != (is("commit") ? 5u : 4u);
}
