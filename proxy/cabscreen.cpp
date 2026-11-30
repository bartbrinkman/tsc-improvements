#include "cabscreen.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <vector>

#include "cabpages.h"
#include "screenoutline.h"
#include "log.h"

namespace tscfix::cabscreen {
namespace {

bool g_on = false;
int g_scale = 2;                                   // the mod's texture is 1024 * scale texels square
int g_test = 0;                                    // (test) 1: plain white instead of the pages, 2: white with a grid
UINT g_prims = 196, g_verts = 118;                 // the screen mesh of the NS SLT cab
float g_uv[4] = {0.3648f, 0.5149f, 0.8963f, 0.9030f};  // the part of the atlas that the screen shows
// The original display's moving parts, by start index after the screen's draw (in the same index
// buffer) and triangle count: braking tape, traction tape, door lamps, brake lamps
// (hide=start:triangles,... in the ini). Not by base vertex: a depth pass draws them from another
// vertex stream, and a part left there shows its outline in the lighting.
struct Hide {
    UINT start;
    UINT prims;
};
constexpr int kMaxHides = 16;
Hide g_hide[kMaxHides];
int g_hides = 0;
const void* g_screenIndices = nullptr;  // the index buffer of the screen's last draw (compared only)
UINT g_screenStart = 0;
INT g_screenBase = 0;

// The original display's unit number: a model of four quads (a strip of 2 triangles over 4
// vertices), each with one numeral texture (128 x 128 DXT5). The numeral textures are known by a
// hash of their top level (FNV-1a 64 over the 16 KiB of blocks), and their draws are dropped.
constexpr uint64_t kNumerals[] = {0xbda6310f3435bf8cull, 0x06890342dea4c994ull, 0x44d7c91e739c07d4ull, 0x4de39d38f43fd249ull,
                                  0xaa863789a0eae971ull, 0x0b11432bd0f55c53ull, 0x1b0e6e0d055d8e13ull, 0x1377cdacde8c0f6dull,
                                  0x94e2d865e9461a14ull, 0xbd15b3eef9bfa29bull, 0x3b9fee274047cf25ull};
struct Known {
    int digit;  // 0 to 9, 10 for the blank numeral, -1: not a numeral
    unsigned frame;  // when it was hashed (a texture at the same address later can be another one)
};
std::unordered_map<const void*, Known> g_known;
unsigned g_frame = 0;
int g_numeralLogs = 0;
// The unit number: the digits of the dropped draws, with their start index, per frame. In the
// number model the quad of digit position K (texture slot primarynumber_K) starts at index 4 K.
struct Digit {
    UINT start;
    int digit;
};
Digit g_digits[16];
int g_digitCount = 0, g_unitNumber = -1;
int NumeralOf(IDirect3DTexture9* t) {
    auto it = g_known.find(t);
    if (it != g_known.end() && g_frame - it->second.frame < 600) return it->second.digit;
    if (g_known.size() > 4096) g_known.clear();
    int digit = -1;
    D3DLOCKED_RECT lr{};
    HRESULT hr = t->LockRect(0, &lr, nullptr, D3DLOCK_READONLY | D3DLOCK_NOSYSLOCK);
    if (SUCCEEDED(hr)) {
        uint64_t h = 0xcbf29ce484222325ull;
        for (int row = 0; row < 32; ++row) {  // 32 rows of 4 x 4 blocks, 512 bytes each
            const uint8_t* p = static_cast<const uint8_t*>(lr.pBits) + static_cast<size_t>(row) * lr.Pitch;
            for (int i = 0; i < 512; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
        }
        t->UnlockRect(0);
        for (int k = 0; k < static_cast<int>(ARRAYSIZE(kNumerals)); ++k)
            if (h == kNumerals[k]) digit = k;
    }
    bool numeral = digit >= 0;
    if (g_numeralLogs < 12 && (numeral || FAILED(hr)))
        ++g_numeralLogs, Log("cab screen: %s", SUCCEEDED(hr) ? "a numeral texture of the unit number found; its draws are dropped" : "a 128 x 128 texture could not be read");
    g_known[t] = Known{digit, g_frame};
    return digit;
}
bool NumeralBound(IDirect3DDevice9* d, UINT start) {
    int digit = -1;
    for (DWORD s = 0; s < 4 && digit < 0; ++s) {
        IDirect3DBaseTexture9* t = nullptr;
        if (FAILED(d->GetTexture(s, &t)) || !t) continue;
        D3DSURFACE_DESC desc{};
        if (t->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(static_cast<IDirect3DTexture9*>(t)->GetLevelDesc(0, &desc)) && desc.Width == 128 &&
            desc.Height == 128 && desc.Format == D3DFMT_DXT5)
            digit = NumeralOf(static_cast<IDirect3DTexture9*>(t));
        t->Release();
    }
    if (digit >= 0 && g_digitCount < 16) g_digits[g_digitCount++] = Digit{start, digit};
    return digit >= 0;
}
// At the end of a frame: four digit draws at starts s, s + 4, s + 8, s + 12 are the number, in that
// order (blank numerals left out).
void UnitNumberFrame() {
    std::sort(g_digits, g_digits + g_digitCount, [](const Digit& a, const Digit& b) { return a.start < b.start; });
    int at = -1;
    for (int i = 0; i + 3 < g_digitCount && at < 0; ++i)
        if (g_digits[i + 1].start == g_digits[i].start + 4 && g_digits[i + 2].start == g_digits[i].start + 8 && g_digits[i + 3].start == g_digits[i].start + 12) at = i;
    if (at >= 0) {
        int number = 0;
        for (int i = at + 3; i >= at; --i)  // (the highest start is the first digit: 2611 is drawn as 0:1 4:1 8:6 12:2)
            if (g_digits[i].digit < 10) number = number * 10 + g_digits[i].digit;
        if (number != g_unitNumber) {
            char seq[160] = "";
            int n = 0;
            for (int i = 0; i < g_digitCount; ++i) n += sprintf_s(seq + n, sizeof seq - n, "%u:%d ", g_digits[i].start, g_digits[i].digit);
            Log("cab screen: unit number %d (digits drawn in this frame: %s)", number, seq);
            g_unitNumber = number;
            cabpages::SetUnitNumber(number);
        }
    }
    g_digitCount = 0;
}
bool Compressed(D3DFORMAT f) { return f == D3DFMT_DXT1 || f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5; }

IDirect3DTexture9* g_tex = nullptr;      // what the screen draws (default pool, mip levels made by the card)
IDirect3DTexture9* g_staging = nullptr;  // the same in system memory; the pages are copied into it
RECT g_rect{};                           // texels of the pages on both
unsigned g_seen = 0;
bool g_fresh = true;  // the card's copy needs the whole staging texture (new, or after a Reset)
bool g_failed = false;

// --- the click pick ---
struct Blob : IUnknown {
    virtual void* STDMETHODCALLTYPE GetBufferPointer() = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetBufferSize() = 0;
};
using CompileFn = HRESULT(WINAPI*)(const void* src, SIZE_T size, const char* name, const void* defines, void* include, const char* entry,
                                   const char* target, UINT flags1, UINT flags2, Blob** code, Blob** errors);
using DisassembleFn = HRESULT(WINAPI*)(const void* src, SIZE_T size, UINT flags, const char* comments, Blob** text);

enum Kind { kNone, kByte, kFloat };
// Where the vertex shader puts the atlas coordinate differs by pass (the shadow pass: TEXCOORD0.xy;
// the main view: TEXCOORD0 is a float4). The pick draws each candidate into its own pixel of a 3 x 1
// target, and the first one that lands in the screen's part of the atlas is the coordinate.
constexpr int kCandidates = 3;
const char* const kCandidateInput[kCandidates] = {"float4 t : TEXCOORD0", "float2 t : TEXCOORD1", "float4 t : TEXCOORD0"};
const char* const kCandidateUv[kCandidates] = {"t.xy", "t.xy", "t.zw"};
const char* const kCandidateName[kCandidates] = {"TEXCOORD0.xy", "TEXCOORD1.xy", "TEXCOORD0.zw"};
IDirect3DPixelShader9* g_ps[2][2][kCandidates] = {};  // [shader model 3][float target][candidate]
bool g_psFailed[2][2][kCandidates] = {};
struct Pick {
    IDirect3DSurface9* rt = nullptr;   // kCandidates x 1, the format of the game's target
    IDirect3DSurface9* sys = nullptr;  // the same in system memory
    IDirect3DQuery9* query = nullptr;  // samples of the pick draw (0: the screen is not under the cursor)
    D3DFORMAT format = D3DFMT_UNKNOWN;
    bool pending = false;
} g_pick;
bool g_pickWanted = false;
int g_pickAge = 0;
POINT g_pickAt{};  // cursor in the window's client area at the press
SIZE g_client{};
UINT g_backWidth = 0, g_backHeight = 0;
HWND g_window = nullptr;
bool g_down = false;
int g_logs = 0;  // log lines of picks so far (the first few are logged)

Kind KindOf(D3DFORMAT f) {
    switch (f) {
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: case D3DFMT_A2R10G10B10: case D3DFMT_A2B10G10R10:
            return kByte;
        case D3DFMT_A16B16G16R16F: case D3DFMT_G16R16F: case D3DFMT_A32B32G32R32F: case D3DFMT_G32R32F:
            return kFloat;
        default:
            return kNone;
    }
}
float Half(uint16_t h) {
    int e = (h >> 10) & 31, m = h & 1023;
    float v = e == 0 ? std::ldexp(static_cast<float>(m), -24) : std::ldexp(static_cast<float>(m | 1024), e - 25);
    return (h & 0x8000) ? -v : v;
}
// The pixel of the pick: in an 8-bit target the coordinate has 12 bits per axis (high 8 bits in red
// and green, the low 4 of each in blue); a float target holds it as it is.
bool Decode(D3DFORMAT f, const void* p, float& u, float& v) {
    DWORD x = *static_cast<const DWORD*>(p);
    auto bytes = [&](int r, int g, int b) {
        u = (r * 16 + (b >> 4)) / 4095.0f;
        v = (g * 16 + (b & 15)) / 4095.0f;
    };
    auto ten = [](DWORD c) { return static_cast<int>((c * 255 + 511) / 1023); };
    switch (f) {
        case D3DFMT_A8R8G8B8: case D3DFMT_X8R8G8B8: bytes((x >> 16) & 255, (x >> 8) & 255, x & 255); return true;
        case D3DFMT_A8B8G8R8: case D3DFMT_X8B8G8R8: bytes(x & 255, (x >> 8) & 255, (x >> 16) & 255); return true;
        case D3DFMT_A2R10G10B10: bytes(ten((x >> 20) & 1023), ten((x >> 10) & 1023), ten(x & 1023)); return true;
        case D3DFMT_A2B10G10R10: bytes(ten(x & 1023), ten((x >> 10) & 1023), ten((x >> 20) & 1023)); return true;
        case D3DFMT_A16B16G16R16F: case D3DFMT_G16R16F:
            u = Half(static_cast<const uint16_t*>(p)[0]), v = Half(static_cast<const uint16_t*>(p)[1]);
            return true;
        case D3DFMT_A32B32G32R32F: case D3DFMT_G32R32F:
            u = static_cast<const float*>(p)[0], v = static_cast<const float*>(p)[1];
            return true;
        default:
            return false;
    }
}

HMODULE Compiler() {
    static HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
    return m;
}
int BytesPerPixel(D3DFORMAT f) {
    return f == D3DFMT_A32B32G32R32F ? 16 : f == D3DFMT_A16B16G16R16F || f == D3DFMT_G32R32F ? 8 : 4;
}
IDirect3DPixelShader9* PickShader(IDirect3DDevice9* d, int sm3, int floats, int c) {
    IDirect3DPixelShader9*& ps = g_ps[sm3][floats][c];
    if (ps || g_psFailed[sm3][floats][c]) return ps;
    g_psFailed[sm3][floats][c] = true;
    auto compile = Compiler() ? reinterpret_cast<CompileFn>(GetProcAddress(Compiler(), "D3DCompile")) : nullptr;
    if (!compile) return nullptr;
    char source[512];
    if (floats)
        sprintf_s(source, "float4 main(%s) : COLOR { return float4(%s, 0, 1); }\n", kCandidateInput[c], kCandidateUv[c]);
    else
        sprintf_s(source,
                  "float4 main(%s) : COLOR {\n"
                  "  float2 a = floor(saturate(%s) * 4095.0 + 0.5);\n"
                  "  float2 hi = floor(a / 16.0);\n"
                  "  float2 lo = a - hi * 16.0;\n"
                  "  return float4(hi / 255.0, (lo.x * 16.0 + lo.y) / 255.0, 1.0);\n"
                  "}\n",
                  kCandidateInput[c], kCandidateUv[c]);
    Blob* code = nullptr;
    Blob* errors = nullptr;
    HRESULT hr = compile(source, strlen(source), "tscfix_cabpick", nullptr, nullptr, "main", sm3 ? "ps_3_0" : "ps_2_0", 0, 0, &code, &errors);
    if (errors) {
        Log("cab screen: pick shader: %s", static_cast<const char*>(errors->GetBufferPointer()));
        errors->Release();
    }
    if (FAILED(hr) || !code) return nullptr;
    hr = d->CreatePixelShader(static_cast<const DWORD*>(code->GetBufferPointer()), &ps);
    code->Release();
    if (FAILED(hr)) return ps = nullptr;
    g_psFailed[sm3][floats][c] = false;
    return ps;
}
// (once) The declarations of the game's vertex shader of the screen: the pick reads TEXCOORD0.
void LogVertexShader(const std::vector<DWORD>& code) {
    auto disassemble = Compiler() ? reinterpret_cast<DisassembleFn>(GetProcAddress(Compiler(), "D3DDisassemble")) : nullptr;
    Blob* text = nullptr;
    if (!disassemble || FAILED(disassemble(code.data(), code.size() * 4, 0, nullptr, &text)) || !text) return;
    std::string all(static_cast<const char*>(text->GetBufferPointer()), text->GetBufferSize()), line, dcl;
    text->Release();
    for (size_t a = 0; a < all.size();) {
        size_t b = all.find('\n', a);
        if (b == std::string::npos) b = all.size();
        line = all.substr(a, b - a);
        size_t at = line.find_first_not_of(" \t");
        if (at != std::string::npos && (line.compare(at, 4, "dcl_") == 0 || line.compare(at, 3, "vs_") == 0)) dcl += " |" + line.substr(at);
        a = b + 1;
    }
    Log("cab screen: vertex shader of the screen:%s", dcl.c_str());
}

void ReleasePick() {
    if (g_pick.rt) g_pick.rt->Release();
    if (g_pick.sys) g_pick.sys->Release();
    if (g_pick.query) g_pick.query->Release();
    g_pick = Pick{};
}

bool Ready(IDirect3DDevice9* d) {
    if (g_failed) return false;
    if (g_tex) return true;
    UINT size = 1024u * static_cast<UINT>(g_scale);
    if (!g_staging) {
        if (FAILED(d->CreateTexture(size, size, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &g_staging, nullptr))) {
            g_failed = true;
            Log("cab screen: no staging texture");
            return false;
        }
        D3DLOCKED_RECT lr{};
        if (SUCCEEDED(g_staging->LockRect(0, &lr, nullptr, 0))) {  // round the pages: the screen's dark edge (for the coarse mip levels)
            for (UINT y = 0; y < size; ++y) {
                uint32_t* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch);
                for (UINT x = 0; x < size; ++x) row[x] = 0xff05090du;
            }
            g_staging->UnlockRect(0);
        }
        g_rect = RECT{static_cast<LONG>(std::floor(g_uv[0] * size)), static_cast<LONG>(std::floor(g_uv[1] * size)),
                      static_cast<LONG>(std::ceil(g_uv[2] * size)), static_cast<LONG>(std::ceil(g_uv[3] * size))};
        cabpages::Start(g_rect.right - g_rect.left, g_rect.bottom - g_rect.top);
    }
    if (FAILED(d->CreateTexture(size, size, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_tex, nullptr))) {
        g_failed = true;
        Log("cab screen: no texture of %u texels", size);
        return false;
    }
    g_fresh = true;
    Log("cab screen: the display draw is found; texture of %u texels, pages at %ld,%ld to %ld,%ld", size, g_rect.left, g_rect.top, g_rect.right, g_rect.bottom);
    return true;
}

void Upload(IDirect3DDevice9* d) {
    bool changed = false;
    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(g_staging->LockRect(0, &lr, &g_rect, D3DLOCK_NO_DIRTY_UPDATE))) {
        changed = cabpages::Take(g_seen, static_cast<uint8_t*>(lr.pBits), lr.Pitch);
        if (changed && g_test) {  // (test) white, or white with a black grid of straight lines every 32 texels
            int w = g_rect.right - g_rect.left, h = g_rect.bottom - g_rect.top;
            for (int y = 0; y < h; ++y) {
                auto* row = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(lr.pBits) + static_cast<size_t>(y) * lr.Pitch);
                for (int x = 0; x < w; ++x) row[x] = g_test == 2 && (x % 32 < 2 || y % 32 < 2) ? 0xff000000u : 0xffffffffu;
            }
        }
        g_staging->UnlockRect(0);
    }
    if (g_fresh) g_staging->AddDirtyRect(nullptr);
    else if (changed) g_staging->AddDirtyRect(&g_rect);
    else return;
    if (SUCCEEDED(d->UpdateTexture(g_staging, g_tex))) g_tex->GenerateMipSubLevels();
    g_fresh = false;
}

