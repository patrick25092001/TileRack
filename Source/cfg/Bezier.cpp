// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The TileRack authors

#include "Bezier.h"

#include <cmath>

namespace tr::cfg
{

Bezier::Bezier (float ax0, float ay0, float ax1, float ay1)
    : x0 (juce::jlimit (0.0f, 1.0f, ax0)), y0 (ay0),
      x1 (juce::jlimit (0.0f, 1.0f, ax1)), y1 (ay1)
{
    // With both control points on the diagonal the curve is the identity.
    linear = std::abs (x0 - y0) < 1.0e-6f && std::abs (x1 - y1) < 1.0e-6f;
}

float Bezier::evaluate (float t) const noexcept
{
    if (! (t > 0.0f))   // also catches NaN
        return 0.0f;

    if (t >= 1.0f)
        return 1.0f;

    if (linear)
        return t;

    // B(s) = 3(1-s)^2 s P1 + 3(1-s) s^2 P2 + s^3, with P0 = (0,0), P3 = (1,1)
    const auto coord = [] (double s, double p1, double p2)
    {
        const auto u = 1.0 - s;
        return 3.0 * u * u * s * p1 + 3.0 * u * s * s * p2 + s * s * s;
    };

    const auto slope = [] (double s, double p1, double p2)
    {
        const auto u = 1.0 - s;
        return 3.0 * u * u * p1 + 6.0 * u * s * (p2 - p1) + 3.0 * s * s * (1.0 - p2);
    };

    const double target = t;
    double s = target;

    // Newton first (fast for well-behaved curves) ...
    for (int i = 0; i < 8; ++i)
    {
        const auto err = coord (s, x0, x1) - target;

        if (std::abs (err) < 1.0e-7)
            return (float) coord (s, y0, y1);

        const auto d = slope (s, x0, x1);

        if (std::abs (d) < 1.0e-6)
            break;

        s = juce::jlimit (0.0, 1.0, s - err / d);
    }

    // ... then bisection (x(s) is monotonic because the control x values are clamped to [0, 1]).
    double lo = 0.0, hi = 1.0;
    s = target;

    for (int i = 0; i < 60; ++i)
    {
        const auto x = coord (s, x0, x1);

        if (std::abs (x - target) < 1.0e-7)
            break;

        if (x < target)
            lo = s;
        else
            hi = s;

        s = 0.5 * (lo + hi);
    }

    return (float) coord (s, y0, y1);
}

} // namespace tr::cfg
