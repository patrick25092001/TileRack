// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#pragma once

// Cubic bezier easing curve with fixed end points (0,0) and (1,1), like Hyprland's "bezier = name, x0, y0, x1, y1".
// evaluate(t) solves x(s) = t for s (Newton + bisection fallback) and returns y(s), which may overshoot [0, 1].

#include "Config.h"

namespace tr::cfg
{

class Bezier
{
public:
    Bezier() = default;                                  // linear
    Bezier (float x0, float y0, float x1, float y1);
    explicit Bezier (const BezierDef& d) : Bezier (d.x0, d.y0, d.x1, d.y1) {}

    /** t in [0, 1] (clamped) -> eased progress; evaluate(0) == 0, evaluate(1) == 1. */
    float evaluate (float t) const noexcept;

private:
    float x0 = 0.0f, y0 = 0.0f, x1 = 1.0f, y1 = 1.0f;
    bool linear = true;
};

} // namespace tr::cfg