HRESULT DrawScreen(IDirect3DDevice9* d, DrawIndexedFn orig, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT verts, UINT start, UINT prims);

void DoPick(IDirect3DDevice9* d, DrawIndexedFn orig, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT verts, UINT start, UINT prims) {
    IDirect3DSurface9* target = nullptr;
    if (FAILED(d->GetRenderTarget(0, &target)) || !target) return;
    D3DSURFACE_DESC desc{};
    target->GetDesc(&desc);
    // The main view: at least the back buffer's size, in its shape (not the row of shadow maps, 5120 x 1024).
    if (desc.Width < g_backWidth || static_cast<uint64_t>(desc.Width) * g_backHeight != static_cast<uint64_t>(desc.Height) * g_backWidth ||
        !g_client.cx || !g_client.cy) {
        target->Release();
        return;
    }
    g_pickWanted = false;
    LONG px = g_pickAt.x * static_cast<LONG>(desc.Width) / g_client.cx, py = g_pickAt.y * static_cast<LONG>(desc.Height) / g_client.cy;
    Kind kind = KindOf(desc.Format);
    IDirect3DVertexShader9* vs = nullptr;
    d->GetVertexShader(&vs);
    int sm3 = 0;
    if (vs) {
        UINT size = 0;
        vs->GetFunction(nullptr, &size);
        std::vector<DWORD> code(size / 4);
        if (size && SUCCEEDED(vs->GetFunction(code.data(), &size))) {
            sm3 = (code[0] & 0xff00) >= 0x0300;
            static bool logged = false;
            if (!logged) logged = true, LogVertexShader(code);
        }
        vs->Release();
    }
    IDirect3DPixelShader9* ps[kCandidates] = {};
    bool shaders = kind != kNone && vs;
    for (int c = 0; c < kCandidates && shaders; ++c) shaders = (ps[c] = PickShader(d, sm3, kind == kFloat, c)) != nullptr;
    if (!shaders || px < 0 || py < 0 || px >= static_cast<LONG>(desc.Width) || py >= static_cast<LONG>(desc.Height)) {
        if (g_logs < 8) ++g_logs, Log("cab screen: no pick (target format %d, vertex shader %s, at %ld,%ld of %ux%u)", static_cast<int>(desc.Format), vs ? "yes" : "none", px, py, desc.Width, desc.Height);
        target->Release();
        return;
    }
    if (g_pick.format != desc.Format) {
        ReleasePick();
        if (FAILED(d->CreateRenderTarget(kCandidates, 1, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &g_pick.rt, nullptr)) ||
            FAILED(d->CreateOffscreenPlainSurface(kCandidates, 1, desc.Format, D3DPOOL_SYSTEMMEM, &g_pick.sys, nullptr)) ||
            FAILED(d->CreateQuery(D3DQUERYTYPE_OCCLUSION, &g_pick.query))) {
            ReleasePick();
            target->Release();
            Log("cab screen: no pick surfaces for format %d", static_cast<int>(desc.Format));
            return;
        }
        g_pick.format = desc.Format;
    }
    // The game's states of the draw, except for the pixel shader and what keeps the pick to one pixel of target 0.
    static const D3DRENDERSTATETYPE kStates[] = {D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_SRGBWRITEENABLE, D3DRS_COLORWRITEENABLE,
                                                 D3DRS_COLORWRITEENABLE1, D3DRS_COLORWRITEENABLE2, D3DRS_COLORWRITEENABLE3, D3DRS_SCISSORTESTENABLE,
                                                 D3DRS_ZWRITEENABLE, D3DRS_STENCILENABLE};
    static const DWORD kPick[] = {FALSE, FALSE, FALSE, 0xf, 0, 0, 0, TRUE, FALSE, FALSE};
    DWORD saved[ARRAYSIZE(kStates)] = {};
    for (size_t i = 0; i < ARRAYSIZE(kStates); ++i) d->GetRenderState(kStates[i], &saved[i]), d->SetRenderState(kStates[i], kPick[i]);
    RECT oldScissor{}, pixel{px, py, px + 1, py + 1};
    d->GetScissorRect(&oldScissor);
    d->SetScissorRect(&pixel);
    IDirect3DPixelShader9* oldPs = nullptr;
    d->GetPixelShader(&oldPs);
    for (int c = 0; c < kCandidates; ++c) {
        d->SetPixelShader(ps[c]);
        if (!c) g_pick.query->Issue(D3DISSUE_BEGIN);
        DrawScreen(d, orig, type, base, minIndex, verts, start, prims);
        if (!c) g_pick.query->Issue(D3DISSUE_END);
        RECT to{c, 0, c + 1, 1};
        d->StretchRect(target, &pixel, g_pick.rt, &to, D3DTEXF_NONE);  // before the next draw covers the pixel
    }
    d->SetPixelShader(oldPs);
    if (oldPs) oldPs->Release();
    d->SetScissorRect(&oldScissor);
    for (size_t i = 0; i < ARRAYSIZE(kStates); ++i) d->SetRenderState(kStates[i], saved[i]);
    target->Release();
    g_pick.pending = true;
}

