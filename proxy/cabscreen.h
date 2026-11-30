#pragma once
#include <windows.h>
#include <d3d9.h>

// [cabscreen] enabled=1: the train display in the cab of the ChrisTrains NS SLT (the right-hand
// screen) shows pages of the mod (cabpages.h) that the player clicks with the mouse.
// - The display: the draw call of the screen mesh (a strip of draw_prims triangles over draw_verts
//   vertices, with a 1024 x 1024 DXT5 texture bound) gets the mod's texture instead of the cab
//   atlas. The pages fill the part of the texture that the screen shows (uv = u0,v0,u1,v1).
// - The click: on a left mouse press, the next draw of the screen is first drawn into the one pixel
//   under the cursor with a pixel shader that writes the texture coordinate. That pixel is copied
//   out before the game's own draw covers it, and read back at Present. So the mod knows the point
//   of the screen under the cursor without the camera matrices, and parts in front of the screen
//   (a hand, a lever) hide it as in the picture.
namespace tscfix::cabscreen {

using DrawIndexedFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);

void Configure(const char* iniPath);
bool Enabled();
// For the DrawIndexedPrimitive hooks: the draw, with the display's texture and pick when it is the screen.
HRESULT DrawIndexed(DrawIndexedFn orig, IDirect3DDevice9* d, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT verts, UINT start, UINT prims);
void OnPresent(IDirect3DDevice9* d);  // before the real Present
void OnReset();

}  // namespace tscfix::cabscreen
