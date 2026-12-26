/* Each EGL window owns one locked readback registration until destruction. */
typedef struct {
    void *memory;
    usize size;
    u64 blob;
} ReadbackCache;

/* The caller owns the cache exclusively. Serialize the drop, not the native unmap. */
static void cache_dispose(ReadbackCache *cache) {
    if (cache->blob) {
        acquire();
        drop_blob(cache->blob);
        release();
    }

    if (cache->memory) {
#ifdef QGFX_PASSION_ROOT_IMAGEFS
        if (qsm_release(cache->memory, cache->size)) {
            acquire();
            transport_error = 1;
            release();
        }
#else
        munlock(cache->memory, cache->size);
        free(cache->memory);
#endif
    }

    *cache = (ReadbackCache){0};
}

static void *cache_allocate(usize bytes) {
    if (!bytes || bytes > MAX_BULK) {
        return 0;
    }

#ifdef QGFX_PASSION_ROOT_IMAGEFS
    void *memory = qsm_allocate(bytes);
#else
    void *memory = malloc(bytes);
#endif

    if (!memory) {
        return 0;
    }

    unsigned char *p = memory;

    for (usize i = 0; i < bytes; i++) {
        p[i] = 0;
    }

#ifndef QGFX_PASSION_ROOT_IMAGEFS
    if (mlock(memory, bytes)) {
        free(memory);

        return 0;
    }
#endif

    return memory;
}

/* The swap owns the cache, so allocation needs no channel lock. Keep registration and readback
 * together: only this transaction decides the present, preserving earlier errors for glGetError. */
static int cache_read(ReadbackCache *cache, int width, int height) {
    const usize bytes = (usize)width * height * 4;
    void *memory = cache->memory ? 0 : cache_allocate(bytes);

    acquire();
    const int earlier = transport_error;
    transport_error = 0;

    if (memory) {
        *cache = (ReadbackCache){memory, bytes, register_memory(memory, bytes, 1)};
    }

    const int ready = cache->memory && cache->size == bytes && cache->blob;
    u64 args[] = {0, 0, (u64)width, (u64)height, 0x1908, 0x1401, cache->blob};
    const u64 copied = ready ? call(24, args, 7, 0, 0) : 0;
    const int failed = !ready || copied != bytes || transport_error;
    transport_error = earlier || failed;
    release();

    if (memory && !cache->blob) {
        cache_dispose(cache);
    }

    return !failed;
}