// The screen mesh has T-junctions (121: its pieces follow the boxes of the original picture). On
// the original texture the hairline cracks along them fell on dark lines; on the pages they show
// the console behind. Every crack lies on a triangle edge, so the mesh is drawn once more as
// wireframe with the same states: the edge lines fill the cracks with the page under them.
// The screen is replaced as a whole: the original screen mesh (with the original display's bar
// frames in it) is not drawn in any pass. In its place: its outline (an octagon: a rectangle with
// cut corners) as a triangle fan over the mesh's own corner vertices (screenoutline.h), in an index
// buffer of ours, so every pass draws it with its own vertex stream and shaders.
IDirect3DIndexBuffer9* g_quad = nullptr;  // (default pool; made again after a Reset)
std::vector<uint32_t> g_quadIndices;
D3DFORMAT g_quadFormat = D3DFMT_INDEX16;
bool g_quadKnown = false, g_quadTried = false;

bool MakeQuadBuffer(IDirect3DDevice9* d) {
    UINT size = g_quadFormat == D3DFMT_INDEX32 ? 4 : 2, bytes = static_cast<UINT>(g_quadIndices.size()) * size;
    if (FAILED(d->CreateIndexBuffer(bytes, D3DUSAGE_WRITEONLY, g_quadFormat, D3DPOOL_DEFAULT, &g_quad, nullptr))) return false;
    void* p = nullptr;
    if (FAILED(g_quad->Lock(0, bytes, &p, 0))) {
        g_quad->Release(), g_quad = nullptr;
        return false;
    }
    for (size_t i = 0; i < g_quadIndices.size(); ++i)
        if (size == 4) static_cast<uint32_t*>(p)[i] = g_quadIndices[i];
        else static_cast<uint16_t*>(p)[i] = static_cast<uint16_t>(g_quadIndices[i]);
    g_quad->Unlock();
    return true;
}
// Reads the strip's indices and, per index, the vertex's screen uv; nullptr or why not.
const char* ReadScreen(IDirect3DDevice9* d, INT base, UINT start, UINT prims, std::vector<uint32_t>& strip, std::vector<float>& uv, D3DFORMAT& format) {
    IDirect3DIndexBuffer9* ib = nullptr;
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DVertexDeclaration9* decl = nullptr;
    UINT offset = 0, stride = 0, els = 0;
    D3DVERTEXELEMENT9 el[MAXD3DDECLLENGTH + 1];
    const char* why = nullptr;
    if (FAILED(d->GetIndices(&ib)) || !ib || FAILED(d->GetStreamSource(0, &vb, &offset, &stride)) || !vb || FAILED(d->GetVertexDeclaration(&decl)) || !decl ||
        FAILED(decl->GetDeclaration(el, &els)))
        why = "no buffers or declaration";
    std::vector<int> uvAt;  // the float2 texcoords of stream 0
    for (UINT i = 0; !why && i < els && el[i].Stream != 0xff; ++i)
        if (el[i].Stream == 0 && el[i].Usage == D3DDECLUSAGE_TEXCOORD && el[i].Type == D3DDECLTYPE_FLOAT2) uvAt.push_back(el[i].Offset);
    if (!why && uvAt.empty()) why = "no float2 texcoord";
    void* p = nullptr;
    UINT size = 2;
    if (!why) {
        D3DINDEXBUFFER_DESC id{};
        ib->GetDesc(&id);
        format = id.Format;
        size = id.Format == D3DFMT_INDEX32 ? 4 : 2;
        if (FAILED(ib->Lock(start * size, (prims + 2) * size, &p, D3DLOCK_READONLY))) why = "the index buffer cannot be read";
    }
    if (!why) {
        strip.resize(prims + 2);
        for (UINT i = 0; i < prims + 2; ++i) strip[i] = size == 4 ? static_cast<uint32_t*>(p)[i] : static_cast<uint16_t*>(p)[i];
        ib->Unlock();
    }
    void* vp = nullptr;
    if (!why && FAILED(vb->Lock(0, 0, &vp, D3DLOCK_READONLY))) why = "the vertex buffer cannot be read";
    if (!why) {
        const uint8_t* v = static_cast<const uint8_t*>(vp);
        D3DVERTEXBUFFER_DESC vd{};
        vb->GetDesc(&vd);
        uint32_t top = *std::max_element(strip.begin(), strip.end());
        if (offset + (static_cast<UINT64>(base) + top + 1) * stride > vd.Size) why = "indices past the vertex buffer";
        // The texcoord with the atlas' screen part: the one whose values all lie in g_uv.
        int chosen = -1;
        for (size_t k = 0; !why && chosen < 0 && k < uvAt.size(); ++k) {
            bool inside = true;
            for (uint32_t i : strip) {
                const float* t = reinterpret_cast<const float*>(v + offset + (base + i) * stride + uvAt[k]);
                inside &= t[0] > g_uv[0] - 0.01f && t[0] < g_uv[2] + 0.01f && t[1] > g_uv[1] - 0.01f && t[1] < g_uv[3] + 0.01f;
            }
            if (inside) chosen = uvAt[k];
        }
        if (!why && chosen < 0) why = "no texcoord in the screen's uv";
        for (size_t k = 0; !why && k < strip.size(); ++k) {
            const float* t = reinterpret_cast<const float*>(v + offset + (base + strip[k]) * stride + chosen);
            uv.insert(uv.end(), t, t + 2);
        }
        vb->Unlock();
    }
    if (decl) decl->Release();
    if (vb) vb->Release();
    if (ib) ib->Release();
    return why;
}
void BuildQuad(IDirect3DDevice9* d, INT base, UINT start, UINT prims) {
    g_quadTried = true;
    std::vector<uint32_t> strip;
    std::vector<float> uv;
    D3DFORMAT format = D3DFMT_INDEX16;
    if (const char* why = ReadScreen(d, base, start, prims, strip, uv, format)) {
        Log("cab screen: the screen mesh not read (%s); it is drawn as it is", why);
        return;
    }
    g_quadIndices = screenoutline::OutlineFan(strip, uv);
    if (g_quadIndices.empty()) {
        Log("cab screen: the screen mesh has no outline; it is drawn as it is");
        return;
    }
    g_quadFormat = format == D3DFMT_INDEX32 ? D3DFMT_INDEX32 : D3DFMT_INDEX16;
    g_quadKnown = true;
    bool made = MakeQuadBuffer(d);
    Log("cab screen: the screen mesh is replaced by its outline: %zu corners, %zu triangles%s", g_quadIndices.size() / 3 + 2, g_quadIndices.size() / 3,
        made ? "" : "; no index buffer (drawn as it is)");
}
// The screen: its outline once it is known, else the mesh as the game draws it.
HRESULT DrawScreen(IDirect3DDevice9* d, DrawIndexedFn orig, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT verts, UINT start, UINT prims) {
    if (!g_quad && g_quadKnown) MakeQuadBuffer(d);  // (after a Reset)
    if (!g_quad) return orig(d, type, base, minIndex, verts, start, prims);
    IDirect3DIndexBuffer9* ib = nullptr;
    d->GetIndices(&ib);
    d->SetIndices(g_quad);
    HRESULT hr = orig(d, D3DPT_TRIANGLELIST, base, minIndex, verts, 0, static_cast<UINT>(g_quadIndices.size() / 3));
    d->SetIndices(ib);
    if (ib) ib->Release();
    return hr;
}

