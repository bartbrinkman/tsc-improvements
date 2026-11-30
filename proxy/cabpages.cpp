#include "cabpages.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "log.h"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

namespace tscfix::cabpages {
namespace {

constexpr int kW = 544, kH = 397;  // logical page
constexpr int kStatusH = 22, kStatusY = kH - kStatusH;

// --- the game's RailDriver table -------------------------------------------------------------

struct RailDriver {
    using ListFn = const char*(__cdecl*)();
    using GetFn = float(__cdecl*)(int, int);
    using SetFn = void(__cdecl*)(int, float);
    ListFn list = nullptr, loco = nullptr;
    GetFn get = nullptr;
    SetFn set = nullptr;
    std::string raw;
    std::vector<std::string> names;
    std::unordered_map<std::string, int> index;

    bool Load() {
        char path[MAX_PATH];
        GetModuleFileNameA(nullptr, path, MAX_PATH);
        if (char* slash = strrchr(path, '\\')) strcpy_s(slash + 1, MAX_PATH - (slash + 1 - path), "plugins\\RailDriver64.dll");
        HMODULE m = LoadLibraryA(path);
        if (!m) return false;
        list = reinterpret_cast<ListFn>(GetProcAddress(m, "GetControllerList"));
        loco = reinterpret_cast<ListFn>(GetProcAddress(m, "GetLocoName"));
        get = reinterpret_cast<GetFn>(GetProcAddress(m, "GetControllerValue"));
        set = reinterpret_cast<SetFn>(GetProcAddress(m, "SetControllerValue"));
        // The game fills the table only while a client is connected (as the RailDriver tools do).
        // Hardware lever values reach the train only with their "changed" bit, which nothing sets here.
        auto connect = reinterpret_cast<void(__cdecl*)(bool)>(GetProcAddress(m, "SetRailDriverConnected"));
        if (connect) connect(true);
        return list && loco && get && set;
    }
    // The list changes when the player changes train.
    bool Refresh() {
        const char* now = list();
        if (!now) now = "";
        if (raw == now) return false;
        raw = now;
        names.clear();
        index.clear();
        for (size_t a = 0; a <= raw.size();) {
            size_t b = raw.find("::", a);
            if (b == std::string::npos) b = raw.size();
            names.push_back(raw.substr(a, b - a));
            if (!names.back().empty()) index.emplace(names.back(), static_cast<int>(names.size()) - 1);
            a = b + 2;
        }
        return true;
    }
    int Find(const char* name) const {
        auto it = index.find(name);
        return it == index.end() ? -1 : it->second;
    }
    // The first control of the list that the train has.
    int Find(std::initializer_list<const char*> candidates) const {
        for (const char* c : candidates)
            if (int i = Find(c); i >= 0) return i;
        return -1;
    }
    float Value(int i, int kind = 0) const { return i >= 0 ? get(i, kind) : 0.0f; }
};
RailDriver g_rd;
bool g_rdOk = false;

// Controls the pages show or set (the first name that the train has is used).
struct Controls {
    int speedKph, speedMph, throttleBrake, reverser, trainBrake, doorsLeft, doorsRight, panto, emergency, handBrake, holdingBrake,
        brakePipe, brakeCylinder, mainReservoir, compressor, ammeter, brakeAmount, wheelslip, atbCrit, deadman, tractionBlocked,
        prefix, headlights, beam, cabLight, meterLight, wagonLight, wipers, destination, sander;
    void Find(const RailDriver& rd) {
        speedKph = rd.Find({"SpeedometerKPH"});
        speedMph = rd.Find({"SpeedometerMPH"});
        throttleBrake = rd.Find({"ThrottleAndBrake"});
        reverser = rd.Find({"Reverser"});
        trainBrake = rd.Find({"TrainBrakeControl", "VirtualBrake"});
        doorsLeft = rd.Find({"DoorsOpenCloseLeft", "DoorsLeft"});
        doorsRight = rd.Find({"DoorsOpenCloseRight", "DoorsRight"});
        panto = rd.Find({"PantographControl", "VirtualPantographControl"});
        emergency = rd.Find({"EmergencyBrake"});
        handBrake = rd.Find({"HandBrake"});
        holdingBrake = rd.Find({"HoldingBrake"});
        brakePipe = rd.Find({"AirBrakePipePressureBAR", "BrakePipePressureBAR", "TrainBrakePipePressureBAR"});
        brakeCylinder = rd.Find({"TrainBrakeCylinderPressureBAR", "BrakeCylinderPressureBAR"});
        mainReservoir = rd.Find({"MainReservoirPressureBAR", "MainReservoirPressure"});
        compressor = rd.Find({"AirBrakeCompressor"});
        ammeter = rd.Find({"Ammeter"});
        brakeAmount = rd.Find({"BrakeAmount", "DynamicBrake"});
        wheelslip = rd.Find({"Wheelslip"});
        atbCrit = rd.Find({"ATBRemCritLight"});
        deadman = rd.Find({"DeadMansAlarm"});
        tractionBlocked = rd.Find({"TractionBlocked"});
        prefix = rd.Find({"TreinStelPrefix"});
        headlights = rd.Find({"HeadlightSelector", "Headlights"});
        beam = rd.Find({"BeamSelector"});
        cabLight = rd.Find({"CabLightSwitch", "CabLight"});
        meterLight = rd.Find({"MeterLightSwitch"});
        wagonLight = rd.Find({"WagonLightSwitch"});
        wipers = rd.Find({"Wipers", "VirtualWipers"});
        destination = rd.Find({"DestinationSelector"});
        sander = rd.Find({"Sander"});
    }
};
Controls g_c{};

float Speed() {
    if (g_c.speedKph >= 0) return std::fabs(g_rd.Value(g_c.speedKph));
    if (g_c.speedMph >= 0) return std::fabs(g_rd.Value(g_c.speedMph)) * 1.609344f;
    return 0.0f;
}
bool On(int i) { return i >= 0 && g_rd.Value(i) > (g_rd.Value(i, 1) + g_rd.Value(i, 2)) * 0.5f; }
void Toggle(int i) {
    if (i < 0) return;
    float lo = g_rd.Value(i, 1), hi = g_rd.Value(i, 2);
    g_rd.set(i, On(i) ? lo : hi);
}
// One notch up or down, round at the ends.
void Step(int i, int by) {
    if (i < 0) return;
    float lo = g_rd.Value(i, 1), hi = g_rd.Value(i, 2), v = std::round(g_rd.Value(i)) + by;
    if (v > hi + 0.01f) v = lo;
    if (v < lo - 0.01f) v = hi;
    g_rd.set(i, v);
}
void Clock(char* out, size_t size) {
    sprintf_s(out, size, "%02d:%02d:%02d", static_cast<int>(g_rd.Value(406)), static_cast<int>(g_rd.Value(407)), static_cast<int>(g_rd.Value(408)));
}

// The player's train: its units, each with its cars, the driven unit first. The consist
// (trainconsist, SetTrain) gives per vehicle the texts its scripts set on its displays. The train's
// setup file (Lua, in the game folder's tscfix-cabscreen) turns them into the unit number the
// vehicle's model shows (number(texts)), and says per unit number what the unit is: its name and
// its cars (unit(number)). A unit runs from a car with a number to the next one (cab car to cab
// car). Without the consist: the driven unit alone.
struct TrainCar {
    std::string name;
    bool motor;
};
struct Bogie {
    float at;  // its place along the unit, in cars from its first car's outer end (a joint: a whole number)
    bool motor;
};
struct TrainUnit {
    int number;
    std::string type;
    int first, count;  // its cars in g_cars
    std::vector<Bogie> bogies;
    std::vector<float> installations;  // its traction installations: their places, as Bogie::at
};
std::vector<TrainCar> g_cars;
std::vector<TrainUnit> g_units;
volatile LONG g_unitNumber = 0;  // the driven unit, from the cab model's number digits (cabscreen)
constexpr int kMaxVehicles = 32;
char g_trainTexts[kMaxVehicles][kTrainText];  // (under g_trainLock)
bool g_trainFlipped[kMaxVehicles];
bool g_trainMotor[kMaxVehicles];  // the vehicle is an engine (the engine's data: it has traction)
int g_trainCount = 0;
SRWLOCK g_trainLock = SRWLOCK_INIT;

// --- the setup file (Lua) ---
lua_State* g_lua = nullptr;
std::string g_setupFor;  // the loco name the setup was loaded for
// Loads the setup file whose `match` is part of the loco name (once per loco name).
void LoadSetup(const char* loco) {
    if (g_setupFor == loco) return;
    g_setupFor = loco;
    if (g_lua) lua_close(g_lua), g_lua = nullptr;
    char dir[MAX_PATH];
    GetModuleFileNameA(nullptr, dir, MAX_PATH);
    if (char* slash = strrchr(dir, '\\')) *slash = 0;
    strcat_s(dir, "\\tscfix-cabscreen\\");
    std::string pattern = std::string(dir) + "*.lua";
    WIN32_FIND_DATAA f;
    HANDLE h = FindFirstFileA(pattern.c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        lua_State* L = luaL_newstate();
        luaL_requiref(L, "_G", luaopen_base, 1), luaL_requiref(L, "string", luaopen_string, 1);
        luaL_requiref(L, "table", luaopen_table, 1), luaL_requiref(L, "math", luaopen_math, 1);
        lua_settop(L, 0);
        std::string path = std::string(dir) + f.cFileName;
        if (luaL_dofile(L, path.c_str()) != LUA_OK) {
            Log("cab screen: setup %s: %s", f.cFileName, lua_tostring(L, -1));
            lua_close(L);
            continue;
        }
        lua_getglobal(L, "match");
        const char* match = lua_tostring(L, -1);
        bool mine = match && *match && strstr(loco, match);
        lua_settop(L, 0);
        if (mine) {
            g_lua = L;
            Log("cab screen: setup %s for %s", f.cFileName, loco);
            break;
        }
        lua_close(L);
    } while (FindNextFileA(h, &f));
    FindClose(h);
    if (!g_lua) Log("cab screen: no setup file for %s", loco);
}
// The unit of a number, from the setup's unit(number): its name and cars.
bool SetupUnit(int number, std::string& type, std::vector<TrainCar>& cars) {
    if (!g_lua) return false;
    lua_getglobal(g_lua, "unit");
    lua_pushstring(g_lua, std::to_string(number).c_str());
    if (lua_pcall(g_lua, 1, 1, 0) != LUA_OK || !lua_istable(g_lua, -1)) {
        lua_settop(g_lua, 0);
        return false;
    }
    lua_getfield(g_lua, -1, "name");
    type = lua_isstring(g_lua, -1) ? lua_tostring(g_lua, -1) : "";
    lua_pop(g_lua, 1);
    lua_getfield(g_lua, -1, "cars");
    cars.clear();
    for (lua_Integer i = 1; lua_istable(g_lua, -1) && lua_rawgeti(g_lua, -1, i) == LUA_TTABLE; ++i) {
        lua_getfield(g_lua, -1, "name");
        lua_getfield(g_lua, -2, "motor");
        cars.push_back(TrainCar{lua_isstring(g_lua, -2) ? lua_tostring(g_lua, -2) : "?", lua_toboolean(g_lua, -1) != 0});
        lua_pop(g_lua, 3);
    }
    lua_settop(g_lua, 0);
    return !cars.empty();
}

void PushTexts(const char* joined);
// What a car is, from the setup's car(texts): its name and whether it has traction.
bool SetupCar(const char* joined, TrainCar& car) {
    if (!g_lua || !*joined) return false;
    lua_getglobal(g_lua, "car");
    if (!lua_isfunction(g_lua, -1)) {
        lua_settop(g_lua, 0);
        return false;
    }
    PushTexts(joined);
    bool ok = lua_pcall(g_lua, 1, 1, 0) == LUA_OK && lua_istable(g_lua, -1);
    if (ok) {
        lua_getfield(g_lua, -1, "name");
        lua_getfield(g_lua, -2, "motor");
        car = TrainCar{lua_isstring(g_lua, -2) ? lua_tostring(g_lua, -2) : "?", lua_toboolean(g_lua, -1) != 0};
    }
    lua_settop(g_lua, 0);
    return ok;
}
// The unit number a vehicle's model shows, from the setup's number(texts) (0: none).
int SetupNumber(const char* joined) {
    if (!g_lua || !*joined) return 0;
    lua_getglobal(g_lua, "number");
    PushTexts(joined);
    int number = 0;
    if (lua_pcall(g_lua, 1, 1, 0) == LUA_OK && lua_isstring(g_lua, -1)) number = atoi(lua_tostring(g_lua, -1));
    lua_settop(g_lua, 0);
    return number;
}
// The texts as a Lua list (split at '|').
void PushTexts(const char* joined) {
    lua_newtable(g_lua);
    lua_Integer k = 0;
    for (const char* p = joined;;) {
        const char* e = strchr(p, '|');
        lua_pushlstring(g_lua, p, e ? static_cast<size_t>(e - p) : strlen(p));
        lua_rawseti(g_lua, -2, ++k);
        if (!e) break;
        p = e + 1;
    }
}
int Prefix() { return g_c.prefix >= 0 ? static_cast<int>(g_rd.Value(g_c.prefix)) : 0; }
int DrivenNumber() { return g_unitNumber ? static_cast<int>(g_unitNumber) : Prefix() * 100; }
// The unit's bogies from the setup's bogies(cars) (each car's name and traction as the engine has it).
// Without it: one bogie under the middle of each car, with the car's traction.
std::vector<Bogie> SetupBogies(const std::vector<TrainCar>& cars) {
    std::vector<Bogie> out;
    if (g_lua) {
        lua_getglobal(g_lua, "bogies");
        if (lua_isfunction(g_lua, -1)) {
            lua_createtable(g_lua, static_cast<int>(cars.size()), 0);
            for (size_t i = 0; i < cars.size(); ++i) {
                lua_createtable(g_lua, 0, 2);
                lua_pushstring(g_lua, cars[i].name.c_str()), lua_setfield(g_lua, -2, "name");
                lua_pushboolean(g_lua, cars[i].motor), lua_setfield(g_lua, -2, "motor");
                lua_rawseti(g_lua, -2, static_cast<lua_Integer>(i + 1));
            }
            if (lua_pcall(g_lua, 1, 1, 0) == LUA_OK && lua_istable(g_lua, -1)) {
                for (lua_Integer i = 1; lua_rawgeti(g_lua, -1, i) == LUA_TTABLE; ++i) {
                    lua_getfield(g_lua, -1, "at");
                    lua_getfield(g_lua, -2, "motor");
                    out.push_back(Bogie{static_cast<float>(lua_tonumber(g_lua, -2)), lua_toboolean(g_lua, -1) != 0});
                    lua_pop(g_lua, 3);
                }
            } else if (!lua_isnil(g_lua, -1)) {
                Log("cab screen: setup bogies: %s", lua_tostring(g_lua, -1));
            }
        }
        lua_settop(g_lua, 0);
    }
    if (out.empty())
        for (size_t i = 0; i < cars.size(); ++i) out.push_back(Bogie{i + 0.5f, cars[i].motor});
    return out;
}
// The unit's traction installations from the setup's installations(bogies): their places. Without
// it: one per motor bogie. At most two per unit (one in each half), as the SLT screen shows.
std::vector<float> SetupInstallations(const std::vector<Bogie>& bogies) {
    std::vector<float> out;
    if (g_lua) {
        lua_getglobal(g_lua, "installations");
        if (lua_isfunction(g_lua, -1)) {
            lua_createtable(g_lua, static_cast<int>(bogies.size()), 0);
            for (size_t i = 0; i < bogies.size(); ++i) {
                lua_createtable(g_lua, 0, 2);
                lua_pushnumber(g_lua, bogies[i].at), lua_setfield(g_lua, -2, "at");
                lua_pushboolean(g_lua, bogies[i].motor), lua_setfield(g_lua, -2, "motor");
                lua_rawseti(g_lua, -2, static_cast<lua_Integer>(i + 1));
            }
            if (lua_pcall(g_lua, 1, 1, 0) == LUA_OK && lua_istable(g_lua, -1)) {
                for (lua_Integer i = 1; lua_rawgeti(g_lua, -1, i) == LUA_TNUMBER; ++i) {
                    out.push_back(static_cast<float>(lua_tonumber(g_lua, -1)));
                    lua_pop(g_lua, 1);
                }
            } else if (!lua_isnil(g_lua, -1)) {
                Log("cab screen: setup installations: %s", lua_tostring(g_lua, -1));
            }
        }
        lua_settop(g_lua, 0);
    }
    if (out.empty())
        for (const Bogie& b : bogies)
            if (b.motor) out.push_back(b.at);
    if (out.size() > 2 && !bogies.empty()) {  // at most two per unit: the mean of each half
        float n = bogies.back().at, sum[2] = {}, count[2] = {};
        for (float at : out) sum[at < n / 2 ? 0 : 1] += at, ++count[at < n / 2 ? 0 : 1];
        out.clear();
        for (int h = 0; h < 2; ++h)
            if (count[h]) out.push_back(sum[h] / count[h]);
    }
    return out;
}
// A unit of `vehicles` vehicles. Its cars: each vehicle's own (known, from car(texts)), else the
// setup's list for the unit (turned round when the unit stands reversed), else unnamed.
void AddUnit(int number, int vehicles, bool reversed, const TrainCar* known) {
    TrainUnit u{number, "", static_cast<int>(g_cars.size()), 0};
    std::vector<TrainCar> cars;
    bool listed = SetupUnit(number, u.type, cars);
    if (known) cars.assign(known, known + vehicles);
    else if (!listed) cars.assign(vehicles > 0 ? vehicles : 1, TrainCar{"", false});
    else if (reversed) std::reverse(cars.begin(), cars.end());
    for (const TrainCar& c : cars) g_cars.push_back(c);
    u.count = static_cast<int>(cars.size());
    u.bogies = SetupBogies(cars);
    u.installations = SetupInstallations(u.bogies);
    g_units.push_back(u);
}
void BuildTrain() {
    const char* loco = g_rdOk ? g_rd.loco() : nullptr;
    if (loco) LoadSetup(loco);
    int units[kMaxVehicles];  // per vehicle the unit number its model shows (0: none)
    bool flipped[kMaxVehicles], named[kMaxVehicles], motor[kMaxVehicles];
    TrainCar cars[kMaxVehicles];
    AcquireSRWLockShared(&g_trainLock);
    int n = g_trainCount;
    for (int i = 0; i < n; ++i) units[i] = SetupNumber(g_trainTexts[i]), named[i] = SetupCar(g_trainTexts[i], cars[i]);
    memcpy(flipped, g_trainFlipped, sizeof(bool) * n);
    memcpy(motor, g_trainMotor, sizeof(bool) * n);
    ReleaseSRWLockShared(&g_trainLock);
    // Traction as the engine has it, whatever the setup says (a car the setup does not name stays unnamed).
    for (int i = 0; i < n; ++i) {
        if (!named[i]) cars[i] = TrainCar{"", false};
        cars[i].motor = motor[i];
    }
    g_cars.clear(), g_units.clear();
    int driven = DrivenNumber();
    // The driven unit first: the vehicle list turned round when the driven number is in its second half.
    int at = -1;
    for (int i = 0; i < n && at < 0; ++i)
        if (units[i] == driven) at = i;
    if (at >= 0 && at >= n / 2) {
        std::reverse(units, units + n), std::reverse(flipped, flipped + n);
        std::reverse(cars, cars + n);
        for (int i = 0; i < n; ++i) flipped[i] = !flipped[i];
    }
    for (int i = 0; i < n;) {
        int start = i++;
        while (i < n && !units[i]) ++i;
        if (i < n) ++i;  // the unit's other numbered (cab) car
        int number = units[start] ? units[start] : units[i - 1];
        if (!number) continue;
        AddUnit(number, i - start, flipped[start], cars + start);
    }
    if (g_units.empty() && driven) AddUnit(driven, Prefix() > 25 ? 6 : 4, false, nullptr);  // the driven unit alone
}
bool DoorsOpen() { return On(g_c.doorsLeft) || On(g_c.doorsRight); }
bool BrakesApplied() { return g_rd.Value(g_c.brakeCylinder) > 0.3f; }
bool HighVoltage() { return On(g_c.panto); }
float Traction() {  // 0..1, the current of the traction installations
    if (g_c.ammeter >= 0 && g_rd.Value(g_c.ammeter, 2) > 0) return g_rd.Value(g_c.ammeter) / g_rd.Value(g_c.ammeter, 2);
    float v = g_rd.Value(g_c.throttleBrake);
    return v > 0 ? v : 0;
}
float EdBrake() {  // 0..1
    if (g_c.brakeAmount >= 0) return g_rd.Value(g_c.brakeAmount);
    float v = g_rd.Value(g_c.throttleBrake);
    return v < 0 ? -v : 0;
}
// --- faults and history ---------------------------------------------------------------------

// The fault list (Storing): conditions of the train, by class A (safety), B (reliability), C (comfort).
struct Fault {
    char cls;
    const char* text;
    bool active;
    char since[12];
};
Fault g_faults[] = {{'A', "Noodrem ingeschakeld", false, ""},     {'A', "ATB-remcriterium", false, ""},
                    {'A', "Dodemansalarm", false, ""},            {'A', "Deur open tijdens rijden", false, ""},
                    {'B', "Tractie geblokkeerd", false, ""},      {'B', "Slip / ABI", false, ""},
                    {'B', "HR-druk lager dan 8,5 bar", false, ""}, {'C', "Stroomafnemer neer", false, ""}};
void WatchFaults() {
    const bool now[] = {On(g_c.emergency),  On(g_c.atbCrit),
                        On(g_c.deadman),    Speed() > 3.0f && DoorsOpen(),
                        On(g_c.tractionBlocked), g_c.wheelslip >= 0 && g_rd.Value(g_c.wheelslip) > 1.5f,
                        g_c.mainReservoir >= 0 && g_rd.Value(g_c.mainReservoir) < 8.5f, g_c.panto >= 0 && !HighVoltage()};
    for (size_t i = 0; i < ARRAYSIZE(g_faults); ++i) {
        if (now[i] && !g_faults[i].active) Clock(g_faults[i].since, sizeof g_faults[i].since);
        g_faults[i].active = now[i];
    }
}
int ActiveFaults(char worst[2]) {
    int n = 0;
    worst[0] = 0;
    for (const Fault& f : g_faults)
        if (f.active && (++n, !worst[0] || f.cls < worst[0])) worst[0] = f.cls;
    return n;
}

// HR and TL pressure every 5 s for an hour; energy every 10 s for half an hour.
constexpr int kPressN = 720, kEnergyN = 180;
float g_hr[kPressN], g_tl[kPressN], g_rate[kEnergyN];
int g_pressAt = 0, g_pressCount = 0, g_energyAt = 0, g_energyCount = 0;
double g_kwh = 0, g_km = 0, g_kwhMark = 0, g_kmMark = 0;
ULONGLONG g_lastTick = 0, g_lastPress = 0, g_lastEnergy = 0;
void Sample() {
    ULONGLONG now = GetTickCount64();
    if (g_lastTick) {
        double dt = (now - g_lastTick) / 1000.0;
        if (dt > 0 && dt < 5) {
            g_kwh += Traction() * 1500.0 * 1.5 * dt / 3600.0;  // current (up to 1500 A) at 1.5 kV
            g_km += Speed() * dt / 3600.0;
        }
    }
    g_lastTick = now;
    if (now - g_lastPress >= 5000) {
        g_lastPress = now;
        g_hr[g_pressAt] = g_rd.Value(g_c.mainReservoir), g_tl[g_pressAt] = g_rd.Value(g_c.brakePipe);
        g_pressAt = (g_pressAt + 1) % kPressN;
        if (g_pressCount < kPressN) ++g_pressCount;
    }
    if (now - g_lastEnergy >= 10000) {
        g_lastEnergy = now;
        double km = g_km - g_kmMark, kwh = g_kwh - g_kwhMark;
        g_rate[g_energyAt] = km > 0.001 ? static_cast<float>(kwh / km) : 0.0f;
        g_kmMark = g_km, g_kwhMark = g_kwh;
        g_energyAt = (g_energyAt + 1) % kEnergyN;
        if (g_energyCount < kEnergyN) ++g_energyCount;
    }
}

// --- drawing ---------------------------------------------------------------------------------

int g_w = 0, g_h = 0;
float g_s = 1.0f;
HDC g_dc = nullptr;
uint32_t* g_bits = nullptr;
std::unordered_map<int, HFONT> g_fonts;

constexpr COLORREF kTab = RGB(0xb4, 0x3c, 0x5a), kSub = RGB(0xc5, 0x3c, 0x6a), kWhite = RGB(0xff, 0xff, 0xff), kStatus = RGB(0x05, 0x09, 0x0d);

int S(float v) { return static_cast<int>(std::lround(v * g_s)); }
RECT R(float x, float y, float w, float h) { return RECT{S(x), S(y), S(x + w), S(y + h)}; }
void Fill(float x, float y, float w, float h, COLORREF c) {
    RECT r = R(x, y, w, h);
    SetDCBrushColor(g_dc, c);
    FillRect(g_dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void Frame(float x, float y, float w, float h, COLORREF c) {
    Fill(x, y, w, 1, c), Fill(x, y + h - 1, w, 1, c), Fill(x, y, 1, h, c), Fill(x + w - 1, y, 1, h, c);
}
HFONT Font(float size, bool bold) {
    int key = S(size) * 2 + (bold ? 1 : 0);
    HFONT& f = g_fonts[key];
    if (!f) f = CreateFontA(-S(size), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial");
    return f;
}
// Text in a box; lines split at '\n' are centred as a block when the format centres vertically.
void Text(float x, float y, float w, float h, const char* text, float size, bool bold, COLORREF c, UINT align = DT_LEFT, bool middle = true) {
    SelectObject(g_dc, Font(size, bold));
    SetTextColor(g_dc, c);
    std::vector<std::string> lines;
    for (const char* p = text;;) {
        const char* e = strchr(p, '\n');
        lines.emplace_back(p, e ? e - p : strlen(p));
        if (!e) break;
        p = e + 1;
    }
    float lineH = size * 1.15f, top = middle ? y + (h - lineH * lines.size()) / 2 : y;
    for (size_t i = 0; i < lines.size(); ++i) {
        RECT r = R(x, top + lineH * i, w, lineH);
        DrawTextA(g_dc, lines[i].c_str(), -1, &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
}
// --- pages -----------------------------------------------------------------------------------

struct Hit {
    float x, y, w, h;
    std::function<void()> act;
};
std::vector<Hit> g_hits;
void Area(float x, float y, float w, float h, std::function<void()> act) { g_hits.push_back({x, y, w, h, std::move(act)}); }

// The pages follow the structure of the NS diagnosis screen (MCN screens): main tabs, sub tabs,
// and per page the unit as an oval with its cars and the state of each part as a symbol:
// open = not active, grey = active, cyan = active / air, green = safe, yellow = fault, red = unsafe.
const char* kTabs[] = {"Monitoring 1", "Monitoring 2", "Storing", "Instructie", "Bediening", "Monteur\nscherm"};
const char* kSubs0[] = {"Trein", "Deuren/\nTreden", "HR-druk", "Hoog-\nspanning", "Laag-\nspanning", "Remmen", "Tractie\nED-rem", "Lucht-\nvering"};
const char* kSubs1[] = {"Energie\nverbruik", "Rit"};
const char* kSubs2[] = {"Lijst\nstoringen"};
const char* kSubs3[] = {"Instructie"};
const char* kSubs4[] = {"Bediening"};
const char* kSubs5[] = {"Alle\nbedieningen"};
struct SubTabs {
    const char* const* names;
    int n;
};
const SubTabs kSubTabs[] = {{kSubs0, 8}, {kSubs1, 2}, {kSubs2, 1}, {kSubs3, 1}, {kSubs4, 1}, {kSubs5, 1}};
int g_tab = 0, g_sub[6] = {}, g_listPage = 0;

constexpr COLORREF kBg = RGB(0xcc, 0x84, 0x90), kDark = RGB(0x2b, 0x2b, 0x2b), kCarBox = RGB(0x4a, 0x4a, 0x4a), kGrey = RGB(0x8c, 0x8c, 0x9c);
constexpr COLORREF kCyan = RGB(0x00, 0xe5, 0xff), kGreen = RGB(0x19, 0xe6, 0x19), kYellow = RGB(0xff, 0xe6, 0x00), kAlarm = RGB(0xff, 0x20, 0x20);
constexpr COLORREF kBlack = RGB(0, 0, 0), kPaper = RGB(0xf6, 0xea, 0xe0);
constexpr float kTopH = 28, kSubBarH = 30, kTop = kTopH + kSubBarH;  // content from kTop to kStatusY

// --- shapes ---
void Poly(const float* xy, int n, COLORREF fill, COLORREF edge) {
    POINT p[8];
    for (int i = 0; i < n && i < 8; ++i) p[i] = POINT{S(xy[2 * i]), S(xy[2 * i + 1])};
    SelectObject(g_dc, GetStockObject(DC_PEN));
    SelectObject(g_dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(g_dc, edge), SetDCBrushColor(g_dc, fill);
    Polygon(g_dc, p, n);
}
void Pill(float x, float y, float w, float h, COLORREF fill) {
    SelectObject(g_dc, GetStockObject(DC_PEN));
    SelectObject(g_dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(g_dc, fill), SetDCBrushColor(g_dc, fill);
    RoundRect(g_dc, S(x), S(y), S(x + w), S(y + h), S(h), S(h));
}
void Circle(float cx, float cy, float r, COLORREF fill, bool filled) {
    SelectObject(g_dc, GetStockObject(DC_PEN));
    SelectObject(g_dc, GetStockObject(filled ? DC_BRUSH : NULL_BRUSH));
    SetDCPenColor(g_dc, kBlack), SetDCBrushColor(g_dc, fill);
    Ellipse(g_dc, S(cx - r), S(cy - r), S(cx + r), S(cy + r));
}
void Line(float x0, float y0, float x1, float y1, COLORREF c, float width) {
    HPEN pen = CreatePen(PS_SOLID, S(width) > 0 ? S(width) : 1, c);
    HGDIOBJ old = SelectObject(g_dc, pen);
    MoveToEx(g_dc, S(x0), S(y0), nullptr);
    LineTo(g_dc, S(x1), S(y1));
    SelectObject(g_dc, old);
    DeleteObject(pen);
}
enum State { kOpen, kIsGreen, kIsRed, kIsCyan, kIsGrey, kIsYellow };
// A state symbol: a square with its colour, or open (only the edge).
void Mark(float x, float y, float w, float h, State s) {
    static const COLORREF colors[] = {0, kGreen, kAlarm, kCyan, kGrey, kYellow};
    if (s != kOpen) Fill(x, y, w, h, colors[s]);
    Frame(x, y, w, h, kBlack);
}
void Label(float x, float y, const char* text, float size = 12) { Text(x, y, 160, 22, text, size, true, kBlack); }
// The cars side by side (a gap between the units): each car's left edge and the pitch.
std::vector<float> g_carX;
float g_pitch = 22;
void LayoutCars(float x0, float width, float gap) {
    int n = static_cast<int>(g_cars.size()), units = static_cast<int>(g_units.size());
    g_pitch = n ? (width - gap * (units > 1 ? units - 1 : 0)) / n : 22;
    if (g_pitch > 30) g_pitch = 30;
    g_carX.assign(n, x0);
    for (int k = 0; k < units; ++k)
        for (int i = g_units[k].first; i < g_units[k].first + g_units[k].count; ++i) g_carX[i] = x0 + g_pitch * i + gap * k;
}
// The middle of a unit's bogie on the cars side by side, kept `inset` inside the unit's ends.
float BogieX(const TrainUnit& u, float at, float inset) {
    float x0 = g_carX[u.first], x1 = x0 + g_pitch * u.count, x = x0 + g_pitch * at;
    return x < x0 + inset ? x0 + inset : x > x1 - inset ? x1 - inset : x;
}
// Each unit as an oval over its cars, with its number; the grey half circle is the driven cab.
void UnitOvals(float y, float h) {
    for (size_t k = 0; k < g_units.size(); ++k) {
        const TrainUnit& u = g_units[k];
        float x = g_carX[u.first] - 2, w = g_pitch * u.count;
        Pill(x, y, w, h, kDark);
        if (k == 0) {
            IntersectClipRect(g_dc, S(x), S(y), S(x + h * 0.4f), S(y + h));
            Pill(x, y, w, h, kGrey);
            SelectClipRgn(g_dc, nullptr);
        }
        char number[16];
        sprintf_s(number, "%d", u.number);
        Text(x, y, w, h, number, 12, true, kWhite, DT_CENTER);
    }
}
// One unit with its cars (names inside), on one row; returns the cars' left edges in left[].
void CarRow(size_t unit, float x, float y, float carW, float h, float* left) {
    const TrainUnit& u = g_units[unit];
    float cap = h * 0.5f, w = carW * u.count + 2 * cap;
    char number[16];
    sprintf_s(number, "%d", u.number);
    Text(x - 56, y, 52, h, number, 12, true, kBlack, DT_RIGHT);
    Pill(x, y, w, h, kBlack);
    if (unit == 0) {
        IntersectClipRect(g_dc, S(x), S(y), S(x + cap * 0.8f), S(y + h));
        Pill(x, y, w, h, kGrey);
        SelectClipRgn(g_dc, nullptr);
    }
    for (int i = 0; i < u.count; ++i) {
        left[i] = x + cap + carW * i;
        Fill(left[i] + 2, y + 4, carW - 4, h - 8, kCarBox);
        Text(left[i] + 2, y + 4, carW - 4, h - 8, g_cars[u.first + i].name.c_str(), carW < 50 ? 9.0f : 11.0f, true, kWhite, DT_CENTER);
    }
}
float RowCarWidth(float room, size_t unit) {
    float w = room / (g_units[unit].count ? g_units[unit].count : 1);
    return w > 72 ? 72 : w;
}
// Traction (up) and ED brake (down) of one traction installation: the delivered torque in grey.
void ZBar(float x, float y, float w, float h, float traction, float brake) {
    traction = traction < 0 ? 0 : traction > 1 ? 1 : traction;
    brake = brake < 0 ? 0 : brake > 1 ? 1 : brake;
    float band = 6, half = h / 2, part = half - band / 2;
    Frame(x, y, w, half + band / 2, kBlack);
    Frame(x + w, y + part, w, half + band / 2, kBlack);
    Fill(x, y + part, 2 * w, band, kGrey);
    if (traction > 0) Fill(x + 1, y + part - part * traction, w - 2, part * traction, kGrey);
    if (brake > 0) Fill(x + w + 1, y + part + band, w - 2, part * brake, kGrey);
}
void Chart(float x, float y, float w, float h, float top, float step, const char* unit, const char* minutes[3]) {
    Line(x + w, y, x + w, y + h, kBlack, 2);
    Line(x, y + h, x + w, y + h, kBlack, 2);
    for (float v = 0; v <= top + 0.01f; v += step) {
        float py = y + h - h * v / top;
        Line(x + w, py, x + w + 6, py, kBlack, 1);
        char t[16];
        sprintf_s(t, "%.0f", v);
        Text(x + w + 8, py - 8, 30, 16, t, 10, true, kBlack);
    }
    Text(x + w + 8, y - 18, 60, 16, unit, 10, true, kBlack);
    for (int i = 0; i < 3; ++i) Text(x + w * i / 2 - 20, y + h + 4, 40, 14, minutes[i], 10, true, kBlack, DT_CENTER);
    Text(x + w + 8, y + h + 4, 60, 14, "minuten", 10, true, kBlack);
}
// A series of samples (oldest first) as a line; colour per point.
template <typename ColorOf>
void Series(float x, float y, float w, float h, float top, const float* ring, int at, int count, int capacity, ColorOf color) {
    for (int i = 1; i < count; ++i) {
        int a = (at - count + i - 1 + capacity) % capacity, b = (at - count + i + capacity) % capacity;
        float x0 = x + w - w * (count - i) / capacity, x1 = x + w - w * (count - i - 1) / capacity;
        float v0 = ring[a] > top ? top : ring[a], v1 = ring[b] > top ? top : ring[b];
        Line(x0, y + h - h * v0 / top, x1, y + h - h * v1 / top, color(ring[b]), 1.5f);
    }
}
void ValueBox(float x, float y, const char* value, const char* unit) {
    Fill(x, y, 80, 24, kBlack);
    Text(x, y, 72, 24, value, 13, true, kWhite, DT_RIGHT);
    Text(x + 88, y, 80, 24, unit, 12, true, kBlack);
}

// --- Monitoring 1 ---
// (each car or traction installation of every unit; the state is the train's: one set of controls)
// The layout of the SLT's Trein page (NS diagnosis screens, Monitoring 1): each unit as an oval
// with its number (cyan cap: the driven end), and below it one row per system, the names in a
// column on the right: doors per car, traction (up) and ED brake (down) per traction installation,
// the disc brake per bogie (Jacobs bogies on the car joints), the magnetic track brake on the
// bogies without motors, block brake / slip along the bogies, and the unit's two cameras.
constexpr COLORREF kUnit = RGB(0x2e, 0x6a, 0x6e), kDoorShut = RGB(0x14, 0x8c, 0x5a);
void InstallationBar(float x, float y, float w, float h, float traction, float brake) {
    traction = traction < 0 ? 0 : traction > 1 ? 1 : traction;
    brake = brake < 0 ? 0 : brake > 1 ? 1 : brake;
    float band = 11, part = (h - band) / 2;
    Frame(x, y, w, part + band, kBlack);                  // traction: up from the band
    Frame(x + w, y + part, w, part + band, kBlack);       // ED brake: down from the band
    if (traction > 0) Fill(x + 1, y + part - part * traction, w - 2, part * traction, kGrey);
    if (brake > 0) Fill(x + w + 1, y + part + band, w - 2, part * brake - 1, kGrey);
    Fill(x, y + part, 2 * w, band, kCyan), Frame(x, y + part, 2 * w, band, kBlack);
}
void PageTrain() {
    constexpr float kX0 = 40, kGap = 48, kNames = 404, kSquare = 10;
    int n = static_cast<int>(g_cars.size()), units = static_cast<int>(g_units.size());
    float gaps = kGap * (units > 1 ? units - 1 : 0), pitch = n ? (330 - gaps) / n : 16;
    if (pitch > 16) pitch = 16;
    LayoutCars(kX0, pitch * n + gaps, kGap);
    State disc = BrakesApplied() ? kIsCyan : kOpen, magnet = On(g_c.emergency) ? kIsCyan : kOpen;
    // (Wheelslip is 1 while the wheels grip; the fault list counts slip above 1.5 too)
    State slip = g_c.wheelslip >= 0 && g_rd.Value(g_c.wheelslip) > 1.5f ? kIsYellow : kOpen;
    for (int k = 0; k < units; ++k) {
        const TrainUnit& u = g_units[k];
        float x0 = g_carX[u.first], span = g_pitch * u.count, capL = g_pitch * 1.06f, capR = g_pitch * 1.26f, y = kTop + 17, h = 43;
        Pill(x0 - capL, y, span + capL + capR, h, kUnit);
        if (k == 0) {  // the driven end
            IntersectClipRect(g_dc, S(x0 - capL), S(y), S(x0 + 2), S(y + h));
            Pill(x0 - capL, y, span + capL + capR, h, kCyan);
            SelectClipRgn(g_dc, nullptr);
        }
        Line(x0 + span, y, x0 + span, y + h, kBlack, 1);
        char number[16];
        sprintf_s(number, "%d", u.number);
        Text(x0, y, span, h, number, span < 60 ? 13.0f : 17.0f, false, kWhite, DT_CENTER);
        for (int i = u.first; i < u.first + u.count; ++i) {
            float x = g_carX[i] + (g_pitch - kSquare) / 2;
            if (DoorsOpen()) Mark(x, kTop + 74, kSquare, kSquare, kIsRed);
            else Fill(x, kTop + 74, kSquare, kSquare, kDoorShut), Frame(x, kTop + 74, kSquare, kSquare, kBlack);
        }
        // One size for every bar (the SLT6's on the reference: 1.26 car pitches a half), the two of a
        // unit side by side around its middle with a gap of 0.76 pitch.
        int m = u.installations.size() > 1 ? 2 : static_cast<int>(u.installations.size());
        float w = g_pitch * 1.26f, apart = w + g_pitch * 0.38f;
        for (int i = 0; i < m; ++i) {
            float mid = x0 + span / 2 + (m > 1 ? (i ? apart : -apart) : 0);
            InstallationBar(mid - w, kTop + 98, w, 115, Traction(), EdBrake());
        }
        int bogies = static_cast<int>(u.bogies.size());
        for (int i = 0; i < bogies; ++i) {
            float x = BogieX(u, u.bogies[i].at, 0) - kSquare / 2;
            Mark(x, kTop + 234, kSquare, kSquare, disc);
            if (!u.bogies[i].motor) Mark(x, kTop + 254, kSquare, kSquare, magnet);
            if (bogies > 3 && (i == 1 || i == bogies - 2)) Mark(x, kTop + 297, kSquare, kSquare, kOpen);  // the cameras
        }
        Mark(x0 - kSquare / 2 - 2, kTop + 274, span + kSquare + 4, 11, slip);
    }
    const char* names[] = {"Deuren/Treden", "Tractie", "ED-rem", "P/EP-rem", "Mg-rem", "Blokkenrem/Slippen", "CCTV"};
    const float rows[] = {79, 121, 186, 239, 260, 280, 302};
    for (int i = 0; i < 7; ++i) Text(kNames, kTop + rows[i] - 9, 136, 18, names[i], 11, false, kBlack);
}
void PageDoors() {
    State l = On(g_c.doorsLeft) ? kIsRed : kIsGreen, r = On(g_c.doorsRight) ? kIsRed : kIsGreen;
    for (size_t k = 0; k < g_units.size() && k < 3; ++k) {
        float left[16], carW = RowCarWidth(440, k), y = kTop + 34 + 92.0f * k;
        CarRow(k, 68, y, carW, 34, left);
        for (int i = 0; i < g_units[k].count; ++i)
            for (int d = 0; d < 2; ++d) {
                Mark(left[i] + carW * (0.12f + 0.5f * d), y - 8, carW * 0.26f, 8, l);
                Mark(left[i] + carW * (0.12f + 0.5f * d), y + 34, carW * 0.26f, 8, r);
            }
    }
    Text(16, kTop + 300, 510, 20, "Boven: deuren links. Onder: deuren rechts. Treden ingetrokken.", 11, true, kBlack);
}
void PageMainReservoir() {
    const char* minutes[] = {"-60", "-30", "0"};
    float x = 16, y = kTop + 30, w = 270, h = 250;
    Text(x, kTop + 4, 300, 18, "Verloop HR- en TL-druk", 12, true, kBlack);
    Chart(x, y, w, h, 12, 2, "Bar", minutes);
    Series(x, y, w, h, 12, g_hr, g_pressAt, g_pressCount, kPressN, [](float v) { return v >= 8.5f && v <= 10.0f ? kCyan : kAlarm; });
    Series(x, y, w, h, 12, g_tl, g_pressAt, g_pressCount, kPressN, [](float) { return kWhite; });
    bool compressor = On(g_c.compressor);
    Label(350, kTop + 10, "Compressor GEVRAAGD"), Mark(400, kTop + 34, 24, 24, compressor ? kIsCyan : kOpen);
    Label(350, kTop + 70, "Compressor AAN");
    for (size_t k = 0; k < g_units.size() && k < 3; ++k) {
        char number[16];
        sprintf_s(number, "%d", g_units[k].number);
        Text(360, kTop + 94 + 28.0f * k, 60, 24, number, 12, true, kBlack), Mark(430, kTop + 94 + 28.0f * k, 24, 24, compressor ? kIsCyan : kOpen);
    }
    Label(350, kTop + 186, "Actuele druk");
    char v[16];
    sprintf_s(v, "%.1f", g_rd.Value(g_c.mainReservoir));
    Text(350, kTop + 210, 30, 24, "HR", 12, true, kBlack), ValueBox(380, kTop + 210, v, "Bar");
    sprintf_s(v, "%.1f", g_rd.Value(g_c.brakePipe));
    Text(350, kTop + 244, 30, 24, "TL", 12, true, kBlack), ValueBox(380, kTop + 244, v, "Bar");
}
void Pantograph(float cx, float y, bool up) {
    if (up) {
        Line(cx - 20, y + 14, cx - 6, y, kBlack, 2), Line(cx - 20, y + 14, cx + 4, y + 8, kBlack, 2);
        Line(cx + 4, y + 8, cx + 22, y + 14, kBlack, 2), Line(cx + 8, y + 4, cx + 22, y + 14, kBlack, 2);
    } else {
        Line(cx - 20, y + 14, cx + 22, y + 14, kBlack, 2);
    }
    Line(cx, y + 14, cx, y + 56, kBlack, 2);
    Circle(cx, y + 30, 3, kBlack, true), Circle(cx, y + 48, 3, kBlack, true);
}
void PageHighVoltage() {
    LayoutCars(14, 350, 10);
    UnitOvals(kTop + 6, 28);
    bool hs = HighVoltage();
    for (const TrainUnit& u : g_units) Pantograph(g_carX[u.first] + g_pitch * u.count / 2, kTop + 44, hs);
    float bw = g_pitch - 6 > 24 ? 24 : g_pitch - 6;
    for (const TrainUnit& u : g_units)
        for (float at : u.installations) {
            float x = BogieX(u, at, bw / 2 + 1) - bw / 2;
            Mark(x, kTop + 140, bw, 10, hs ? kIsGrey : kOpen);
            Mark(x, kTop + 178, bw, 10, hs ? kIsGrey : kOpen);
            Circle(x + bw / 2, kTop + 222, 7, kGrey, false);
            Circle(x + bw / 2, kTop + 256, 7, kGrey, hs);
        }
    Label(380, kTop + 92, "Snelschakelaar"), Label(380, kTop + 134, "HS"), Label(380, kTop + 168, "Stoorstroom-"), Label(380, kTop + 184, "detector");
    Label(380, kTop + 212, "HS op TRC"), Label(380, kTop + 246, "HS op DCM");
}
void PageLowVoltage() {
    LayoutCars(14, 350, 10);
    UnitOvals(kTop + 6, 28);
    float sq = g_pitch - 8 > 14 ? 14 : g_pitch - 8;
    for (size_t i = 0; i < g_cars.size(); ++i) {
        float x = g_carX[i] + (g_pitch - sq) / 2;
        Mark(x, kTop + 60, sq, sq, kIsGrey);
        Mark(x, kTop + 104, sq, sq, On(g_c.wagonLight) ? kIsGrey : kOpen);
        Mark(x, kTop + 148, sq, sq, kIsGreen);
    }
    Label(380, kTop + 56, "Accu 110 V"), Label(380, kTop + 100, "Verlichting"), Label(380, kTop + 144, "Klimaat");
    Label(20, kTop + 200, On(g_c.cabLight) ? "Cabineverlichting aan" : "Cabineverlichting uit", 11);
    Label(20, kTop + 222, On(g_c.meterLight) ? "Instrumentverlichting aan" : "Instrumentverlichting uit", 11);
}
void PageBrakes() {
    State disc = BrakesApplied() ? kIsCyan : kOpen, magnet = On(g_c.emergency) ? kIsCyan : kOpen;
    for (size_t k = 0; k < g_units.size() && k < 3; ++k) {
        float left[16], carW = RowCarWidth(330, k), y = kTop + 22 + 76.0f * k;
        CarRow(k, 62, y, carW, 30, left);
        float bw = carW * 0.3f > 22 ? 22 : carW * 0.3f;
        for (const Bogie& b : g_units[k].bogies) {  // brakes per bogie
            float x = left[0] + carW * b.at - bw / 2;
            Mark(x, y - 12, bw, 10, disc);
            Mark(x, y + 32, bw, 10, magnet);
        }
    }
    // The SLT's combined traction / brake handle (not the remkraan of the VIRM): traction up, brake
    // down, the handle's position as a dark bar; the emergency brake below it.
    float v = g_rd.Value(g_c.throttleBrake), top = kTop + 34, h = 220, mid = top + h / 2;
    v = v < -1 ? -1 : v > 1 ? 1 : v;
    Text(440, kTop + 4, 100, 20, "Rijremhandel", 11, true, kBlack, DT_CENTER);
    Fill(496, top, 24, h, kBg), Frame(496, top, 24, h, kBlack);
    Fill(496, mid - 1, 24, 2, kBlack);
    Fill(497, mid - v * h / 2 - 4, 22, 8, kCarBox);
    Text(440, top - 4, 52, 16, "Tractie", 10, true, kBlack, DT_RIGHT);
    Text(440, mid - 8, 52, 16, "0", 10, true, kBlack, DT_RIGHT);
    Text(440, top + h - 12, 52, 16, "Rem", 10, true, kBlack, DT_RIGHT);
    Mark(496, top + h + 12, 24, 20, On(g_c.emergency) ? kIsRed : kOpen);
    Text(420, top + h + 12, 72, 20, "Snelrem", 10, true, kBlack, DT_RIGHT);
    // The parking brake and the holding brake (cyan: applied).
    Mark(12, kTop + 256, 20, 20, On(g_c.handBrake) ? kIsCyan : kOpen);
    Text(40, kTop + 256, 200, 20, "Parkeerrem", 12, true, kBlack);
    Mark(12, kTop + 284, 20, 20, On(g_c.holdingBrake) ? kIsCyan : kOpen);
    Text(40, kTop + 284, 200, 20, "Vasthoudrem", 12, true, kBlack);
}
void LineSwitch(float cx, float y, bool closed) {
    Circle(cx, y, 3, kBlack, true);
    Line(cx, y, cx, y + 8, kBlack, 2);
    if (closed) Line(cx, y + 8, cx, y + 30, kBlack, 2);
    else Line(cx - 12, y + 10, cx, y + 26, kBlack, 2);
    Circle(cx, y + 26, 3, kBlack, true);
    Line(cx, y + 26, cx, y + 36, kBlack, 2);
}
void PageTraction() {
    LayoutCars(14, 350, 10);
    UnitOvals(kTop + 6, 28);
    bool closed = HighVoltage() && (Traction() > 0.02f || EdBrake() > 0.02f);
    float w = g_pitch / 2 - 2 > 12 ? 12 : g_pitch / 2 - 2;
    for (const TrainUnit& u : g_units)
        for (float at : u.installations) {
            float x = BogieX(u, at, w + 1);
            LineSwitch(x, kTop + 46, closed);
            ZBar(x - w, kTop + 110, w, 150, Traction(), EdBrake());
        }
    Label(380, kTop + 60, "Lijnschakelaar"), Label(380, kTop + 140, "Tractie"), Label(380, kTop + 214, "ED-rem");
}
void PageSuspension() {
    for (size_t k = 0; k < g_units.size() && k < 3; ++k) {
        float left[16], carW = RowCarWidth(440, k), y = kTop + 30 + 80.0f * k;
        CarRow(k, 68, y, carW, 34, left);
        float bw = carW * 0.3f > 22 ? 22 : carW * 0.3f;
        for (const Bogie& b : g_units[k].bogies) Mark(left[0] + carW * b.at - bw / 2, y + 36, bw, 8, kIsGreen);  // per bogie
    }
}

// --- Monitoring 2 ---
void PageEnergy() {
    const char* minutes[] = {"-30", "-15", "0"};
    float x = 16, y = kTop + 60, w = 220, h = 220;
    Text(x, kTop + 30, 220, 18, "Verbruik per tractie-installatie", 11, true, kBlack);
    Chart(x, y, w, h, 30, 10, "kWh/km", minutes);
    Series(x, y, w, h, 30, g_rate, g_energyAt, g_energyCount, kEnergyN, [](float) { return kCyan; });
    char v[24];
    sprintf_s(v, "%.1f", g_kwh), ValueBox(320, kTop + 24, v, "kWh");
    sprintf_s(v, "%.1f", g_km), ValueBox(320, kTop + 56, v, "km");
    sprintf_s(v, "%.1f", g_km > 0.01 ? g_kwh / g_km : 0.0), ValueBox(320, kTop + 88, v, "kWh / km");
    Fill(360, kTop + 250, 100, 36, kGrey);
    Text(360, kTop + 250, 100, 36, "Reset", 13, true, kBlack, DT_CENTER);
    Area(360, kTop + 250, 100, 36, [] {
        g_kwh = g_km = g_kwhMark = g_kmMark = 0;
        g_energyCount = 0;
    });
}
void Row(float y, const char* label, const char* value) {
    Text(24, y, 200, 22, label, 13, true, kBlack);
    Text(230, y, 200, 22, value, 13, true, kBlack);
}
void PageTrip() {
    char text[64];
    Clock(text, sizeof text), Row(kTop + 14, "Tijd", text);
    sprintf_s(text, "%.1f km/h", Speed()), Row(kTop + 40, "Snelheid", text);
    sprintf_s(text, "%.1f %%", g_rd.Value(403)), Row(kTop + 66, "Helling", text);
    sprintf_s(text, "%.0f graden", g_rd.Value(404) * 57.29578f), Row(kTop + 92, "Koers", text);
    sprintf_s(text, "%.5f", g_rd.Value(400)), Row(kTop + 118, "Breedtegraad", text);
    sprintf_s(text, "%.5f", g_rd.Value(401)), Row(kTop + 144, "Lengtegraad", text);
}

// --- Storing ---
void PageFaults() {
    static const char* kClass[] = {"Een A-storing", "Een B-storing", "Een C-storing"};
    float y = kTop + 12;
    int shown = 0;
    for (char cls = 'A'; cls <= 'C'; ++cls)
        for (const Fault& f : g_faults) {
            if (!f.active || f.cls != cls || shown >= 5) continue;
            Fill(10, y, 44, 44, cls == 'A' ? kAlarm : kYellow);
            char letter[2] = {cls, 0};
            Text(10, y, 44, 44, letter, 22, false, cls == 'A' ? kWhite : kBlack, DT_CENTER);
            Text(66, y + 2, 300, 20, kClass[cls - 'A'], 12, true, kBlack);
            Text(66, y + 22, 300, 20, f.text, 12, true, kBlack);
            Text(400, y + 22, 130, 20, f.since, 11, true, kBlack, DT_RIGHT);
            Fill(66, y + 50, 466, 2, kYellow);
            y += 60, ++shown;
        }
    if (!shown) Text(16, kTop + 16, 400, 22, "Geen actuele storingen.", 13, true, kBlack);
}

// --- Instructie ---
// A general message only: the train's own operating instructions are in its manual.
void PageInstruction() {
    Text(16, kTop + 16, 520, 24, "Instructie", 13, true, kBlack);
    Fill(16, kTop + 42, 520, 2, kYellow);
    Text(16, kTop + 52, 520, 200, "Geen instructies beschikbaar op dit scherm.\nRaadpleeg de handleiding van het materieel\nvoor de bediening van de trein.",
         13, true, kBlack, DT_LEFT, false);
}

// --- Bediening ---
constexpr float kButtonW = 250, kButtonH = 50, kButtonStep = 60;
void Button(float x, float y, const char* label, const char* state, bool on, std::function<void()> act) {
    Fill(x, y, kButtonW, kButtonH, on ? kYellow : kTab);
    Text(x + 12, y + 4, 220, 22, label, 13, true, on ? kBlack : kWhite);
    Text(x + 12, y + 24, 220, 22, state, 12, false, on ? kBlack : kWhite);
    Area(x, y, kButtonW, kButtonH, std::move(act));
}
void PageOperation() {
    struct Item { const char* label; int control; bool step; };
    const Item items[] = {{"Cabineverlichting", g_c.cabLight, false}, {"Instrumentverlichting", g_c.meterLight, false},
                          {"Rijtuigverlichting", g_c.wagonLight, false}, {"Frontseinen", g_c.headlights, true},
                          {"Grootlicht", g_c.beam, false},           {"Ruitenwissers", g_c.wipers, true},
                          {"Stroomafnemer", g_c.panto, false}};
    int n = 0;
    auto at = [&n](float& x, float& y) { x = 16.0f + 262.0f * (n % 2), y = kTop + 12 + kButtonStep * (n / 2); };
    for (const Item& it : items) {
        int c = it.control == g_c.panto ? g_rd.Find("VirtualPantographControl") : it.control;
        if (c < 0) c = it.control;
        if (c < 0 || n >= 8) continue;
        float x, y;
        at(x, y);
        char state[32];
        if (it.step) sprintf_s(state, "stand %.0f", g_rd.Value(c));
        else if (it.control == g_c.panto) sprintf_s(state, "%s", On(c) ? "op" : "neer");
        else sprintf_s(state, "%s", On(c) ? "aan" : "uit");
        bool step = it.step;
        Button(x, y, it.label, state, step ? g_rd.Value(c) > g_rd.Value(c, 1) + 0.5f : On(c), [c, step] { step ? Step(c, 1) : Toggle(c); });
        ++n;
    }
    if (g_c.destination >= 0 && n < 8) {
        float x, y;
        at(x, y);
        Fill(x, y, kButtonW, kButtonH, kTab);
        Text(x + 12, y, 150, kButtonH, "Bestemming", 13, true, kWhite);
        Fill(x + 160, y + 8, 36, 34, kYellow), Text(x + 160, y + 8, 36, 34, "<", 16, true, kBlack, DT_CENTER);
        Fill(x + 204, y + 8, 36, 34, kYellow), Text(x + 204, y + 8, 36, 34, ">", 16, true, kBlack, DT_CENTER);
        Area(x + 156, y, 46, kButtonH, [] { Step(g_c.destination, -1); });
        Area(x + 202, y, 48, kButtonH, [] { Step(g_c.destination, 1); });
        ++n;
    }
    if (!n) Text(16, kTop + 16, 480, 22, "Geen bedieningen gevonden voor deze trein.", 13, true, kBlack);
}

// --- Monteur scherm ---
void PageControls() {
    constexpr int kRows = 13, kPerPage = kRows * 2;
    std::vector<int> shown;
    for (int i = 0; i < static_cast<int>(g_rd.names.size()); ++i)
        if (!g_rd.names[i].empty()) shown.push_back(i);
    int pages = (static_cast<int>(shown.size()) + kPerPage - 1) / kPerPage;
    if (pages < 1) pages = 1;
    if (g_listPage >= pages) g_listPage = pages - 1;
    for (int k = 0; k < kPerPage; ++k) {
        size_t at = static_cast<size_t>(g_listPage) * kPerPage + k;
        if (at >= shown.size()) break;
        int i = shown[at];
        float x = 10.0f + 262.0f * (k / kRows), y = kTop + 6 + 22.0f * (k % kRows);
        char v[32];
        sprintf_s(v, "%.2f", g_rd.Value(i));
        Text(x, y, 190, 20, g_rd.names[i].c_str(), 10, true, kBlack);
        Text(x + 190, y, 64, 20, v, 10, true, kBlack, DT_RIGHT);
    }
    char text[48];
    sprintf_s(text, "%d / %d", g_listPage + 1, pages);
    float x = 340;  // the list pages, in the sub tab bar
    Fill(x, kTopH + 4, 40, kSubBarH - 8, kTab), Text(x, kTopH + 4, 40, kSubBarH - 8, "<", 14, true, kWhite, DT_CENTER);
    Text(x + 44, kTopH, 70, kSubBarH, text, 12, true, kWhite, DT_CENTER);
    Fill(x + 118, kTopH + 4, 40, kSubBarH - 8, kTab), Text(x + 118, kTopH + 4, 40, kSubBarH - 8, ">", 14, true, kWhite, DT_CENTER);
    Area(x, kTopH, 44, kSubBarH, [] { g_listPage = g_listPage > 0 ? g_listPage - 1 : 0; });
    Area(x + 114, kTopH, 48, kSubBarH, [] { ++g_listPage; });
}

// A tab as on the screen: a trapezoid, the right side slanted.
void Tab(float x, float y, float w, float h, const char* text, float size, COLORREF fill, COLORREF ink) {
    const float xy[] = {x, y + h, x, y + 2, x + w - 8, y + 2, x + w, y + h};
    Poly(xy, 4, fill, kBlack);
    Text(x + 2, y + 2, w - 8, h - 2, text, size, true, ink, DT_CENTER);
}

void Draw() {
    g_hits.clear();
    Fill(0, 0, kW, kH, kBg);
    Fill(0, 0, kW, kTopH, kBlack);
    Fill(0, kTopH, kW, kSubBarH, kSub);
    // Main tabs.
    float tw = static_cast<float>(kW) / 6;
    for (int t = 0; t < 6; ++t) {
        Tab(tw * t, 0, tw, kTopH, kTabs[t], 11, t == g_tab ? kSub : kTab, kWhite);
        Area(tw * t, 0, tw, kTopH, [t] { g_tab = t; });
    }
    // Sub tabs of the main tab.
    const SubTabs& subs = kSubTabs[g_tab];
    float sw = static_cast<float>(kW) / 8;
    for (int s = 0; s < subs.n; ++s) {
        Tab(sw * s, kTopH, sw, kSubBarH, subs.names[s], 10, s == g_sub[g_tab] ? kBg : kTab, s == g_sub[g_tab] ? kBlack : kWhite);
        Area(sw * s, kTopH, sw, kSubBarH, [s] { g_sub[g_tab] = s; });
    }
    if (!g_rdOk) {
        Text(16, kTop + 16, 500, 22, "Geen verbinding met de trein (RailDriver).", 13, true, kBlack);
    } else if (g_tab == 0) {
        switch (g_sub[0]) {
            case 0: PageTrain(); break;
            case 1: PageDoors(); break;
            case 2: PageMainReservoir(); break;
            case 3: PageHighVoltage(); break;
            case 4: PageLowVoltage(); break;
            case 5: PageBrakes(); break;
            case 6: PageTraction(); break;
            default: PageSuspension(); break;
        }
    } else if (g_tab == 1) {
        g_sub[1] == 0 ? PageEnergy() : PageTrip();
    } else if (g_tab == 2) PageFaults();
    else if (g_tab == 3) PageInstruction();
    else if (g_tab == 4) PageOperation();
    else PageControls();
    // Status line: time, the worst active fault, speed.
    Fill(0, kStatusY, kW, kStatusH, kStatus);
    if (g_rdOk) {
        char text[64];
        Clock(text, sizeof text);
        Text(10, kStatusY, 120, kStatusH, text, 11, true, kWhite);
        char worst[2] = {};
        if (int faults = ActiveFaults(worst)) {
            Fill(150, kStatusY + 4, 14, 14, worst[0] == 'A' ? kAlarm : kYellow);
            sprintf_s(text, "%d %s", faults, faults == 1 ? "storing" : "storingen");
            Text(170, kStatusY, 160, kStatusH, text, 11, true, kWhite);
        }
        sprintf_s(text, "%.0f km/h", Speed());
        Text(kW - 130, kStatusY, 120, kStatusH, text, 11, true, kWhite, DT_RIGHT);
    }
}

// --- the helper thread -----------------------------------------------------------------------

SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<uint32_t> g_front;  // newest picture (under g_lock)
volatile LONG g_version = 0;
std::vector<std::pair<float, float>> g_clicks;  // (under g_lock)
HANDLE g_wake = nullptr;
volatile LONG64 g_shown = 0;  // tick of the last frame with the display

// (tools) The named event "Local\\tscfix-cabdump" makes the helper thread draw every page and save
// it as tab<t>-sub<s>.bmp in the temp folder tscfix-cabscreen, to check the pages of a train.
void SaveBmp(const char* path) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return;
    BITMAPFILEHEADER fh{};
    BITMAPINFOHEADER ih{};
    DWORD bytes = static_cast<DWORD>(g_w) * g_h * 4;
    fh.bfType = 0x4D42, fh.bfOffBits = sizeof fh + sizeof ih, fh.bfSize = fh.bfOffBits + bytes;
    ih.biSize = sizeof ih, ih.biWidth = g_w, ih.biHeight = -g_h, ih.biPlanes = 1, ih.biBitCount = 32;
    fwrite(&fh, sizeof fh, 1, f), fwrite(&ih, sizeof ih, 1, f), fwrite(g_bits, 1, bytes, f);
    fclose(f);
}
void DumpPages() {
    char dir[MAX_PATH], path[MAX_PATH];
    GetTempPathA(MAX_PATH, dir);
    strcat_s(dir, "tscfix-cabscreen");
    CreateDirectoryA(dir, nullptr);
    int tab = g_tab, sub[6];
    memcpy(sub, g_sub, sizeof sub);
    int n = 0;
    for (g_tab = 0; g_tab < 6; ++g_tab)
        for (g_sub[g_tab] = 0; g_sub[g_tab] < kSubTabs[g_tab].n; ++g_sub[g_tab], ++n) {
            Draw();
            GdiFlush();
            sprintf_s(path, "%s\\tab%d-sub%d.bmp", dir, g_tab, g_sub[g_tab]);
            SaveBmp(path);
        }
    g_tab = tab;
    memcpy(g_sub, sub, sizeof sub);
    Log("cab screen: %d pages saved in %s", n, dir);
}

DWORD WINAPI Run(void*) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = g_w, bi.bmiHeader.biHeight = -g_h, bi.bmiHeader.biPlanes = 1, bi.bmiHeader.biBitCount = 32;
    g_dc = CreateCompatibleDC(nullptr);
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!g_dc || !bmp) {
        Log("cab screen: no drawing surface");
        return 0;
    }
    SelectObject(g_dc, bmp);
    SetBkMode(g_dc, TRANSPARENT);
    g_bits = static_cast<uint32_t*>(bits);
    HANDLE dump = CreateEventA(nullptr, FALSE, FALSE, "Local\\tscfix-cabdump");
    bool loaded = g_rd.Load();
    if (!loaded) Log("cab screen: plugins\\RailDriver64.dll not loaded; the pages show no train data");
    for (;;) {
        WaitForSingleObject(g_wake, 250);
        bool dumping = dump && WaitForSingleObject(dump, 0) == WAIT_OBJECT_0;
        if (!dumping && GetTickCount64() - static_cast<ULONGLONG>(g_shown) > 2000) continue;  // display not in view
        if (loaded) {
            if (g_rd.Refresh()) {
                g_c.Find(g_rd);
                g_rdOk = g_rd.names.size() > 3;
                const char* loco = g_rd.loco();
                Log("cab screen: %zu controls of %s; speed %d, panto %d, doors %d/%d, lights %d/%d/%d/%d, wipers %d, destination %d", g_rd.names.size(),
                    loco ? loco : "-", g_c.speedKph, g_c.panto, g_c.doorsLeft, g_c.doorsRight, g_c.cabLight, g_c.meterLight, g_c.wagonLight, g_c.headlights,
                    g_c.wipers, g_c.destination);
            }
            if (g_rdOk) WatchFaults(), Sample();
            BuildTrain();
        }
        if (dumping) DumpPages();
        std::vector<std::pair<float, float>> clicks;
        AcquireSRWLockExclusive(&g_lock);
        clicks.swap(g_clicks);
        ReleaseSRWLockExclusive(&g_lock);
        for (auto [cx, cy] : clicks) {
            float x = cx * kW, y = cy * kH;
            for (const Hit& h : g_hits)
                if (x >= h.x && x < h.x + h.w && y >= h.y && y < h.y + h.h) {
                    h.act();
                    break;
                }
            Draw();  // the next click of this batch sees the page it lands on
        }
        Draw();
        GdiFlush();
        AcquireSRWLockExclusive(&g_lock);
        memcpy(g_front.data(), g_bits, g_front.size() * 4);
        ReleaseSRWLockExclusive(&g_lock);
        InterlockedIncrement(&g_version);
    }
}

}  // namespace

void Start(int width, int height) {
    static bool started = false;
    if (started || width <= 0 || height <= 0) return;
    started = true;
    g_w = width, g_h = height, g_s = static_cast<float>(width) / kW;
    g_front.assign(static_cast<size_t>(width) * height, 0);
    g_wake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_shown = static_cast<LONG64>(GetTickCount64());
    if (HANDLE h = CreateThread(nullptr, 0, &Run, nullptr, 0, nullptr)) CloseHandle(h);
    Log("cab screen: pages of %dx%d pixels (scale %.2f)", width, height, g_s);
}

bool Take(unsigned& seen, uint8_t* dst, int pitch) {
    unsigned now = static_cast<unsigned>(g_version);
    if (now == seen || !now) return false;
    AcquireSRWLockShared(&g_lock);
    for (int y = 0; y < g_h; ++y) {
        const uint32_t* s = g_front.data() + static_cast<size_t>(y) * g_w;
        uint32_t* d = reinterpret_cast<uint32_t*>(dst + static_cast<size_t>(y) * pitch);
        for (int x = 0; x < g_w; ++x) d[x] = s[x] | 0xff000000u;
    }
    ReleaseSRWLockShared(&g_lock);
    seen = now;
    return true;
}

void Click(float x, float y) {
    AcquireSRWLockExclusive(&g_lock);
    g_clicks.emplace_back(x, y);
    ReleaseSRWLockExclusive(&g_lock);
    if (g_wake) SetEvent(g_wake);
}

void Shown() { g_shown = static_cast<LONG64>(GetTickCount64()); }

void SetUnitNumber(int number) { g_unitNumber = number; }

void SetTrain(const char (*texts)[kTrainText], const bool* flipped, const bool* motor, int count) {
    if (count > kMaxVehicles) count = kMaxVehicles;
    AcquireSRWLockExclusive(&g_trainLock);
    memcpy(g_trainTexts, texts, sizeof(g_trainTexts[0]) * count);
    memcpy(g_trainMotor, motor, sizeof(bool) * count);
    memcpy(g_trainFlipped, flipped, sizeof(bool) * count);
    g_trainCount = count;
    ReleaseSRWLockExclusive(&g_trainLock);
}

}  // namespace tscfix::cabpages
