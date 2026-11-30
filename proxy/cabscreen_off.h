#pragma once
#include <windows.h>
#include <d3d9.h>

// The cab display and the train it shows are not part of every build (cabscreen.h, trainconsist.h).
// Without them: this stand-in, with the display always off.
namespace tscfix::cabscreen {
using DrawIndexedFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
inline void Configure(const char*) {}
inline bool Enabled() { return false; }
inline HRESULT DrawIndexed(DrawIndexedFn orig, IDirect3DDevice9* d, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT verts, UINT start, UINT prims) {
    return orig(d, type, base, minIndex, verts, start, prims);
}
inline void OnPresent(IDirect3DDevice9*) {}
inline void OnReset() {}
}  // namespace tscfix::cabscreen

namespace tscfix::trainconsist {
inline bool Install(HMODULE) { return false; }
}  // namespace tscfix::trainconsist