bool GameInFront() {
    DWORD pid = 0;
    HWND front = GetForegroundWindow();
    return front && GetWindowThreadProcessId(front, &pid) && pid == GetCurrentProcessId();
}

}  // namespace

void Configure(const char* ini) {
    g_on = GetPrivateProfileIntA("cabscreen", "enabled", 1, ini) != 0;
    g_scale = GetPrivateProfileIntA("cabscreen", "scale", 2, ini);
    g_test = GetPrivateProfileIntA("cabscreen", "test", 0, ini);
    if (g_scale < 1 || g_scale > 4) g_scale = 2;
    g_prims = GetPrivateProfileIntA("cabscreen", "draw_prims", static_cast<int>(g_prims), ini);
    g_verts = GetPrivateProfileIntA("cabscreen", "draw_verts", static_cast<int>(g_verts), ini);
    char uv[96] = "";
    GetPrivateProfileStringA("cabscreen", "uv", "", uv, sizeof uv, ini);
    float u0, v0, u1, v1;
    if (sscanf_s(uv, "%f,%f,%f,%f", &u0, &v0, &u1, &v1) == 4 && u0 < u1 && v0 < v1) g_uv[0] = u0, g_uv[1] = v0, g_uv[2] = u1, g_uv[3] = v1;
    char hide[256] = "";
    GetPrivateProfileStringA("cabscreen", "hide", "198:8,208:8,218:20,2472:38", hide, sizeof hide, ini);
    g_hides = 0;
    for (const char* p = hide; *p && g_hides < kMaxHides;) {
        unsigned s = 0, b = 0;
        if (sscanf_s(p, "%u:%u", &s, &b) == 2) g_hide[g_hides++] = Hide{s, b};
        const char* comma = strchr(p, ',');
        if (!comma) break;
        p = comma + 1;
    }
    if (g_on) Log("cab screen: on, for a draw of %u triangles over %u vertices, uv %.4f,%.4f to %.4f,%.4f; %d parts hidden", g_prims, g_verts, g_uv[0], g_uv[1],
                  g_uv[2], g_uv[3], g_hides);
}

