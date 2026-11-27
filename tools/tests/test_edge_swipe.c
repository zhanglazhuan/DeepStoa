#include <assert.h>
#include <stdio.h>
#include "edge_swipe.h"

static void swipe_exit(int height)
{
    edge_swipe_t s = {0};
    assert(edge_swipe_update(&s, 200, height - 20, true, height) == EDGE_SWIPE_NONE);
    edge_swipe_update(&s, 210, height - 100, true, height);
    assert(s.claimed == EDGE_SWIPE_EXIT);
    edge_swipe_update(&s, 215, height - 130, true, height);
    assert(edge_swipe_update(&s, 215, height - 130, false, height) == EDGE_SWIPE_EXIT);
    assert(edge_swipe_update(&s, 215, height - 130, false, height) == EDGE_SWIPE_NONE);
}

int main(void)
{
    swipe_exit(800);
    swipe_exit(480);
    edge_swipe_t s = {0};
    edge_swipe_update(&s, 100, 780, true, 800);
    edge_swipe_update(&s, 100, 760, true, 800);
    assert(edge_swipe_update(&s, 100, 760, false, 800) == EDGE_SWIPE_NONE);
    edge_swipe_update(&s, 100, 780, true, 800);
    edge_swipe_update(&s, 300, 710, true, 800);
    assert(edge_swipe_update(&s, 300, 710, false, 800) == EDGE_SWIPE_NONE);
    edge_swipe_update(&s, 100, 400, true, 800);
    edge_swipe_update(&s, 100, 300, true, 800);
    assert(edge_swipe_update(&s, 100, 300, false, 800) == EDGE_SWIPE_NONE);
    edge_swipe_update(&s, 100, 20, true, 800);
    edge_swipe_update(&s, 100, 80, true, 800);
    assert(edge_swipe_update(&s, 100, 80, false, 800) == EDGE_SWIPE_PANEL);
    puts("PASS: portrait/landscape exit, single delivery, short/horizontal/center rejection, top panel");
}
