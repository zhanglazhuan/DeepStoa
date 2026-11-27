#ifndef DEEPSTOA_EDGE_SWIPE_H
#define DEEPSTOA_EDGE_SWIPE_H

#include <stdbool.h>
#include <stdlib.h>

typedef enum { EDGE_SWIPE_NONE, EDGE_SWIPE_EXIT, EDGE_SWIPE_PANEL } edge_swipe_action_t;
typedef struct {
    bool tracking;
    int start_x, start_y;
    edge_swipe_action_t claimed;
} edge_swipe_t;

/* Claim once the travel threshold is crossed; deliver once on release. */
static inline edge_swipe_action_t edge_swipe_update(edge_swipe_t *s, int x, int y,
                                                   bool pressed, int height)
{
    if (!pressed) {
        edge_swipe_action_t action = s->tracking ? s->claimed : EDGE_SWIPE_NONE;
        s->tracking = false;
        s->claimed = EDGE_SWIPE_NONE;
        return action;
    }
    if (!s->tracking) {
        s->tracking = true;
        s->start_x = x;
        s->start_y = y;
        s->claimed = EDGE_SWIPE_NONE;
        return EDGE_SWIPE_NONE;
    }
    int dx = x - s->start_x, dy = y - s->start_y;
    if (s->claimed == EDGE_SWIPE_NONE && abs(dy) > abs(dx)) {
        if (s->start_y >= height * 3 / 4 && dy <= -60) s->claimed = EDGE_SWIPE_EXIT;
        else if (s->start_y < height * 3 / 10 && dy >= 30) s->claimed = EDGE_SWIPE_PANEL;
    }
    return EDGE_SWIPE_NONE;
}
#endif
