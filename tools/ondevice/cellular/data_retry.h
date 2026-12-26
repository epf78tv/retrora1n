/*
 * Skeuse - iOS 6.1.4 on iPhone SE (1st gen, A9).
 * Copyright (C) 2026  KiwiOnGit
 * Co-authored (this file): Pavel Bibichenko
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 */
#pragma once

typedef struct {
    double last;
    unsigned delay;
} DataRetry;

// Observe success even during backoff. Route changes can wake the run loop
// many times per attempt, so only an actual request advances the delay.
static inline int shouldActivate(DataRetry *retry, int active, double now) {
    if (active) {
        *retry = (DataRetry){0};
        return 0;
    }
    double elapsed = now - retry->last;
    if (elapsed >= 0 && elapsed < retry->delay)
        return 0;
    retry->last = now;
    retry->delay = retry->delay ? retry->delay * 2 : 5;
    if (retry->delay > 60) retry->delay = 60;
    return 1;
}