bool Enabled() { return g_on; }

HRESULT DrawIndexed(DrawIndexedFn orig, IDirect3DDevice9* d, D3DPRIMITIVETYPE type, INT base, UINT minIndex, UINT verts, UINT start, UINT prims) {
    if (type != D3DPT_TRIANGLESTRIP) return orig(d, type, base, minIndex, verts, start, prims);
    // The original display's moving parts (bars and lamps over the picture) are not drawn: the draws
    // of the cab model at their offsets from the screen's draw, in the same index buffer.
    if (g_screenIndices && g_tex && start > g_screenStart) {
        for (int i = 0; i < g_hides; ++i) {
            if (start - g_screenStart != g_hide[i].start || prims != g_hide[i].prims) continue;
            IDirect3DIndexBuffer9* ib = nullptr;
            bool same = SUCCEEDED(d->GetIndices(&ib)) && ib == g_screenIndices;
            if (ib) ib->Release();
            if (same) return D3D_OK;
        }
    }
    if (prims == 2 && verts == 4 && g_tex && NumeralBound(d, start)) return D3D_OK;  // the unit number's digits
    if (prims != g_prims || verts != g_verts) return orig(d, type, base, minIndex, verts, start, prims);
    // The screen: first known by the cab atlas (1024 x 1024 DXT5) on a stage; after that also by its
    // place in the model's index buffer, whatever texture a pass binds. Every compressed texture of
    // the draw (all 16 samplers) is the mod's texture then, so no pass shows the original picture.
    IDirect3DIndexBuffer9* ib = nullptr;
    if (SUCCEEDED(d->GetIndices(&ib)) && ib) ib->Release();  // (only compared, not used)
    bool known = g_tex && ib == g_screenIndices && start == g_screenStart && base == g_screenBase;
    // The same mesh in a pass that draws the cab from another vertex stream (the depth and normal
    // pass: another base vertex, the same index buffer). It draws the surface too: the original
    // display's frames have normals of their own and would show their outline in the lighting.
    bool screen = g_tex && ib == g_screenIndices && start == g_screenStart;
    IDirect3DBaseTexture9* old[16] = {};
    DWORD stages[16] = {};
    int n = 0;
    bool atlas = false;
    char seen[400] = "";
    int seenLen = 0;
    for (DWORD s = 0; s < 16; ++s) {
        IDirect3DBaseTexture9* t = nullptr;
        if (FAILED(d->GetTexture(s, &t)) || !t) continue;
        D3DSURFACE_DESC desc{};
        bool flat = t->GetType() == D3DRTYPE_TEXTURE && SUCCEEDED(static_cast<IDirect3DTexture9*>(t)->GetLevelDesc(0, &desc));
        if (seenLen < 360) seenLen += sprintf_s(seen + seenLen, sizeof seen - seenLen, " s%lu:%ux%u/%d", s, desc.Width, desc.Height, static_cast<int>(desc.Format));
        atlas |= flat && desc.Width == 1024 && desc.Height == 1024 && desc.Format == D3DFMT_DXT5;
        if (flat && Compressed(desc.Format)) old[n] = t, stages[n++] = s;
        else t->Release();
    }
    if (!n || !(atlas || known) || !Ready(d)) {
        for (int i = 0; i < n; ++i) old[i]->Release();
        HRESULT hr = screen ? DrawScreen(d, orig, type, base, minIndex, verts, start, prims) : orig(d, type, base, minIndex, verts, start, prims);
        return hr;
    }
    static int passLogs = 0;
    if (!atlas && passLogs < 6) ++passLogs, Log("cab screen: a pass of the screen without the atlas; textures%s", seen);
    cabpages::Shown();
    g_screenIndices = ib, g_screenStart = start, g_screenBase = base;
    if (!g_quadTried) BuildQuad(d, base, start, prims);
    Upload(d);
    if (g_pickWanted) DoPick(d, orig, type, base, minIndex, verts, start, prims);
    for (int i = 0; i < n; ++i) d->SetTexture(stages[i], g_tex);
    HRESULT hr = DrawScreen(d, orig, type, base, minIndex, verts, start, prims);
    for (int i = 0; i < n; ++i) d->SetTexture(stages[i], old[i]), old[i]->Release();
    return hr;
}

