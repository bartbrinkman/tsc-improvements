#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

// The outline of a flat mesh drawn as a triangle strip, as a triangle fan (a triangle list over the
// mesh's own vertex indices). The outline is taken in uv: the convex hull of the strip's uvs, without
// points on a straight edge. For a mesh whose uv is one flat map of its place (a screen), that is the
// mesh's own outline, and parts drawn inside it (with uv inside it) are not part of it. The triangles
// have the winding of the strip's own front. Empty when the strip has no whole triangle or the hull
// has fewer than 3 corners.
namespace tscfix::screenoutline {

inline std::vector<uint32_t> OutlineFan(const std::vector<uint32_t>& strip, const std::vector<float>& uv) {
    std::vector<uint32_t> fan;
    size_t n = strip.size();
    if (n < 3 || uv.size() < n * 2) return fan;
    auto turn = [&](size_t a, size_t b, size_t c) {
        return (static_cast<double>(uv[b * 2]) - uv[a * 2]) * (static_cast<double>(uv[c * 2 + 1]) - uv[a * 2 + 1]) -
               (static_cast<double>(uv[b * 2 + 1]) - uv[a * 2 + 1]) * (static_cast<double>(uv[c * 2]) - uv[a * 2]);
    };
    // The strip's front: the turn of its first whole triangle (a strip's odd triangles are wound the other way).
    double front = 0;
    for (size_t k = 0; k + 2 < n && front == 0; ++k)
        if (strip[k] != strip[k + 1] && strip[k + 1] != strip[k + 2] && strip[k] != strip[k + 2]) front = (k & 1) ? -turn(k, k + 1, k + 2) : turn(k, k + 1, k + 2);
    if (front == 0) return fan;
    // Convex hull (monotone chain) of the strip positions by uv, counter-clockwise in uv.
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return uv[a * 2] != uv[b * 2] ? uv[a * 2] < uv[b * 2] : uv[a * 2 + 1] < uv[b * 2 + 1];
    });
    std::vector<size_t> hull;
    const double eps = 1e-12;
    for (int pass = 0; pass < 2; ++pass) {
        size_t floor = hull.size();
        for (size_t i : order) {
            while (hull.size() >= floor + 2 && turn(hull[hull.size() - 2], hull.back(), i) <= eps) hull.pop_back();
            hull.push_back(i);
        }
        hull.pop_back();  // (the end point starts the other half)
        std::reverse(order.begin(), order.end());
    }
    if (hull.size() < 3) return fan;
    // The fan from the first corner; turned round when the strip's front turns the other way.
    for (size_t i = 1; i + 1 < hull.size(); ++i) {
        size_t a = hull[0], b = hull[i], c = hull[i + 1];
        if (front < 0) std::swap(b, c);
        fan.insert(fan.end(), {strip[a], strip[b], strip[c]});
    }
    return fan;
}

}  // namespace tscfix::screenoutline
