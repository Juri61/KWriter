/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

typedef struct { unsigned x, y, width, height; } kw_rotation_rect;

/* Convert a logical rectangle into the startup framebuffer orientation.
 * Input must already be clipped to the logical screen. */
static inline kw_rotation_rect kw_to_framebuffer(unsigned width, unsigned height,
                                                  unsigned rotation, kw_rotation_rect box)
{
    switch (rotation) {
        case 1: return (kw_rotation_rect){width-box.y-box.height, box.x, box.height, box.width};
        case 2: return (kw_rotation_rect){width-box.x-box.width, height-box.y-box.height, box.width, box.height};
        case 3: return (kw_rotation_rect){box.y, height-box.x-box.width, box.height, box.width};
        default: return box;
    }
}
