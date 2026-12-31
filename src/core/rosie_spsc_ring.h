/* Pure C17 Cache-Line-Aligned Lock-Free SPSC Ring Buffer (`src/core/rosie_spsc_ring.h`).
 *
 * ZERO OS headers, ZERO mutexes, ZERO per-item heap allocations!
 * Uses C17 `<stdatomic.h>` acquire/release ordering so it is 100% portable and race-free
 * across x86-64 (TSO) and ARM64 / Apple Silicon (weak memory model).
 *
 * Cache-line separation (`_Alignas(64)`) puts the consumer's `head` and producer's `tail`
 * on distinct 64-byte L1 cache lines, eliminating false sharing at 1000 Hz mouse / 120 Hz video rates.
 */
#ifndef ROSIE_CORE_SPSC_RING_H
#define ROSIE_CORE_SPSC_RING_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Define a strongly typed, lock-free, fixed-capacity SPSC ring (`CAP_POW2` MUST be power of 2 >= 2).
 *
 * Example:
 *   ROSIE_SPSC_DEFINE(MyRing, MyEvent, 64)
 *   MyRing r;
 *   MyRing_init(&r);
 *   MyRing_try_push(&r, &ev);
 *   MyRing_try_pop(&r, &out);
 */
#define ROSIE_SPSC_DEFINE(RING_NAME, ELEM_TYPE, CAP_POW2)                                      \
    typedef struct {                                                                           \
        _Static_assert(((CAP_POW2) >= 2u) && (((CAP_POW2) & ((CAP_POW2) - 1u)) == 0u),         \
                       "ROSIE_SPSC_DEFINE capacity must be a power of two >= 2");              \
        _Alignas(64) atomic_uint_fast32_t tail;    /* Written ONLY by producer */              \
        _Alignas(64) atomic_uint_fast32_t head;    /* Written ONLY by consumer */              \
        _Alignas(64) atomic_uint_fast64_t dropped; /* Overflow counter (producer) */           \
        ELEM_TYPE                         slots[(CAP_POW2)];                                   \
    } RING_NAME;                                                                               \
                                                                                               \
    static inline void RING_NAME##_init(RING_NAME *r) {                                        \
        if (!r) return;                                                                        \
        memset(r->slots, 0, sizeof(r->slots));                                                 \
        atomic_init(&r->tail, 0u);                                                             \
        atomic_init(&r->head, 0u);                                                             \
        atomic_init(&r->dropped, 0u);                                                          \
    }                                                                                          \
                                                                                               \
    static inline uint32_t RING_NAME##_capacity(void) {                                        \
        return (uint32_t)(CAP_POW2);                                                           \
    }                                                                                          \
                                                                                               \
    static inline uint32_t RING_NAME##_count(const RING_NAME *r) {                             \
        if (!r) return 0u;                                                                     \
        uint32_t t = (uint32_t)atomic_load_explicit(&r->tail, memory_order_acquire);           \
        uint32_t h = (uint32_t)atomic_load_explicit(&r->head, memory_order_acquire);           \
        return (uint32_t)(t - h);                                                              \
    }                                                                                          \
                                                                                               \
    static inline bool RING_NAME##_try_push(RING_NAME *r, const ELEM_TYPE *item) {             \
        if (!r || !item) return false;                                                         \
        uint32_t t = (uint32_t)atomic_load_explicit(&r->tail, memory_order_relaxed);           \
        uint32_t h = (uint32_t)atomic_load_explicit(&r->head, memory_order_acquire);           \
        if ((uint32_t)(t - h) >= (uint32_t)(CAP_POW2)) {                                       \
            atomic_fetch_add_explicit(&r->dropped, 1u, memory_order_relaxed);                  \
            return false;                                                                      \
        }                                                                                      \
        r->slots[t & ((uint32_t)(CAP_POW2) - 1u)] = *item;                                     \
        atomic_store_explicit(&r->tail, (uint_fast32_t)(t + 1u), memory_order_release);        \
        return true;                                                                           \
    }                                                                                          \
                                                                                               \
    static inline bool RING_NAME##_try_pop(RING_NAME *r, ELEM_TYPE *out) {                     \
        if (!r || !out) return false;                                                          \
        uint32_t h = (uint32_t)atomic_load_explicit(&r->head, memory_order_relaxed);           \
        uint32_t t = (uint32_t)atomic_load_explicit(&r->tail, memory_order_acquire);           \
        if (h == t) return false;                                                              \
        *out = r->slots[h & ((uint32_t)(CAP_POW2) - 1u)];                                      \
        atomic_store_explicit(&r->head, (uint_fast32_t)(h + 1u), memory_order_release);        \
        return true;                                                                           \
    }                                                                                          \
                                                                                               \
    static inline uint64_t RING_NAME##_dropped(const RING_NAME *r) {                           \
        if (!r) return 0ULL;                                                                   \
        return (uint64_t)atomic_load_explicit(&r->dropped, memory_order_relaxed);              \
    }

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SPSC_RING_H */
