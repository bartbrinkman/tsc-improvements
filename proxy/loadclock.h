#pragma once
#include <windows.h>

// The engine's loading fibers (see loadclock.cpp).
//   [fixes] precise_load_clock: the fibers' slice clock counts true milliseconds.
//   [experiments] fiber_time: log the time the game thread spends in the loading fibers per frame.
//   [fixes] idle_loading: the loading fibers also work in the time the game thread would wait for the
//   render thread at the end of a frame (needs the render thread; switches the precise clock on).
namespace tscfix::loadclock {

// clock: replace the slice clock (it stays the engine's own until SetActive(true)).
// fiberTime: install the instrument. False when nothing was installed.
// idleLoading: install the idle loading (it stays off until SetIdleActive(true)).
bool Install(HMODULE engine, bool clock, bool fiberTime, bool idleLoading);

// The precise clock on or off. Any thread may call this: the change is made on the fibers' own
// thread, at the next reading of the clock.
void SetActive(bool active);

// Idle loading on or off (also switches the precise clock and the render thread's deferred pacing).
void SetIdleActive(bool active);

}  // namespace tscfix::loadclock
