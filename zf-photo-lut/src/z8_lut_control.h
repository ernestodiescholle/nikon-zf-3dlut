/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef Z8_LUT_CONTROL_H
#define Z8_LUT_CONTROL_H

#include "z8_lut_host.h"

typedef struct Z8LutControl {
    volatile uint32_t rw_lock;   /* bit 31 writer, bit 30 waiter, low 30 bits readers */
    volatile uint32_t active;    /* zero is the explicit SAFE bypass */
    volatile uint32_t generation;
    const Z8Cube *table;
} Z8LutControl;

void z8_ctl_init(Z8LutControl *control);
int z8_ctl_read_begin(Z8LutControl *control, const Z8Cube **table, uint32_t *generation);
void z8_ctl_read_end(Z8LutControl *control);
int z8_ctl_publish(Z8LutControl *control, const Z8Cube *new_table,
                   const Z8Cube **old_table);
void z8_ctl_disable(Z8LutControl *control);
void z8_ctl_reconfigure_begin(Z8LutControl *control);
void z8_ctl_reconfigure_end(Z8LutControl *control);

#endif
