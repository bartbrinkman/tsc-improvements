#pragma once
#include <windows.h>

// [render] view_distance_m (default 0 = the game's own): the distance in metres to which scenery
// tiles are loaded and drawn around the camera.
//
// The scenery manager keeps two square grids of 1024 m tiles around the camera (route scenery and
// scenario scenery) and a cull grid of 64 x 64 cells over the same area. The game makes them 4 x 4
// tiles, or 6 x 6 on the highest view distance setting: scenery reaches 1 to 2 km, or 2 to 3 km.
// With a view distance d, both grids are N x N tiles with N = 2 * (ceil(d / 1024) + 1), so every
// tile within d of the camera is loaded, and the cull grid cells grow to match. The camera's far
// plane is raised to at least N / 2 x 1024 m (the game uses 4000 m, or 10000 m on the highest setting).
// The grids are made when a route loads. Each model still has its own largest draw distance.
namespace tscfix::drawdistance {

// The grid width for a view distance in metres (0: the game's own), at most 20 tiles.
inline int GridTiles(int metres) {
    if (metres <= 0) return 0;
    int tiles = 2 * ((metres + 1023) / 1024 + 1);
    return tiles < 20 ? tiles : 20;
}

bool Install(HMODULE engine, int metres);

}  // namespace tscfix::drawdistance
