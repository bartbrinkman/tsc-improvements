#include "trainconsist.h"

#include <MinHook.h>

#include <cstdint>
#include <cstring>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <vector>

#include "cabpages.h"
#include "controllookup.h"
#include "engine_sites.h"
#include "log.h"

// What the engine's script bindings do (game version v79.0a), and what is used here:
//   - A binding gets (result, holder, arguments). *holder is an interface of the calling vehicle;
//     its interface query (vtable +0x28) with the rail vehicle interface id gives the vehicle. The
//     script that calls is controllookup's current pair (set by the script call hook).
//   - GetIsPlayer: vehicle +0xc0 is its consist; consist +0x68 fills a smart pointer to the driver;
//     driver +0x40 says whether the player drives. A smart pointer is released through +0x8.
//   - SendConsistMessage walks the train: vehicle +0x210 and +0x218 fill a smart pointer to the
//     coupled vehicle at one end or the other, chosen by vehicle +0x60 (the vehicle is reversed);
//     when the next vehicle's +0x60 differs, the direction of the walk turns.
//   - SetText: the text to show comes from the script's arguments; the Lua stack of the call
//     (controllookup's current pair) holds it as the first string argument (after the call's name
//     when the engine's own Call path runs).
namespace tscfix::trainconsist {
namespace {

using BindingFn = uint64_t (*)(int64_t* result, int64_t* holder, int64_t* args);
BindingFn g_getIsPlayer = nullptr, g_getRvNumber = nullptr, g_setText = nullptr;
const void* g_vehicleIid = nullptr;
const void* g_engineIid = nullptr;  // (a vehicle with it is an engine: a car with traction)
using ReleaseStringFn = void (*)(void** handle);
ReleaseStringFn g_releaseString = nullptr;

constexpr int kMax = 32;
SRWLOCK g_lock = SRWLOCK_INIT;
// A vehicle can run several scripts (the NS SLT's cab car: one asks GetIsPlayer, another sets the
// number display). Each script is learnt from a vehicle binding it calls.
std::unordered_map<void*, void*> g_vehicleOfScript;            // (under g_lock)
std::unordered_map<void*, std::vector<std::string>> g_texts;   // script -> the texts it set (distinct, up to 6)

ULONGLONG g_lastWalk = 0;
std::string g_logged;

template <typename Fn>
Fn Slot(void* object, size_t offset) {
    return reinterpret_cast<Fn>((*static_cast<void***>(object))[offset / 8]);
}
void Release(void* object) {
    if (object) Slot<void (*)(void*)>(object, 0x8)(object);
}
void* Query(void* o, const void* iid) { return Slot<void* (*)(void*, const void*)>(o, 0x28)(o, iid); }
bool Flipped(void* vehicle) { return Slot<bool (*)(void*)>(vehicle, 0x60)(vehicle); }
// The coupled vehicle in direction 0 or 1 (a held reference, or nullptr).
void* Next(void* vehicle, int direction) {
    size_t slot = (direction == 0) != Flipped(vehicle) ? 0x210 : 0x218;
    void* next = nullptr;
    void** out = Slot<void** (*)(void*, void**)>(vehicle, slot)(vehicle, &next);
    return out ? *out : nullptr;
}
// The texts the vehicle's scripts set (under g_lock, shared).
std::vector<std::string> TextsOf(void* vehicle) {
    std::vector<std::string> all;
    for (const auto& kv : g_vehicleOfScript) {
        if (kv.second != vehicle) continue;
        auto t = g_texts.find(kv.first);
        if (t != g_texts.end()) all.insert(all.end(), t->second.begin(), t->second.end());
    }
    return all;
}
// The vehicle's running number (vehicle +0x2a0: a wide string handle; length at +0x10, UTF-16 text at
// +0x14; released with the engine's string release), as the scripts' GetRVNumber gives it.
std::string RunningNumber(void* vehicle) {
    std::string out;
    if (!g_releaseString) return out;
    void* handle = nullptr;
    void** h = Slot<void** (*)(void*, void**)>(vehicle, 0x2a0)(vehicle, &handle);
    if (!h || !*h) return out;
    auto* s = static_cast<const uint8_t*>(*h);
    uint32_t n = *reinterpret_cast<const uint32_t*>(s + 0x10);
    for (uint32_t i = 0; i < n && i < 40; ++i) out += static_cast<char>(reinterpret_cast<const wchar_t*>(s + 0x14)[i]);
    g_releaseString(h);
    return out;
}
// The calling script (controllookup's current pair) belongs to the vehicle of a binding's holder.
void* NoteCaller(int64_t* holder) {
    void* object = holder ? reinterpret_cast<void*>(*holder) : nullptr;  // (an interface of the calling vehicle)
    void* vehicle = object ? Query(object, g_vehicleIid) : nullptr;
    void* caller = controllookup::Get().script;
    if (!vehicle || !caller) return vehicle;
    AcquireSRWLockShared(&g_lock);
    auto it = g_vehicleOfScript.find(caller);
    bool same = it != g_vehicleOfScript.end() && it->second == vehicle;
    ReleaseSRWLockShared(&g_lock);
    if (!same) {
        AcquireSRWLockExclusive(&g_lock);
        g_vehicleOfScript[caller] = vehicle;
        ReleaseSRWLockExclusive(&g_lock);
    }
    return vehicle;
}

void Walk(void* start) {
    void* all[kMax];  // the vehicles from end 0 to end 1; all but the start are held references
    int n = 0;
    // (towards end 0, then towards end 1; the direction turns where a vehicle stands the other way)
    for (int pass = 0; pass < 2; ++pass) {
        void* at = start;
        int direction = pass;
        void* list[kMax];
        int m = 0;
        while (m < kMax / 2) {
            void* next = Next(at, direction);
            if (!next) break;
            if (Flipped(next) != Flipped(at)) direction = 1 - direction;
            list[m++] = next;
            at = next;
        }
        if (pass == 0) {
            for (int i = m - 1; i >= 0; --i) all[n++] = list[i];
            all[n++] = start;
        } else {
            for (int i = 0; i < m; ++i) all[n++] = list[i];
        }
    }
    char joined[kMax][cabpages::kTrainText];  // per vehicle its texts, joined with '|'
    bool flipped[kMax], motor[kMax];
    std::string texts;
    AcquireSRWLockShared(&g_lock);
    for (int i = 0; i < n; ++i) {
        std::string t = RunningNumber(all[i]);  // first its running number, then what its scripts set
        for (const std::string& x : TextsOf(all[i])) t += "|" + x;
        strncpy_s(joined[i], t.c_str(), _TRUNCATE);
        flipped[i] = Flipped(all[i]);
        motor[i] = g_engineIid && Query(all[i], g_engineIid);
        texts += " [" + t + "]" + (flipped[i] ? "r" : "") + (motor[i] ? "m" : "");
    }
    ReleaseSRWLockShared(&g_lock);
    for (int i = 0; i < n; ++i)
        if (all[i] != start) Release(all[i]);
    cabpages::SetTrain(joined, flipped, motor, n);
    if (texts != g_logged) {  // (the list in the log when it changes)
        g_logged = texts;
        Log("train consist: %d vehicles, texts their scripts set:%s", n, texts.c_str());
    }
}

// The player's train, seen from a script's vehicle (SEH: a broken object must not end the game).
void Look(int64_t* holder) {
    __try {
        void* vehicle = NoteCaller(holder);
        if (!vehicle) return;
        void* consist = Slot<void* (*)(void*)>(vehicle, 0xc0)(vehicle);
        if (!consist) return;
        void* driver = nullptr;
        void** d = Slot<void** (*)(void*, void**)>(consist, 0x68)(consist, &driver);
        void* drv = d ? *d : nullptr;
        bool player = drv && Slot<bool (*)(void*)>(drv, 0x40)(drv);
        Release(drv);
        if (!player) return;
        ULONGLONG now = GetTickCount64();
        if (now - g_lastWalk < 1000) return;
        g_lastWalk = now;
        Walk(vehicle);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static bool logged = false;
        if (!logged) logged = true, Log("train consist: the walk failed (exception %08lx); the list is not updated", GetExceptionCode());
    }
}

uint64_t GetIsPlayer(int64_t* result, int64_t* holder, int64_t* args) {
    Look(holder);  // (before the binding: it releases its arguments)
    return g_getIsPlayer(result, holder, args);
}
// (only to learn which vehicle a script belongs to: the number display's script asks for its number)
uint64_t GetRvNumber(int64_t* result, int64_t* holder, int64_t* args) {
    __try {
        NoteCaller(holder);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return g_getRvNumber(result, holder, args);
}

// The text a script sets: the first string argument that is not the call's own name ("child:f").
bool TextArgument(char* out, size_t size) {
    out[0] = 0;
    controllookup::Current now = controllookup::Get();
    controllookup::ToStringFn toString = controllookup::ToString();
    if (!now.L || !now.script || !toString) return false;
    __try {
        auto* L = static_cast<uint8_t*>(now.L);
        uint8_t* base = *reinterpret_cast<uint8_t**>(L + 0x18);
        uint8_t* top = *reinterpret_cast<uint8_t**>(L + 0x10);
        for (int i = 1; base && base + 16 * (i - 1) < top && i <= 4; ++i) {
            if (*reinterpret_cast<int*>(base + 16 * (i - 1)) != 4) continue;  // (Lua 5.0: 4 is a string)
            const char* s = static_cast<const char*>(toString(now.L, i));
            if (!s || strchr(s, ':')) continue;
            strncpy_s(out, size, s, _TRUNCATE);
            return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return false;
}
uint64_t SetText(int64_t* result, int64_t* holder, int64_t* args) {
    char text[32];
    void* script = controllookup::Get().script;
    if (script && TextArgument(text, sizeof text)) {
        AcquireSRWLockExclusive(&g_lock);
        std::vector<std::string>& list = g_texts[script];
        bool known = false;
        for (const std::string& x : list) known |= x == text;
        if (!known && list.size() < 6) list.push_back(text);
        ReleaseSRWLockExclusive(&g_lock);
    }
    return g_setText(result, holder, args);
}

}  // namespace

bool Install(HMODULE engine) {
    const uintptr_t* at = engine::Resolved(engine);
    auto base = reinterpret_cast<uintptr_t>(engine);
    if (!at[engine::ScriptGetIsPlayer] || !at[engine::RailVehicleIid] || !at[engine::ScriptSetText]) {
        Log("train consist: not installed (engine sites missing)");
        return false;
    }
    g_vehicleIid = reinterpret_cast<const void*>(base + at[engine::RailVehicleIid]);
    if (at[engine::RailEngineIid]) g_engineIid = reinterpret_cast<const void*>(base + at[engine::RailEngineIid]);
    if (at[engine::WideStringRelease]) g_releaseString = reinterpret_cast<ReleaseStringFn>(base + at[engine::WideStringRelease]);
    void* isPlayer = reinterpret_cast<void*>(base + at[engine::ScriptGetIsPlayer]);
    void* setText = reinterpret_cast<void*>(base + at[engine::ScriptSetText]);
    void* rvNumber = at[engine::ScriptGetRVNumber] ? reinterpret_cast<void*>(base + at[engine::ScriptGetRVNumber]) : nullptr;
    if (MH_CreateHook(isPlayer, reinterpret_cast<void*>(&GetIsPlayer), reinterpret_cast<void**>(&g_getIsPlayer)) != MH_OK ||
        MH_CreateHook(setText, reinterpret_cast<void*>(&SetText), reinterpret_cast<void**>(&g_setText)) != MH_OK ||
        (rvNumber && MH_CreateHook(rvNumber, reinterpret_cast<void*>(&GetRvNumber), reinterpret_cast<void**>(&g_getRvNumber)) != MH_OK) ||
        MH_EnableHook(isPlayer) != MH_OK || MH_EnableHook(setText) != MH_OK || (rvNumber && MH_EnableHook(rvNumber) != MH_OK)) {
        Log("train consist: not installed (hook failed)");
        return false;
    }
    Log("train consist: installed");
    return true;
}

}  // namespace tscfix::trainconsist
