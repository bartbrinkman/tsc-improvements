#include "drawdistance.h"

#include <MinHook.h>

#include <cstdint>

#include "engine_sites.h"
#include "log.h"

// Engine (game version v79.0a), read in the code:
// - cSceneryManager slots 9 and 10 make the grids of its two tile loaders (route and scenario
//   scenery): loader setup (loader, type, width, height, 1024.0, 1024.0), then the cull grid setup
//   (grid, 64, 64, cell, cell) with cell = (width + 2) * 1024 / 64 m.
// - The cull grid's ring walk visits all rings of the grid (the graphics engine's walk mode is 2
//   from its setup on), and each cell is tested against the camera frustum only.
// - cGraphicsEngine::SetViewDistance(level) keeps the level and sets the far plane at +0x1d0. The
//   main camera takes its far plane from there.
namespace tscfix::drawdistance {
namespace {

constexpr size_t kFarPlane = 0x1d0;

using GridsFn = void (*)(void* manager);
using LoaderSetupFn = void (*)(void* loader, int type, int width, int height, float sizeX, float sizeY);
using CullSetupFn = void (*)(void* grid, int cellsX, int cellsY, float cellX, float cellY);
using SetViewDistanceFn = void (*)(void* engine, int level);
GridsFn g_route = nullptr, g_scenario = nullptr;
LoaderSetupFn g_loaderSetup = nullptr;
CullSetupFn g_cullSetup = nullptr;
SetViewDistanceFn g_setViewDistance = nullptr;

int g_tiles = 0;
float g_far = 0;
thread_local bool t_inGrids = false;  // inside the scenery manager's grid setup

void LoaderSetup(void* loader, int type, int width, int height, float sizeX, float sizeY) {
    if (t_inGrids) {
        Log("view distance: scenery grid (type %d) %d x %d tiles instead of %d x %d", type, g_tiles, g_tiles, width, height);
        width = height = g_tiles;
    }
    g_loaderSetup(loader, type, width, height, sizeX, sizeY);
}

void CullSetup(void* grid, int cellsX, int cellsY, float cellX, float cellY) {
    if (t_inGrids && cellsX > 0 && cellsY > 0) {
        float cell = (g_tiles + 2) * 1024.0f / static_cast<float>(cellsX);
        Log("view distance: scenery cull grid %d x %d cells of %.0f m instead of %.0f m", cellsX, cellsY, cell, cellX);
        cellX = cellY = cell;
    }
    g_cullSetup(grid, cellsX, cellsY, cellX, cellY);
}

void Grids(GridsFn original, void* manager, const char* which) {
    Log("view distance: the scenery manager sets up its grids (%s)", which);
    t_inGrids = true;
    original(manager);
    t_inGrids = false;
}
void RouteGrids(void* manager) { Grids(g_route, manager, "slot 9"); }
void ScenarioGrids(void* manager) { Grids(g_scenario, manager, "slot 10"); }

void SetViewDistance(void* engine, int level) {
    g_setViewDistance(engine, level);
    float* farPlane = reinterpret_cast<float*>(static_cast<uint8_t*>(engine) + kFarPlane);
    if (*farPlane < g_far) {
        Log("view distance: far plane %.0f m instead of %.0f m (setting %d)", g_far, *farPlane, level);
        *farPlane = g_far;
    }
}

bool Hook(uintptr_t rva, HMODULE engine, void* detour, void** original) {
    if (!rva) return false;
    void* target = reinterpret_cast<uint8_t*>(engine) + rva;
    return MH_CreateHook(target, detour, original) == MH_OK && MH_EnableHook(target) == MH_OK;
}

}  // namespace

bool Install(HMODULE engine, int metres) {
    g_tiles = GridTiles(metres);
    if (!g_tiles) return false;
    g_far = static_cast<float>((g_tiles / 2 - 1) * 1024 + 1024);
    const uintptr_t* got = engine::Resolved(engine);
    MH_Initialize();
    bool ok = Hook(got[engine::LoaderGridSetup], engine, reinterpret_cast<void*>(&LoaderSetup), reinterpret_cast<void**>(&g_loaderSetup)) &&
              Hook(got[engine::CullGridSetup], engine, reinterpret_cast<void*>(&CullSetup), reinterpret_cast<void**>(&g_cullSetup)) &&
              Hook(got[engine::SceneryGridsRoute], engine, reinterpret_cast<void*>(&RouteGrids), reinterpret_cast<void**>(&g_route)) &&
              Hook(got[engine::SceneryGridsScenario], engine, reinterpret_cast<void*>(&ScenarioGrids), reinterpret_cast<void**>(&g_scenario)) &&
              Hook(got[engine::SetViewDistance], engine, reinterpret_cast<void*>(&SetViewDistance), reinterpret_cast<void**>(&g_setViewDistance));
    Log("view distance: %d m: scenery grids %d x %d tiles (every tile within %d m), far plane at least %.0f m: %s", metres, g_tiles, g_tiles,
        (g_tiles / 2 - 1) * 1024, g_far, ok ? "on" : "NOT installed");
    return ok;
}

}  // namespace tscfix::drawdistance