void OnPresent(IDirect3DDevice9* d) {
    if (!g_on || !g_tex) return;  // (no texture: the display has not been drawn)
    ++g_frame;
    UnitNumberFrame();
    if (!g_backWidth) {
        IDirect3DSurface9* back = nullptr;
        if (SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back) {
            D3DSURFACE_DESC desc{};
            back->GetDesc(&desc);
            g_backWidth = desc.Width, g_backHeight = desc.Height;
            back->Release();
        }
    }
    if (!g_window) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        if (SUCCEEDED(d->GetCreationParameters(&cp))) g_window = cp.hFocusWindow;
    }
    if (g_pick.pending) {
        g_pick.pending = false;
        DWORD samples = 0;
        HRESULT q = S_FALSE;
        for (int spin = 0; spin < 1000000 && (q = g_pick.query->GetData(&samples, sizeof samples, D3DGETDATA_FLUSH)) == S_FALSE; ++spin) {}
        float u[kCandidates] = {}, v[kCandidates] = {}, x = 0, y = 0;
        int hit = -1;
        D3DLOCKED_RECT lr{};
        if (q == S_OK && samples && SUCCEEDED(d->GetRenderTargetData(g_pick.rt, g_pick.sys)) && SUCCEEDED(g_pick.sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            for (int c = 0; c < kCandidates; ++c) {
                if (!Decode(g_pick.format, static_cast<const uint8_t*>(lr.pBits) + c * BytesPerPixel(g_pick.format), u[c], v[c])) continue;
                float cx = (u[c] - g_uv[0]) / (g_uv[2] - g_uv[0]), cy = (v[c] - g_uv[1]) / (g_uv[3] - g_uv[1]);
                if (hit < 0 && cx >= -0.01f && cx <= 1.01f && cy >= -0.01f && cy <= 1.01f) hit = c, x = cx, y = cy;
            }
            g_pick.sys->UnlockRect();
        }
        bool on = hit >= 0;
        if (g_logs < 40)
            ++g_logs, Log("cab screen: pick at %ld,%ld: %lu samples; uv %.4f %.4f | %.4f %.4f | %.4f %.4f; %s%s, page %.3f %.3f", g_pickAt.x, g_pickAt.y, samples,
                          u[0], v[0], u[1], v[1], u[2], v[2], on ? "from " : "", on ? kCandidateName[hit] : "none in the screen's uv", x, y);
        if (on) cabpages::Click(x < 0 ? 0 : x > 1 ? 1 : x, y < 0 ? 0 : y > 1 ? 1 : y);
    }
    bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (down && !g_down && g_window && GameInFront()) {
        POINT p{};
        RECT client{};
        if (GetCursorPos(&p) && ScreenToClient(g_window, &p) && GetClientRect(g_window, &client)) {
            g_pickAt = p, g_client = SIZE{client.right, client.bottom};
            g_pickWanted = true, g_pickAge = 0;
        }
    } else if (g_pickWanted && ++g_pickAge > 3) {
        g_pickWanted = false;  // the screen was not drawn in the main view
    }
    g_down = down;
}

void OnReset() {
    if (g_tex) g_tex->Release(), g_tex = nullptr;
    if (g_quad) g_quad->Release(), g_quad = nullptr;  // (its indices are kept: made again at the next draw)
    ReleasePick();
    g_backWidth = g_backHeight = 0;
    g_pickWanted = false;
    g_fresh = true;
}

}  // namespace tscfix::cabscreen
