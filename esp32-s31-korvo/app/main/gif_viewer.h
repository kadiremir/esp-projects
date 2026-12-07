/* GIF viewer: the app itself and its auto-swipe setting (kept in NVS). */
#pragma once
#include <stdbool.h>

void gif_viewer_open(void);

bool gif_autoswipe(void);                /* move to the next GIF by itself; off by default */
void gif_set_autoswipe(bool on);
int  gif_interval_min(void);             /* 3, 5 or 10; 3 by default */
void gif_set_interval_min(int minutes);
