/* SPDX-License-Identifier: GPL-3.0-only */
#include "z8_lut_control.h"

#define Z8_CTL_WRITER 0x80000000u
#define Z8_CTL_WAITER 0x40000000u
#define Z8_CTL_READERS_MASK 0x3fffffffu
#define Z8_CTL_READER_LIMIT 0x3ffffff0u

static void cpu_relax(void)
{
#if defined(__aarch64__) || defined(__arm__)
    __asm__ volatile("yield" ::: "memory");
#elif defined(__i386__) || defined(__x86_64__)
    __asm__ volatile("pause" ::: "memory");
#endif
}

static inline uint32_t load_acquire(const volatile uint32_t *p)
{
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
#else
    return *p;
#endif
}

static inline uint32_t load_relaxed(const volatile uint32_t *p)
{
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_load_n(p, __ATOMIC_RELAXED);
#else
    return *p;
#endif
}

static inline void store_release(volatile uint32_t *p, uint32_t value)
{
#if defined(__GNUC__) || defined(__clang__)
    __atomic_store_n(p, value, __ATOMIC_RELEASE);
#else
    *p = value;
#endif
}

static inline int cas_acquire_release(volatile uint32_t *p, uint32_t *expected, uint32_t desired)
{
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_compare_exchange_n(p, expected, desired, 0,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
#else
    if (*p == *expected) {
        *p = desired;
        return 1;
    }
    *expected = *p;
    return 0;
#endif
}

static inline void sub_release(volatile uint32_t *p, uint32_t value)
{
#if defined(__GNUC__) || defined(__clang__)
    __atomic_fetch_sub(p, value, __ATOMIC_RELEASE);
#else
    *p -= value;
#endif
}

static inline uint32_t fetch_or_acquire_release(volatile uint32_t *p, uint32_t value)
{
#if defined(__GNUC__) || defined(__clang__)
    return __atomic_fetch_or(p, value, __ATOMIC_ACQ_REL);
#else
    uint32_t old = *p;
    *p = old | value;
    return old;
#endif
}

void z8_ctl_init(Z8LutControl *control)
{
    if (!control) {
        return;
    }
    control->rw_lock = 0;
    control->active = 0;
    control->generation = 0;
    control->table = 0;
}

int z8_ctl_read_begin(Z8LutControl *control, const Z8Cube **table, uint32_t *generation)
{
    unsigned attempt;
    if (!control || !table || !generation) {
        return 0;
    }
    for (attempt = 0; attempt < 4096; attempt++) {
        uint32_t value = load_acquire(&control->rw_lock);
        if ((value & (Z8_CTL_WRITER | Z8_CTL_WAITER)) != 0 ||
            (value & Z8_CTL_READERS_MASK) >= Z8_CTL_READER_LIMIT) {
            cpu_relax();
            continue;
        }
        if (cas_acquire_release(&control->rw_lock, &value, value + 1u)) {
            const Z8Cube *current;
            uint32_t current_generation;
            if (!load_acquire(&control->active)) {
                sub_release(&control->rw_lock, 1u);
                return 0;
            }
            current = control->table;
            current_generation = load_relaxed(&control->generation);
            if (!current || !current_generation) {
                sub_release(&control->rw_lock, 1u);
                return 0;
            }
            *table = current;
            *generation = current_generation;
            return 1;
        }
    }
    return 0;
}

void z8_ctl_read_end(Z8LutControl *control)
{
    if (control) {
        sub_release(&control->rw_lock, 1u);
    }
}

static void acquire_writer(volatile uint32_t *lock)
{
    uint32_t value, expected;
    for (;;) {
        value = load_acquire(lock);
        if ((value & Z8_CTL_WRITER) != 0) {
            cpu_relax();
            continue;
        }
        if ((value & Z8_CTL_WAITER) == 0) {
            (void)fetch_or_acquire_release(lock, Z8_CTL_WAITER);
        }
        break;
    }
    while ((load_acquire(lock) & Z8_CTL_READERS_MASK) != 0) {
        cpu_relax();
    }
    expected = Z8_CTL_WAITER;
    while (!cas_acquire_release(lock, &expected, Z8_CTL_WRITER)) {
        cpu_relax();
        expected = Z8_CTL_WAITER;
    }
}

int z8_ctl_publish(Z8LutControl *control, const Z8Cube *new_table,
                   const Z8Cube **old_table)
{
    const Z8Cube *previous;
    uint32_t next_generation;
    if (!control || !new_table) {
        return 0;
    }
    acquire_writer(&control->rw_lock);
    previous = control->table;
    next_generation = load_relaxed(&control->generation) + 1u;
    if (!next_generation) {
        next_generation = 1u;
    }
    control->table = new_table;
    store_release(&control->generation, next_generation);
    store_release(&control->active, 1u);
    store_release(&control->rw_lock, 0);
    if (old_table) {
        *old_table = previous;
    }
    return 1;
}

void z8_ctl_disable(Z8LutControl *control)
{
    if (!control) {
        return;
    }
    acquire_writer(&control->rw_lock);
    store_release(&control->active, 0);
    store_release(&control->rw_lock, 0);
}

void z8_ctl_reconfigure_begin(Z8LutControl *control)
{
    if (control) {
        uint32_t next_gen;
        acquire_writer(&control->rw_lock);
        next_gen = load_relaxed(&control->generation) + 1u;
        if (!next_gen) {
            next_gen = 1u;
        }
        store_release(&control->generation, next_gen);
    }
}

void z8_ctl_reconfigure_end(Z8LutControl *control)
{
    if (control) {
        store_release(&control->rw_lock, 0);
    }
}
