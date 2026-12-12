// SHRED A BILLION (Steam 5472080, Unity 6000.0 IL2CPP, metadata v31) game logic.
//
// Names come from global-metadata.dat (see the project note). The game keeps every manager in
// Game.Core.Services.Map, a static Dictionary<Type, object>; we walk it each frame and pick the
// services by class:
//   Game.Progression.EconomyService    _dollars/_lifetime/_total (double); TrySpend(cost), CanAfford(cost), Refund(amount)
//   Game.Progression.LevelService      _level, _xp; AddLevels(n), AddXp(xp)
//   Game.Progression.PrestigeService   _goldBars; AddGoldBars, get_Upgrades, Level(id), IsMaxed(id), Buy(id)
//   Game.Progression.ProficiencyService _points; AddPoints, get_Nodes, Rank(id), Learn(id)
//   Game.Progression.UpgradeService    _byId (id -> UpgradeDef); Level(id), Cost(id), IsMaxed(id), BuyMax(id), Buy(id)
//   Game.Progression.StatService       _values (indexed by Game.Core.StatId), Get(stat), _dirty
//   Game.Tools.ToolService             RefreshStats(), RefreshAbilityNumbers()
//   Game.Player.PlayerController       Flying/Noclip properties, jetFuel {Fuel, Max}, Teleport(pos, rot), OnStatsChanged()
//   Game.Live.BoostService             Activate(kind, duration, power), IsActive(kind), static Def(kind)
//   Game.Input.InputService            SetGameplayEnabled(bool) (blocks game input while the menu is open)
//   Game.Achievements.AchievementService MarkCheated(), OnDevCheat() (blocked while "keep achievements" is on)
// Main-thread tick: UIManager.Update (always alive), plus StatService.LateUpdate / ToolService.Update as backups.
#include "game.h"
#include "log.h"
#include <Windows.h>
#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <mutex>

namespace
{
    struct Quat { float x, y, z, w; };

    // ---------------------------------------------------------------- method handles
    struct M
    {
        void* mi = nullptr;
        void* fn = nullptr;
        bool  isStatic = false;
        explicit operator bool() const { return fn != nullptr; }
    };

    M GetM(void* klass, const char* name, int argc, bool required = true)
    {
        M m;
        m.mi = klass ? il2::Method(klass, name, argc) : nullptr;
        if (m.mi)
        {
            m.fn = il2::Ptr(m.mi);
            m.isStatic = il2::IsStatic(m.mi);
        }
        if (!m.fn && required)
            logs::Write("missing method %s.%s(%d args)", il2::ClassName(klass), name, argc);
        return m;
    }

    // Direct call of an il2cpp method body (instance: this first; always MethodInfo* last).
    template <typename R, typename... A> R Call(const M& m, void* obj, A... a)
    {
        if (m.isStatic) return reinterpret_cast<R (*)(A..., void*)>(m.fn)(a..., m.mi);
        return reinterpret_cast<R (*)(void*, A..., void*)>(m.fn)(obj, a..., m.mi);
    }

    inline void* KlassOf(void* obj) { return obj ? *reinterpret_cast<void**>(obj) : nullptr; }

    // Storage for one runtime_invoke argument of a numeric / enum / bool type.
    struct NumArg
    {
        union { double d; float f; int64_t l; int32_t i; uint8_t b; } u{};
        void Set(int type, double v)
        {
            switch (type)
            {
            case il2::T_R4: u.f = (float)v; break;
            case il2::T_R8: u.d = v; break;
            case il2::T_I8: case il2::T_U8: u.l = (int64_t)std::llround(std::clamp(v, -9.2e18, 9.2e18)); break;
            case il2::T_BOOLEAN: u.l = 0; u.b = v != 0.0; break;
            default:   // ints, enums (VALUETYPE)
                u.l = 0; u.i = (int32_t)std::lround(std::clamp(v, -2147483648.0, 2147483647.0)); break;
            }
        }
    };

    double UnboxNum(void* boxed, int type)
    {
        if (!boxed) return 0;
        switch (type)
        {
        case il2::T_R8: return il2::Unbox<double>(boxed);
        case il2::T_R4: return il2::Unbox<float>(boxed);
        case il2::T_I8: return (double)il2::Unbox<int64_t>(boxed);
        case il2::T_BOOLEAN: return il2::Unbox<uint8_t>(boxed) ? 1.0 : 0.0;
        case il2::T_I4: case il2::T_U4: case il2::T_VALUETYPE: return il2::Unbox<int32_t>(boxed);
        default: return 0;
        }
    }

    // runtime_invoke with numeric arguments converted to each parameter's real type.
    double InvokeN(const M& m, void* obj, std::initializer_list<double> args = {}, bool* ok = nullptr)
    {
        if (ok) *ok = false;
        if (!m.mi) return 0;
        NumArg a[6];
        void* p[6] = {};
        int i = 0;
        for (double v : args)
        {
            if (i >= 6) break;
            a[i].Set(il2::ParamTypeEnum(m.mi, i), v);
            p[i] = &a[i].u;
            ++i;
        }
        void* r = il2::Invoke(m.mi, obj, i ? p : nullptr, ok);
        return UnboxNum(r, il2::ReturnTypeEnum(m.mi));
    }

    // runtime_invoke with one reference argument (e.g. a System.String id).
    double InvokeRef(const M& m, void* obj, void* ref, bool* ok = nullptr)
    {
        if (ok) *ok = false;
        if (!m.mi) return 0;
        void* p[1] = { ref };
        void* r = il2::Invoke(m.mi, obj, p, ok);
        return UnboxNum(r, il2::ReturnTypeEnum(m.mi));
    }

    double ReadNumber(void* obj, int off, int type)
    {
        if (!obj || off < 0) return 0;
        char* p = static_cast<char*>(obj) + off;
        switch (type)
        {
        case il2::T_R8: return *reinterpret_cast<double*>(p);
        case il2::T_R4: return *reinterpret_cast<float*>(p);
        case il2::T_I8: return (double)*reinterpret_cast<int64_t*>(p);
        case il2::T_I4: case il2::T_VALUETYPE: return *reinterpret_cast<int32_t*>(p);
        case il2::T_U4: return *reinterpret_cast<uint32_t*>(p);
        default: return 0;
        }
    }

    void WriteNumber(void* obj, int off, int type, double v)
    {
        if (!obj || off < 0) return;
        char* p = static_cast<char*>(obj) + off;
        switch (type)
        {
        case il2::T_R8: *reinterpret_cast<double*>(p) = v; break;
        case il2::T_R4: *reinterpret_cast<float*>(p) = (float)v; break;
        case il2::T_I8: *reinterpret_cast<int64_t*>(p) = (int64_t)v; break;
        case il2::T_I4: case il2::T_U4: *reinterpret_cast<int32_t*>(p) = (int32_t)std::clamp(v, -2147483648.0, 2147483647.0); break;
        default: break;
        }
    }

    struct NumField { int off = -1; int type = 0; };

    // ---------------------------------------------------------------- resolved runtime info
    struct
    {
        void* services = nullptr;
        void* economy = nullptr; void* level = nullptr; void* prestige = nullptr; void* prof = nullptr;
        void* upgrades = nullptr; void* stat = nullptr; void* tools = nullptr; void* player = nullptr;
        void* boost = nullptr; void* income = nullptr; void* save = nullptr; void* input = nullptr;
        void* ach = nullptr; void* ui = nullptr; void* devFlags = nullptr; void* loc = nullptr;
        void* statId = nullptr; void* boostKind = nullptr;
        void* upDef = nullptr; void* profNode = nullptr; void* prestDef = nullptr; void* boostDef = nullptr;
        void* time = nullptr; void* cursor = nullptr; void* component = nullptr; void* transform = nullptr;
    } K;

    struct
    {
        NumField dollars, lifetime, total, level, xp, goldBars, points;
        int statValues = -1, statDirty = -1; int statDirtyType = 0;
        int upById = -1;
        int defId = -1, defName = -1, defCat = -1, defMax = -1; int defCatType = 0;
        int nodeId = -1, nodeMax = -1;
        int pdefId = -1, pdefMax = -1; int pdefIdType = 0;
        int bdefPower = -1; int bdefPowerType = 0;
        int jetFuel = -1, jetOwned = -1;
    } O;

    struct
    {
        M uiUpdate, uiApplyCursor, uiInstance, statLateUpdate, toolsUpdate, playerApplyCursor;
        M trySpend, canAfford, refund, addMoney;
        M addLevels, addXp, addGold, addPoints;
        M statGet;
        M toolsRefresh, toolsRefreshAbil, playerStatsChanged;
        M upLevel, upCost, upIsMaxed, upBuyMax, upBuy, upAll;
        M profNodes, profRank, profLearn;
        M prUpgrades, prLevel, prIsMaxed, prBuy;
        M boostActivate, boostIsActive, boostDef;
        M getFlying, setFlying, getNoclip, setNoclip, getPos, teleport;
        M setGameplay, getGameplay;
        M markCheated, onDevCheat;
        M setSuperBucket, getSuperBucket;
        M saveSave;
        M dps;
        M locT;
        M timeGet, timeSet, frameCount, setLock, setVisible, getTransform, getRotation;
    } F;

    std::vector<game::StatInfo> g_statList;
    std::vector<std::string> g_boostKinds;
    std::vector<std::pair<std::string, int>> g_catNames;
    std::vector<game::Waypoint> g_waypoints;   // main thread only
    std::string g_status, g_lastStatus;
    uint32_t g_statusId = 0;

    // ---------------------------------------------------------------- shared state
    game::Settings g_cfg;
    std::mutex g_snapMutex;
    game::Snapshot g_snap;
    std::mutex g_cmdMutex;
    std::vector<std::function<void()>> g_cmds;
    std::atomic<bool> g_ready{ false };
    std::atomic<bool> g_forceFree{ false };   // set during Max All so purchases go through for free

    // live services (main thread)
    struct Svc
    {
        void *economy, *level, *prestige, *prof, *upgrades, *stat, *tools, *player, *boost, *income, *save, *input, *ach;
    } S{};

    // ---------------------------------------------------------------- stat overrides
    using game::kMaxStat;
    bool g_statDouble = true;            // StatService.Get returns double (else float)
    bool g_arrayWrite = true;            // _values matches Get(), so writing the array is safe
    bool g_arrayChecked = false;
    std::atomic<int> g_ovMode[kMaxStat];  // 0 off, 1 set, 2 multiply
    double g_ovVal[kMaxStat];
    struct Saved { bool valid = false; double base = 0, written = 0; };
    Saved g_saved[kMaxStat];
    struct StatIds
    {
        int MoveSpeed = -1, JumpHeight = -1, ReachDistance = -1, HandCarry = -1, HandPickupRate = -1, BagCapacity = -1,
            BucketPickupRate = -1, ShovelRadius = -1, ShovelItems = -1, ShovelCooldown = -1, VacuumRate = -1, VacuumRange = -1,
            VacuumAngle = -1, MagnetPulseCooldown = -1, MoneyMultiplier = -1, CritChance = -1, LuckyChance = -1, ShredderSpeed = -1,
            XpMultiplier = -1, BoostDuration = -1, BoostInterval = -1, JetpackFuel = -1, JetpackRefuel = -1, HandGrab = -1,
            DepositSpeed = -1, ArmfulCooldown = -1, HeaveCooldown = -1, PoundCooldown = -1, TwisterCooldown = -1, RallyCooldown = -1,
            DepositReach = -1, ShovelWindup = -1, VacuumSpinUp = -1, OrbLifetime = -1, OrbReach = -1;
    } SID;

    uint64_t g_frame = 0;
    int g_lastUnityFrame = -1;
    uint64_t g_cfgHash = 0;
    double g_refreshAt = 0;       // GetTickCount64 ms when consumers should re-read stats (0 = none pending)
    void* g_lastStatSvc = nullptr;
    bool g_flyWas = false, g_noclipWas = false, g_timeWas = false, g_superBucketWas = false;
    bool g_weDisabledInput = false, g_menuWasOpen = false;

    // ---------------------------------------------------------------- hooks
    using Void_t = void (*)(void*, void*);
    Void_t oUiUpdate = nullptr, oStatLate = nullptr, oToolsUpdate = nullptr;
    Void_t oUiApplyCursor = nullptr, oPlayerApplyCursor = nullptr;
    Void_t oMarkCheated = nullptr, oOnDevCheat = nullptr;
    using SpendD_t = bool (*)(void*, double, void*);
    SpendD_t oTrySpend = nullptr, oCanAfford = nullptr;
    using GetD_t = double (*)(void*, int, void*);
    using GetF_t = float (*)(void*, int, void*);
    GetD_t oGetD = nullptr;
    GetF_t oGetF = nullptr;

    void MainThreadTick();

    void TickOnce()
    {
        // Several hooks call in here; run once per Unity frame.
        int fc = F.frameCount ? Call<int>(F.frameCount, nullptr) : -2;
        if (fc != -2 && fc == g_lastUnityFrame) return;
        g_lastUnityFrame = fc;
        __try { MainThreadTick(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { logs::Write("main tick: exception 0x%08lX (skipped this frame)", GetExceptionCode()); }
    }

    void hkUiUpdate(void* self, void* mi)
    {
        oUiUpdate(self, mi);
        if (KlassOf(self) == K.ui) TickOnce();
    }
    void hkStatLate(void* self, void* mi)
    {
        oStatLate(self, mi);
        if (KlassOf(self) == K.stat) TickOnce();
    }
    void hkToolsUpdate(void* self, void* mi)
    {
        oToolsUpdate(self, mi);
        if (KlassOf(self) == K.tools) TickOnce();
    }

    void FreeCursor()
    {
        if (F.setLock) Call<void>(F.setLock, nullptr, 0);         // CursorLockMode.None
        if (F.setVisible) Call<void>(F.setVisible, nullptr, true);
    }
    void hkUiApplyCursor(void* self, void* mi)
    {
        if (g_cfg.menuOpen && KlassOf(self) == K.ui) { FreeCursor(); return; }
        oUiApplyCursor(self, mi);
    }
    void hkPlayerApplyCursor(void* self, void* mi)
    {
        if (g_cfg.menuOpen && KlassOf(self) == K.player) { FreeCursor(); return; }
        oPlayerApplyCursor(self, mi);
    }

    void hkMarkCheated(void* self, void* mi)
    {
        if (g_cfg.guardAchievements && KlassOf(self) == K.ach) return;
        oMarkCheated(self, mi);
    }
    void hkOnDevCheat(void* self, void* mi)
    {
        if (g_cfg.guardAchievements && KlassOf(self) == K.ach) return;
        oOnDevCheat(self, mi);
    }

    bool FreeNow() { return g_cfg.freeBuy || g_forceFree.load(); }
    bool hkTrySpend(void* self, double cost, void* mi)
    {
        if (FreeNow() && KlassOf(self) == K.economy && cost >= 0) return true;   // "spent" without taking money
        return oTrySpend(self, cost, mi);
    }
    bool hkCanAfford(void* self, double cost, void* mi)
    {
        if (FreeNow() && KlassOf(self) == K.economy) return true;
        return oCanAfford(self, cost, mi);
    }

    // Override for one stat given the game's own value.
    double OverrideOf(int id, double orig)
    {
        int mode = g_ovMode[id].load(std::memory_order_relaxed);
        if (mode == game::ModeSet) return g_ovVal[id];
        if (mode != game::ModeMul) return orig;
        const Saved& s = g_saved[id];
        // When we wrote the array, Get() returns our value: multiply the saved base instead.
        double base = (s.valid && std::fabs(orig - s.written) <= std::fabs(s.written) * 1e-6 + 1e-9) ? s.base : orig;
        return base * g_ovVal[id];
    }
    double hkGetD(void* self, int id, void* mi)
    {
        double v = oGetD(self, id, mi);
        if (id >= 0 && id < kMaxStat && g_ovMode[id].load(std::memory_order_relaxed) && KlassOf(self) == K.stat) return OverrideOf(id, v);
        return v;
    }
    float hkGetF(void* self, int id, void* mi)
    {
        float v = oGetF(self, id, mi);
        if (id >= 0 && id < kMaxStat && g_ovMode[id].load(std::memory_order_relaxed) && KlassOf(self) == K.stat) return (float)OverrideOf(id, v);
        return v;
    }
    double RawStat(void* svc, int id)   // the game's value without our Get override
    {
        if (!svc) return 0;
        if (g_statDouble) return oGetD ? oGetD(svc, id, F.statGet.mi) : Call<double>(F.statGet, svc, id);
        return oGetF ? oGetF(svc, id, F.statGet.mi) : Call<float>(F.statGet, svc, id);
    }

    template <typename T> bool Hook(const M& m, T detour, T* original, const char* what)
    {
        if (!m.fn) { logs::Write("hook %s: method not found", what); return false; }
        MH_STATUS s = MH_CreateHook(m.fn, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
        if (s == MH_OK) s = MH_EnableHook(m.fn);
        logs::Write("hook %s @ %p: %s", what, m.fn, MH_StatusToString(s));
        return s == MH_OK;
    }

    // ---------------------------------------------------------------- collections
    // System.Collections.Generic.Dictionary entries: {int hash, int next, key, value}, 24 bytes for 8-byte key/value.
    std::vector<std::pair<void*, void*>> DictEntries(void* dict)
    {
        std::vector<std::pair<void*, void*>> out;
        void* k = il2::ObjClass(dict);
        if (!k) return out;
        int eo = il2::FieldOffset(k, "_entries"), co = il2::FieldOffset(k, "_count");
        if (eo < 0 || co < 0) return out;
        void* arr = il2::Get<void*>(dict, eo);
        int n = il2::Get<int>(dict, co);
        if (!arr || n <= 0 || n > 100000 || (uint64_t)n > il2::ArrayLength(arr)) return out;
        char* data = il2::ArrayData<char>(arr);
        for (int i = 0; i < n; ++i)
        {
            char* e = data + (size_t)i * 24;
            if (*reinterpret_cast<int*>(e) < 0) continue;   // free slot
            out.emplace_back(*reinterpret_cast<void**>(e + 8), *reinterpret_cast<void**>(e + 16));
        }
        return out;
    }

    // Elements of an array, List<T>, ReadOnlyCollection<T> or Dictionary<,> (values) of references.
    std::vector<void*> Items(void* coll, int depth = 0)
    {
        std::vector<void*> out;
        void* k = il2::ObjClass(coll);
        if (!k || depth > 2) return out;
        const char* name = il2::ClassName(k);
        size_t len = strlen(name);
        if (len > 2 && strcmp(name + len - 2, "[]") == 0)
        {
            uint64_t n = il2::ArrayLength(coll);
            if (n > 100000) return out;
            void** d = il2::ArrayData<void*>(coll);
            for (uint64_t i = 0; i < n; ++i) if (d[i]) out.push_back(d[i]);
            return out;
        }
        int io = il2::FieldOffset(k, "_items"), so = il2::FieldOffset(k, "_size");
        if (io >= 0 && so >= 0)
        {
            void* arr = il2::Get<void*>(coll, io);
            int n = il2::Get<int>(coll, so);
            if (!arr || n < 0 || (uint64_t)n > il2::ArrayLength(arr)) return out;
            void** d = il2::ArrayData<void*>(arr);
            for (int i = 0; i < n; ++i) if (d[i]) out.push_back(d[i]);
            return out;
        }
        if (il2::FieldOffset(k, "_entries") >= 0)
        {
            for (auto& [key, val] : DictEntries(coll)) if (val) out.push_back(val);
            return out;
        }
        for (const char* inner : { "list", "m_list", "_list" })
        {
            int lo = il2::FieldOffset(k, inner);
            if (lo >= 0) return Items(il2::Get<void*>(coll, lo), depth + 1);
        }
        return out;
    }

    // ---------------------------------------------------------------- services
    void FindServices()
    {
        S = Svc{};
        void* map = nullptr;
        if (!K.services || !il2::StaticGet(K.services, "Map", &map) || !map) return;
        for (auto& [key, val] : DictEntries(map))
        {
            void* c = KlassOf(val);
            if (!c) continue;
            if (c == K.economy) S.economy = val;
            else if (c == K.level) S.level = val;
            else if (c == K.prestige) S.prestige = val;
            else if (c == K.prof) S.prof = val;
            else if (c == K.upgrades) S.upgrades = val;
            else if (c == K.stat) S.stat = val;
            else if (c == K.tools) S.tools = val;
            else if (c == K.player) S.player = val;
            else if (c == K.boost) S.boost = val;
            else if (c == K.income) S.income = val;
            else if (c == K.save) S.save = val;
            else if (c == K.input) S.input = val;
            else if (c == K.ach) S.ach = val;
        }
    }

    // ---------------------------------------------------------------- money
    double Dollars() { return ReadNumber(S.economy, O.dollars.off, O.dollars.type); }

    bool SetDollars(double target)
    {
        if (!S.economy) { g_status = "Load a save first"; return false; }
        target = std::max(0.0, target);
        double cur = Dollars();
        double delta = target - cur;
        bool ok = false;
        // Through the game's own methods first so the HUD and the save hear about it.
        if (delta > 0 && F.refund) InvokeN(F.refund, S.economy, { delta }, &ok);
        else if (delta < 0 && oTrySpend) ok = oTrySpend(S.economy, -delta, F.trySpend.mi);   // original, not our free hook
        else if (delta < 0 && F.trySpend) InvokeN(F.trySpend, S.economy, { -delta }, &ok);
        if (std::fabs(Dollars() - target) > std::max(1.0, std::fabs(target) * 1e-9))
            WriteNumber(S.economy, O.dollars.off, O.dollars.type, target);   // fallback: plain write
        return true;
    }

    // ---------------------------------------------------------------- stats
    template <typename T> void ApplyStatT(T* arr, int len, int id, int mode, double value)
    {
        Saved& s = g_saved[id];
        if (!arr || id >= len || !g_arrayWrite)
        {
            s.valid = false;
            return;
        }
        if (mode)
        {
            double cur = (double)arr[id];
            bool ours = s.valid && cur == s.written;
            if (!ours) { s.base = cur; s.valid = true; }   // first time, or the game recomputed
            double want = mode == game::ModeSet ? value : s.base * value;
            T w = (T)want;
            if (arr[id] != w)
            {
                arr[id] = w;
                g_refreshAt = (double)GetTickCount64() + 150;
            }
            s.written = (double)arr[id];
        }
        else if (s.valid)
        {
            if ((double)arr[id] == s.written) arr[id] = (T)s.base;   // put the game's value back
            s.valid = false;
            g_refreshAt = (double)GetTickCount64() + 150;
        }
    }

    void* StatArray(int* len)
    {
        *len = 0;
        void* arr = S.stat ? il2::Get<void*>(S.stat, O.statValues) : nullptr;
        if (!arr) return nullptr;
        *len = (int)std::min<uint64_t>(il2::ArrayLength(arr), kMaxStat);
        return arr;
    }

    void CheckArrayMatches(void* arrObj, int len)
    {
        if (g_arrayChecked || !arrObj || len <= 0) return;
        g_arrayChecked = true;
        int same = 0, tested = 0;
        for (int id = 0; id < len && tested < 12; ++id)
        {
            if (g_ovMode[id]) continue;
            double a = g_statDouble ? il2::ArrayData<double>(arrObj)[id] : il2::ArrayData<float>(arrObj)[id];
            double g = RawStat(S.stat, id);
            ++tested;
            if (std::fabs(a - g) <= std::fabs(a) * 1e-5 + 1e-6) ++same;
        }
        g_arrayWrite = tested > 0 && same == tested;
        logs::Write("StatService._values vs Get(): %d/%d match -> %s", same, tested,
                    g_arrayWrite ? "writing the array + Get hook" : "Get hook only");
    }

    void ApplyStats()
    {
        const game::Settings& c = g_cfg;
        static int mode[kMaxStat];
        static double val[kMaxStat];
        for (int i = 0; i < kMaxStat; ++i) { mode[i] = c.statMode[i]; val[i] = c.statVal[i]; }
        auto set = [&](int id, bool on, double v) { if (on && id >= 0 && id < kMaxStat) { mode[id] = game::ModeSet; val[id] = v; } };
        auto mul = [&](int id, bool on, double v) { if (on && id >= 0 && id < kMaxStat) { mode[id] = game::ModeMul; val[id] = v; } };

        set(SID.BagCapacity, c.infBag, 1e12);
        mul(SID.VacuumRate, c.superVac, c.vacMul);
        mul(SID.VacuumRange, c.superVac, 2.5);
        mul(SID.VacuumAngle, c.superVac, 1.6);
        mul(SID.VacuumSpinUp, c.superVac, 0.5);
        for (int id : { SID.ArmfulCooldown, SID.HeaveCooldown, SID.PoundCooldown, SID.TwisterCooldown, SID.RallyCooldown, SID.MagnetPulseCooldown })
            mul(id, c.noCooldown, 0.01);   // not 0: the HUD divides by the cooldown
        mul(SID.ShovelRadius, c.bigShovel, c.shovelMul);
        mul(SID.ShovelItems, c.bigShovel, c.shovelMul);
        mul(SID.ShovelCooldown, c.bigShovel, 0.25);
        mul(SID.ShovelWindup, c.bigShovel, 0.25);
        mul(SID.HandPickupRate, c.fastHands, c.handMul);
        mul(SID.HandCarry, c.fastHands, c.handMul);
        mul(SID.BucketPickupRate, c.fastHands, c.handMul);
        mul(SID.DepositSpeed, c.fastHands, c.handMul);
        mul(SID.ReachDistance, c.longReach, c.reachMul);
        mul(SID.DepositReach, c.longReach, c.reachMul);
        mul(SID.OrbReach, c.longReach, c.reachMul);
        mul(SID.ShredderSpeed, c.fastShredder, c.shredderMul);
        mul(SID.MoneyMultiplier, c.moneyMul, c.moneyMulVal);
        mul(SID.XpMultiplier, c.xpMul, c.xpMulVal);
        set(SID.CritChance, c.alwaysCrit, 1.0);
        set(SID.LuckyChance, c.alwaysLucky, 1.0);
        mul(SID.MoveSpeed, c.speedOn, c.speedMul);
        mul(SID.JumpHeight, c.jumpOn, c.jumpMul);
        mul(SID.JetpackFuel, c.infJet, 50.0);
        mul(SID.JetpackRefuel, c.infJet, 50.0);
        mul(SID.BoostDuration, c.longBoosts, c.boostDurMul);
        mul(SID.BoostInterval, c.moreOrbs, 0.1);
        mul(SID.OrbLifetime, c.moreOrbs, 4.0);

        // config change -> consumers must re-read
        uint64_t h = 1469598103934665603ull;
        for (int i = 0; i < kMaxStat; ++i)
        {
            uint64_t bits = 0;
            memcpy(&bits, &val[i], sizeof(bits));
            h = (h ^ (uint64_t)mode[i]) * 1099511628211ull;
            h = (h ^ (mode[i] ? bits : 0)) * 1099511628211ull;
        }
        if (h != g_cfgHash) { g_cfgHash = h; g_refreshAt = (double)GetTickCount64() + 200; }

        int len = 0;
        void* arr = StatArray(&len);
        CheckArrayMatches(arr, len);
        for (int i = 0; i < kMaxStat; ++i)
        {
            g_ovVal[i] = val[i];
            g_ovMode[i].store(mode[i], std::memory_order_relaxed);
            if (g_statDouble) ApplyStatT<double>(arr ? il2::ArrayData<double>(arr) : nullptr, len, i, mode[i], val[i]);
            else ApplyStatT<float>(arr ? il2::ArrayData<float>(arr) : nullptr, len, i, mode[i], val[i]);
        }
    }

    // Ask the systems that cache stats to read them again (debounced).
    void RefreshConsumers()
    {
        if (g_refreshAt <= 0 || (double)GetTickCount64() < g_refreshAt) return;
        g_refreshAt = 0;
        // Let the stat service recompute and raise its own Changed event (HUD etc.); our tick re-applies on top.
        if (S.stat && O.statDirty >= 0 && O.statDirtyType == il2::T_BOOLEAN)
            *reinterpret_cast<bool*>(static_cast<char*>(S.stat) + O.statDirty) = true;
        if (S.tools && F.toolsRefresh) InvokeN(F.toolsRefresh, S.tools);
        if (S.tools && F.toolsRefreshAbil) InvokeN(F.toolsRefreshAbil, S.tools);
        if (S.player && F.playerStatsChanged) InvokeN(F.playerStatsChanged, S.player);
    }

    double StatBase(int id)
    {
        if (id >= 0 && id < kMaxStat && g_saved[id].valid) return g_saved[id].base;
        return RawStat(S.stat, id);
    }

    // ---------------------------------------------------------------- upgrades
    struct UpCache { void* def; void* idStr; std::string name, id, catName; int category, maxLevel; };
    std::vector<UpCache> g_upCache;
    void* g_upCacheSvc = nullptr;
    std::vector<game::Upgrade> g_upSnap;
    uint64_t g_upSnapFrame = 0;

    std::string Prettify(const std::string& id)
    {
        std::string out;
        bool up = true;
        for (char ch : id)
        {
            if (ch == '_' || ch == '-' || ch == '.') { out += ' '; up = true; continue; }
            out += up ? (char)toupper((unsigned char)ch) : ch;
            up = false;
        }
        return out;
    }

    std::string Localize(void* keyStr, const std::string& fallback)
    {
        if (!keyStr || !F.locT) return fallback;
        void* p[2] = { keyStr, keyStr };
        bool ok = false;
        void* r = il2::Invoke(F.locT.mi, nullptr, p, &ok);
        std::string s = ok ? il2::Utf8(r) : std::string();
        if (s.empty() || s == il2::Utf8(keyStr)) return fallback;
        return s;
    }

    void RefreshUpgradeCache()
    {
        if (S.upgrades == g_upCacheSvc && !g_upCache.empty()) return;
        g_upCache.clear();
        g_upCacheSvc = S.upgrades;
        if (!S.upgrades) return;
        std::vector<void*> defs;
        if (O.upById >= 0) defs = Items(il2::Get<void*>(S.upgrades, O.upById));
        if (defs.empty() && F.upAll)
        {
            bool ok = false;
            void* all = il2::Invoke(F.upAll.mi, S.upgrades, nullptr, &ok);
            if (ok) defs = Items(all);
        }
        for (void* d : defs)
        {
            if (KlassOf(d) != K.upDef) continue;
            UpCache c{};
            c.def = d;
            c.idStr = il2::Get<void*>(d, O.defId);
            if (!c.idStr) continue;
            c.id = il2::Utf8(c.idStr);
            c.name = Localize(il2::Get<void*>(d, O.defName), Prettify(c.id));
            if (O.defCatType == il2::T_STRING)
            {
                // category is a plain string in this build: number them in order of first appearance
                c.catName = il2::Utf8(il2::Get<void*>(d, O.defCat));
                if (c.catName.empty()) c.catName = "Other";
                c.category = -1;
                for (auto& [n, v] : g_catNames) if (n == c.catName) c.category = v;
                if (c.category < 0) { c.category = (int)g_catNames.size(); g_catNames.emplace_back(c.catName, c.category); }
            }
            else
            {
                c.category = O.defCat >= 0 ? (int)ReadNumber(d, O.defCat, il2::T_I4) : 0;
                c.catName = "Other";
                for (auto& [n, v] : g_catNames) if (v == c.category) c.catName = n;
            }
            c.catName = Prettify(c.catName);
            c.maxLevel = il2::Get<int>(d, O.defMax);
            g_upCache.push_back(std::move(c));
        }
        std::sort(g_upCache.begin(), g_upCache.end(), [](const UpCache& a, const UpCache& b) {
            return a.category != b.category ? a.category < b.category : a.name < b.name;
        });
        logs::Write("upgrades: %zu defs cached", g_upCache.size());
    }

    int UpLevel(const UpCache& c) { return F.upLevel ? (int)InvokeRef(F.upLevel, S.upgrades, c.idStr) : 0; }

    // Buys every level of one upgrade through the game's own code (free while g_forceFree is on).
    int BuyUp(const UpCache& c, bool max)
    {
        int before = UpLevel(c);
        if (before >= c.maxLevel && c.maxLevel > 0) return 0;
        const M& m = (max && F.upBuyMax) ? F.upBuyMax : F.upBuy;
        if (!m) return 0;
        int guard = max ? 4 : 1;
        for (int i = 0; i < guard; ++i)
        {
            bool ok = false;
            InvokeRef(m, S.upgrades, c.idStr, &ok);
            if (!ok) break;
            if (!max || UpLevel(c) >= c.maxLevel) break;
        }
        // BuyMax may stop at a guard: fall back to single buys.
        if (max && F.upBuy && c.maxLevel > 0)
            for (int i = 0; i < 400 && UpLevel(c) < c.maxLevel; ++i)
            {
                int lv = UpLevel(c);
                bool ok = false;
                InvokeRef(F.upBuy, S.upgrades, c.idStr, &ok);
                if (!ok || UpLevel(c) == lv) break;
            }
        return UpLevel(c) - before;
    }

    // ---------------------------------------------------------------- player
    bool PlayerPos(Vec3* out)
    {
        if (!S.player || !F.getPos) return false;
        bool ok = false;
        void* r = il2::Invoke(F.getPos.mi, S.player, nullptr, &ok);
        if (!ok || !r) return false;
        *out = il2::Unbox<Vec3>(r);
        return true;
    }

    bool Teleport(Vec3 pos)
    {
        if (!S.player || !F.teleport) { g_status = "No player to teleport"; return false; }
        bool ok = false;
        Quat rot{ 0, 0, 0, 1 };
        void* p[2] = { &pos, &rot };
        if (il2::ParamTypeEnum(F.teleport.mi, 1) == il2::T_VALUETYPE && F.getTransform && F.getRotation)
        {
            if (void* tr = Call<void*>(F.getTransform, S.player))
            {
                bool rok = false;
                void* r = il2::Invoke(F.getRotation.mi, tr, nullptr, &rok);
                if (rok && r) rot = il2::Unbox<Quat>(r);
            }
        }
        il2::Invoke(F.teleport.mi, S.player, p, &ok);
        char buf[128];
        snprintf(buf, sizeof(buf), ok ? "Teleported to %.1f %.1f %.1f" : "Teleport failed", pos.x, pos.y, pos.z);
        g_status = buf;
        return ok;
    }

    bool GetBoolProp(const M& m, void* obj) { return m && obj && InvokeN(m, obj) != 0.0; }
    void SetBoolProp(const M& m, void* obj, bool v) { if (m && obj) InvokeN(m, obj, { v ? 1.0 : 0.0 }); }

    void UpdatePlayer()
    {
        const game::Settings& c = g_cfg;
        if (S.player)
        {
            if (c.fly) { if (!GetBoolProp(F.getFlying, S.player)) SetBoolProp(F.setFlying, S.player, true); }
            else if (g_flyWas) SetBoolProp(F.setFlying, S.player, false);
            if (c.noclip) { if (!GetBoolProp(F.getNoclip, S.player)) SetBoolProp(F.setNoclip, S.player, true); }
            else if (g_noclipWas) SetBoolProp(F.setNoclip, S.player, false);

            if (c.infJet && O.jetFuel >= 0)
            {
                float* fuel = reinterpret_cast<float*>(static_cast<char*>(S.player) + O.jetFuel);
                if (fuel[1] > 0.f && fuel[1] < 1e7f && fuel[0] < fuel[1]) fuel[0] = fuel[1];   // {Fuel, Max}
            }
        }
        g_flyWas = c.fly;
        g_noclipWas = c.noclip;

        if (F.setSuperBucket && c.superBucket != g_superBucketWas)
        {
            InvokeN(F.setSuperBucket, nullptr, { c.superBucket ? 1.0 : 0.0 });
            g_superBucketWas = c.superBucket;
        }
    }

    // ---------------------------------------------------------------- menu input
    void UpdateMenuInput()
    {
        const bool open = g_cfg.menuOpen;
        if (open)
        {
            FreeCursor();
            if (S.input && F.getGameplay && F.setGameplay && GetBoolProp(F.getGameplay, S.input))
            {
                SetBoolProp(F.setGameplay, S.input, false);
                g_weDisabledInput = true;
            }
        }
        else if (g_menuWasOpen)
        {
            if (g_weDisabledInput && S.input && F.setGameplay) SetBoolProp(F.setGameplay, S.input, true);
            g_weDisabledInput = false;
            // Let the game put its own cursor state back.
            void* ui = F.uiInstance ? Call<void*>(F.uiInstance, nullptr) : nullptr;
            if (ui && KlassOf(ui) == K.ui && F.uiApplyCursor) InvokeN(F.uiApplyCursor, ui);
            if (S.player && F.playerApplyCursor) InvokeN(F.playerApplyCursor, S.player);
        }
        g_menuWasOpen = open;
    }

    // ---------------------------------------------------------------- waypoints (waypoints.txt next to trainer.log)
    std::wstring WaypointFile() { return logs::Dir() + L"waypoints.txt"; }

    void SaveWaypoints()
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, WaypointFile().c_str(), L"w") || !f) return;
        for (auto& w : g_waypoints) fprintf(f, "%s;%.3f;%.3f;%.3f\n", w.name.c_str(), w.pos.x, w.pos.y, w.pos.z);
        fclose(f);
    }

    void LoadWaypoints()
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, WaypointFile().c_str(), L"r") || !f) return;
        char line[256];
        while (fgets(line, sizeof(line), f))
        {
            char* semi = strchr(line, ';');
            if (!semi) continue;
            *semi = 0;
            game::Waypoint w;
            w.name = line;
            if (sscanf_s(semi + 1, "%f;%f;%f", &w.pos.x, &w.pos.y, &w.pos.z) == 3) g_waypoints.push_back(w);
        }
        fclose(f);
    }

    // ---------------------------------------------------------------- self-test
    // Runs once if a file named "selftest" sits next to trainer.log: logs live reads, then switches two
    // stat overrides on and off again and checks the game's values come back. Buys and saves nothing.
    void SelfTest()
    {
        static int step = 0;
        static uint64_t at = 0;
        static double bag0 = 0, vac0 = 0;
        if (step < 0 || !S.economy || !S.stat) return;
        if (step == 0)
        {
            static bool checked = false, enabled = false;
            if (!checked)
            {
                checked = true;
                enabled = GetFileAttributesW((logs::Dir() + L"selftest").c_str()) != INVALID_FILE_ATTRIBUTES;
            }
            if (!enabled) { step = -1; return; }
            at = g_frame + 120;
            step = 1;
            return;
        }
        if (g_frame < at) return;
        auto stat = [](int id) { return id >= 0 ? RawStat(S.stat, id) : -1.0; };
        auto eff = [](int id) {
            if (id < 0) return -1.0;
            return g_statDouble ? Call<double>(F.statGet, S.stat, id) : (double)Call<float>(F.statGet, S.stat, id);
        };
        if (step == 1)
        {
            Vec3 p{};
            bool pos = PlayerPos(&p);
            logs::Write("selftest: $%.2f lvl %d gold %.0f pts %d dps %.2f", Dollars(), (int)ReadNumber(S.level, O.level.off, O.level.type),
                        ReadNumber(S.prestige, O.goldBars.off, O.goldBars.type), (int)ReadNumber(S.prof, O.points.off, O.points.type),
                        (S.income && F.dps) ? InvokeN(F.dps, S.income) : -1.0);
            logs::Write("selftest: player %s %.1f %.1f %.1f, flying %d noclip %d, gameplay input %d", pos ? "at" : "NO POS", p.x, p.y, p.z,
                        (int)GetBoolProp(F.getFlying, S.player), (int)GetBoolProp(F.getNoclip, S.player), (int)GetBoolProp(F.getGameplay, S.input));
            if (S.player && O.jetFuel >= 0)
            {
                const float* f = reinterpret_cast<const float*>(static_cast<char*>(S.player) + O.jetFuel);
                logs::Write("selftest: jetFuel %.2f %.2f %.2f, owned %d", f[0], f[1], f[2], (int)il2::Get<bool>(S.player, O.jetOwned));
            }
            std::string boosts;
            for (size_t k = 0; k < g_boostKinds.size() && S.boost && F.boostIsActive; ++k)
                boosts += g_boostKinds[k] + "=" + std::to_string((int)InvokeN(F.boostIsActive, S.boost, { (double)k })) + " ";
            logs::Write("selftest: boosts %s", boosts.c_str());
            RefreshUpgradeCache();
            for (size_t i = 0; i < g_upCache.size() && i < 6; ++i)
            {
                const UpCache& c = g_upCache[i];
                logs::Write("selftest: upgrade '%s' [%s] id=%s level %d/%d cost %.2f", c.name.c_str(), c.catName.c_str(), c.id.c_str(),
                            UpLevel(c), c.maxLevel, F.upCost ? InvokeRef(F.upCost, S.upgrades, c.idStr) : -1.0);
            }
            int maxed = 0;
            for (auto& c : g_upCache) maxed += UpLevel(c) >= c.maxLevel;
            logs::Write("selftest: %zu upgrades, %d maxed, %zu categories", g_upCache.size(), maxed, g_catNames.size());
            logs::Write("selftest: stats Bag %.2f VacRate %.4f Money %.3f Move %.2f Armful cd %.2f", stat(SID.BagCapacity), stat(SID.VacuumRate),
                        stat(SID.MoneyMultiplier), stat(SID.MoveSpeed), stat(SID.ArmfulCooldown));
            bag0 = stat(SID.BagCapacity);
            vac0 = stat(SID.VacuumRate);
            g_cfg.infBag = true;
            g_cfg.superVac = true;
            at = g_frame + 60;
            step = 2;
        }
        else if (step == 2)
        {
            logs::Write("selftest: ON  -> Bag raw %.2f eff %.2f (want 1e12), VacRate raw %.4f eff %.4f (want %.4f)",
                        stat(SID.BagCapacity), eff(SID.BagCapacity), stat(SID.VacuumRate), eff(SID.VacuumRate), vac0 * g_cfg.vacMul);
            g_cfg.infBag = false;
            g_cfg.superVac = false;
            at = g_frame + 60;
            step = 3;
        }
        else if (step == 3)
        {
            double b = stat(SID.BagCapacity), v = stat(SID.VacuumRate);
            logs::Write("selftest: OFF -> Bag %.2f (was %.2f), VacRate %.4f (was %.4f): %s", b, bag0, v, vac0,
                        (std::fabs(b - bag0) < 1e-6 * std::max(1.0, bag0) && std::fabs(v - vac0) < 1e-6 * std::max(1.0, vac0)) ? "RESTORED" : "MISMATCH");
            step = -1;
        }
    }

    // ---------------------------------------------------------------- per frame
    void MainThreadTick()
    {
        ++g_frame;
        static bool s_first = true;
        if (s_first) { s_first = false; logs::Write("main thread tick running"); }

        FindServices();
        const bool inGame = S.economy != nullptr;
        static bool s_wasInGame = false;
        if (inGame != s_wasInGame)
        {
            s_wasInGame = inGame;
            if (inGame)
            {
                logs::Write("entered game: $%.2f, level %d, stat svc %p, tools %p, player %p, boost %p, input %p, ach %p",
                            Dollars(), (int)ReadNumber(S.level, O.level.off, O.level.type), S.stat, S.tools, S.player, S.boost, S.input, S.ach);
                g_refreshAt = (double)GetTickCount64() + 500;
            }
            else
            {
                logs::Write("left game");
                for (auto& s : g_saved) s.valid = false;
            }
        }
        if (S.stat != g_lastStatSvc) { g_lastStatSvc = S.stat; g_arrayChecked = false; for (auto& s : g_saved) s.valid = false; }

        std::vector<std::function<void()>> cmds;
        {
            std::lock_guard lock(g_cmdMutex);
            cmds.swap(g_cmds);
        }
        for (auto& c : cmds) c();

        SelfTest();
        if (S.stat) ApplyStats();
        RefreshConsumers();
        UpdatePlayer();
        UpdateMenuInput();

        // game speed (left alone while the game itself has paused time)
        float ts = F.timeGet ? Call<float>(F.timeGet, nullptr) : 1.f;
        if (F.timeSet)
        {
            if (g_cfg.timeOn && ts > 0.f && std::fabs(ts - g_cfg.timeScale) > 1e-3f) { Call<void>(F.timeSet, nullptr, g_cfg.timeScale); ts = g_cfg.timeScale; }
            else if (!g_cfg.timeOn && g_timeWas && ts > 0.f) { Call<void>(F.timeSet, nullptr, 1.f); ts = 1.f; }
            g_timeWas = g_cfg.timeOn;
        }

        // upgrades list (about 4x a second)
        if (S.upgrades && (g_upSnapFrame == 0 || g_frame - g_upSnapFrame > 15))
        {
            g_upSnapFrame = g_frame;
            RefreshUpgradeCache();
            g_upSnap.clear();
            for (size_t i = 0; i < g_upCache.size(); ++i)
            {
                const UpCache& c = g_upCache[i];
                game::Upgrade u;
                u.index = (int)i;
                u.name = c.name;
                u.id = c.id;
                u.category = c.category;
                u.catName = c.catName;
                u.maxLevel = c.maxLevel;
                u.level = UpLevel(c);
                u.nextCost = (u.level < u.maxLevel && F.upCost) ? InvokeRef(F.upCost, S.upgrades, c.idStr) : 0;
                g_upSnap.push_back(std::move(u));
            }
        }
        else if (!S.upgrades) { g_upSnap.clear(); g_upCache.clear(); g_upCacheSvc = nullptr; }

        // proficiency / prestige counts (twice a second)
        static int profNodes = 0, profLearned = 0, prCount = 0, prMaxed = 0;
        if (g_frame % 30 == 0)
        {
            profNodes = profLearned = prCount = prMaxed = 0;
            if (S.prof && F.profNodes && F.profRank)
            {
                bool ok = false;
                void* coll = il2::Invoke(F.profNodes.mi, S.prof, nullptr, &ok);
                for (void* n : ok ? Items(coll) : std::vector<void*>{})
                {
                    if (KlassOf(n) != K.profNode) continue;
                    void* id = il2::Get<void*>(n, O.nodeId);
                    int mx = il2::Get<int>(n, O.nodeMax);
                    if (!id) continue;
                    ++profNodes;
                    if ((int)InvokeRef(F.profRank, S.prof, id) >= mx) ++profLearned;
                }
            }
            if (S.prestige && F.prUpgrades && F.prIsMaxed && O.pdefIdType != il2::T_VALUETYPE)
            {
                bool ok = false;
                void* coll = il2::Invoke(F.prUpgrades.mi, S.prestige, nullptr, &ok);
                for (void* d : ok ? Items(coll) : std::vector<void*>{})
                {
                    if (KlassOf(d) != K.prestDef) continue;
                    void* id = il2::Get<void*>(d, O.pdefId);
                    if (!id) continue;
                    ++prCount;
                    if (InvokeRef(F.prIsMaxed, S.prestige, id) != 0.0) ++prMaxed;
                }
            }
        }

        game::Snapshot s;
        s.ready = true;
        s.inGame = inGame;
        s.dollars = Dollars();
        s.lifetime = ReadNumber(S.economy, O.lifetime.off, O.lifetime.type);
        s.total = ReadNumber(S.economy, O.total.off, O.total.type);
        s.goldBars = ReadNumber(S.prestige, O.goldBars.off, O.goldBars.type);
        s.level = (int)ReadNumber(S.level, O.level.off, O.level.type);
        s.xp = ReadNumber(S.level, O.xp.off, O.xp.type);
        s.profPoints = (int)ReadNumber(S.prof, O.points.off, O.points.type);
        s.dps = (S.income && F.dps) ? InvokeN(F.dps, S.income) : 0;

        s.playerOk = PlayerPos(&s.playerPos);
        s.flying = GetBoolProp(F.getFlying, S.player);
        s.noclip = GetBoolProp(F.getNoclip, S.player);
        if (S.player && O.jetFuel >= 0)
        {
            const float* fuel = reinterpret_cast<const float*>(static_cast<char*>(S.player) + O.jetFuel);
            s.jetFuel = fuel[0];
            s.jetMax = fuel[1];
        }
        s.jetOwned = S.player && O.jetOwned >= 0 && il2::Get<bool>(S.player, O.jetOwned);
        s.timeScale = ts;

        if (S.stat)
        {
            int len = 0;
            void* arr = StatArray(&len);
            if (arr)
            {
                s.statsOk = true;
                s.stats.resize(len);
                s.statBase.resize(len);
                for (int i = 0; i < len; ++i)
                {
                    double raw = RawStat(S.stat, i);
                    s.statBase[i] = StatBase(i);
                    s.stats[i] = g_ovMode[i] ? OverrideOf(i, raw) : raw;
                }
            }
        }

        s.upgrades = g_upSnap;
        s.profNodes = profNodes; s.profLearned = profLearned;
        s.prestigeCount = prCount; s.prestigeMaxed = prMaxed;

        if (S.boost && F.boostIsActive)
        {
            s.boostsOk = F.boostActivate.mi != nullptr;
            for (size_t k = 0; k < g_boostKinds.size(); ++k)
                s.boostActive.push_back(InvokeN(F.boostIsActive, S.boost, { (double)k }) != 0.0);
        }

        s.waypoints = g_waypoints;
        if (g_status != g_lastStatus) { g_lastStatus = g_status; ++g_statusId; }
        s.status = g_status;
        s.statusId = g_statusId;
        std::lock_guard lock(g_snapMutex);
        g_snap = std::move(s);
    }

    void Queue(std::function<void()> fn)
    {
        std::lock_guard lock(g_cmdMutex);
        g_cmds.push_back(std::move(fn));
    }

    // ---------------------------------------------------------------- resolution
    void* Need(const char* ns, const char* name)
    {
        void* k = il2::Class(ns, name);
        logs::Write("class %s.%s: %s", ns, name, k ? "ok" : "MISSING");
        return k;
    }

    int Off(void* klass, const char* field)
    {
        int o = klass ? il2::FieldOffset(klass, field) : -1;
        if (o < 0) logs::Write("missing field %s.%s", il2::ClassName(klass), field);
        return o;
    }

    NumField NumOff(void* klass, const char* field)
    {
        NumField f;
        f.off = Off(klass, field);
        f.type = klass ? il2::FieldTypeEnum(il2::Field(klass, field)) : 0;
        logs::Write("  %s.%s @0x%X type 0x%02X", il2::ClassName(klass), field, f.off, f.type);
        return f;
    }

    bool Resolve()
    {
        K.services  = Need("Game.Core", "Services");
        K.economy   = Need("Game.Progression", "EconomyService");
        K.level     = Need("Game.Progression", "LevelService");
        K.prestige  = Need("Game.Progression", "PrestigeService");
        K.prof      = Need("Game.Progression", "ProficiencyService");
        K.upgrades  = Need("Game.Progression", "UpgradeService");
        K.stat      = Need("Game.Progression", "StatService");
        K.income    = Need("Game.Progression", "IncomeService");
        K.save      = Need("Game.Progression", "SaveService");
        K.tools     = Need("Game.Tools", "ToolService");
        K.player    = Need("Game.Player", "PlayerController");
        K.boost     = Need("Game.Live", "BoostService");
        K.input     = Need("Game.Input", "InputService");
        K.ach       = Need("Game.Achievements", "AchievementService");
        K.ui        = Need("Game.UI", "UIManager");
        K.devFlags  = Need("Game.Core", "DevCheatFlags");
        K.loc       = Need("Game.Core", "Loc");
        K.statId    = Need("Game.Core", "StatId");
        K.boostKind = Need("Game.Core", "BoostKind");
        K.upDef     = Need("Game.Core", "UpgradeDef");
        K.profNode  = Need("Game.Core", "ProficiencyNodeDef");
        K.prestDef  = Need("Game.Core", "PrestigeUpgradeDef");
        K.boostDef  = Need("Game.Core", "BoostDef");
        K.time      = Need("UnityEngine", "Time");
        K.cursor    = Need("UnityEngine", "Cursor");
        K.component = Need("UnityEngine", "Component");
        K.transform = Need("UnityEngine", "Transform");
        if (!K.services || !K.economy || !K.ui) return false;

        // ---- money / progress
        O.dollars  = NumOff(K.economy, "_dollars");
        O.lifetime = NumOff(K.economy, "_lifetime");
        O.total    = NumOff(K.economy, "_total");
        F.trySpend  = GetM(K.economy, "TrySpend", 1);
        F.canAfford = GetM(K.economy, "CanAfford", 1);
        F.refund    = GetM(K.economy, "Refund", 1);
        F.addMoney  = GetM(K.economy, "Add", 2, false);
        O.level = NumOff(K.level, "_level");
        O.xp    = NumOff(K.level, "_xp");
        F.addLevels = GetM(K.level, "AddLevels", 1);
        F.addXp     = GetM(K.level, "AddXp", 1);
        O.goldBars = NumOff(K.prestige, "_goldBars");
        F.addGold  = GetM(K.prestige, "AddGoldBars", 1);
        F.prUpgrades = GetM(K.prestige, "get_Upgrades", 0);
        F.prLevel    = GetM(K.prestige, "Level", 1);
        F.prIsMaxed  = GetM(K.prestige, "IsMaxed", 1);
        F.prBuy      = GetM(K.prestige, "Buy", 1);
        O.points    = NumOff(K.prof, "_points");
        F.addPoints = GetM(K.prof, "AddPoints", 1);
        F.profNodes = GetM(K.prof, "get_Nodes", 0);
        F.profRank  = GetM(K.prof, "Rank", 1);
        F.profLearn = GetM(K.prof, "Learn", 1);
        F.dps = GetM(K.income, "get_DollarsPerSecond", 0, false);
        F.saveSave = GetM(K.save, "Save", 0);

        // ---- upgrades
        O.upById = Off(K.upgrades, "_byId");
        F.upAll     = GetM(K.upgrades, "get_All", 0, false);
        F.upLevel   = GetM(K.upgrades, "Level", 1);
        F.upCost    = GetM(K.upgrades, "Cost", 1);
        F.upIsMaxed = GetM(K.upgrades, "IsMaxed", 1);
        F.upBuyMax  = GetM(K.upgrades, "BuyMax", 1);
        F.upBuy     = GetM(K.upgrades, "Buy", 1);
        if (F.upLevel) logs::Write("UpgradeService.Level(%s) returns 0x%02X", il2::ParamTypeName(F.upLevel.mi, 0), il2::ReturnTypeEnum(F.upLevel.mi));
        if (F.upLevel && il2::ParamTypeEnum(F.upLevel.mi, 0) != il2::T_STRING)
        {
            logs::Write("UpgradeService ids aren't strings: upgrade list disabled");
            F.upLevel = F.upBuy = F.upBuyMax = F.upCost = M{};
        }
        O.defId   = Off(K.upDef, "id");
        O.defName = Off(K.upDef, "nameKey");
        O.defCat  = Off(K.upDef, "category");
        O.defMax  = Off(K.upDef, "maxLevel");
        if (void* cf = K.upDef ? il2::Field(K.upDef, "category") : nullptr)
        {
            O.defCatType = il2::FieldTypeEnum(cf);
            if (O.defCatType == il2::T_VALUETYPE) g_catNames = il2::EnumValues(il2::ClassFromFieldType(cf));
            logs::Write("UpgradeDef.category type 0x%02X, %zu names", O.defCatType, g_catNames.size());
        }
        O.nodeId  = Off(K.profNode, "id");
        O.nodeMax = Off(K.profNode, "maxRank");
        O.pdefId  = Off(K.prestDef, "id");
        O.pdefMax = Off(K.prestDef, "maxLevel");
        if (K.prestDef) O.pdefIdType = il2::FieldTypeEnum(il2::Field(K.prestDef, "id"));
        if (F.prIsMaxed) logs::Write("PrestigeService ids: field type 0x%02X, IsMaxed(%s)", O.pdefIdType, il2::ParamTypeName(F.prIsMaxed.mi, 0));
        F.locT = GetM(K.loc, "T", 2, false);

        // ---- stats
        O.statValues = Off(K.stat, "_values");
        O.statDirty = Off(K.stat, "_dirty");
        if (K.stat) O.statDirtyType = il2::FieldTypeEnum(il2::Field(K.stat, "_dirty"));
        F.statGet = GetM(K.stat, "Get", 1);
        if (F.statGet)
        {
            int rt = il2::ReturnTypeEnum(F.statGet.mi);
            g_statDouble = rt == il2::T_R8;
            logs::Write("StatService.Get(%s) returns 0x%02X", il2::ParamTypeName(F.statGet.mi, 0), rt);
            if (rt != il2::T_R8 && rt != il2::T_R4) { logs::Write("unexpected stat type: stat overrides disabled"); F.statGet = M{}; }
        }
        for (auto& [name, value] : il2::EnumValues(K.statId))
            if (name != "Count" && value >= 0 && value < kMaxStat) g_statList.push_back({ name, value });
        auto sid = [&](const char* n) {
            for (auto& s : g_statList) if (s.name == n) return s.id;
            logs::Write("StatId.%s not found", n);
            return -1;
        };
#define SIDN(x) SID.x = sid(#x);
        SIDN(MoveSpeed) SIDN(JumpHeight) SIDN(ReachDistance) SIDN(HandCarry) SIDN(HandPickupRate) SIDN(BagCapacity)
        SIDN(BucketPickupRate) SIDN(ShovelRadius) SIDN(ShovelItems) SIDN(ShovelCooldown) SIDN(VacuumRate) SIDN(VacuumRange)
        SIDN(VacuumAngle) SIDN(MagnetPulseCooldown) SIDN(MoneyMultiplier) SIDN(CritChance) SIDN(LuckyChance) SIDN(ShredderSpeed)
        SIDN(XpMultiplier) SIDN(BoostDuration) SIDN(BoostInterval) SIDN(JetpackFuel) SIDN(JetpackRefuel) SIDN(HandGrab)
        SIDN(DepositSpeed) SIDN(ArmfulCooldown) SIDN(HeaveCooldown) SIDN(PoundCooldown) SIDN(TwisterCooldown) SIDN(RallyCooldown)
        SIDN(DepositReach) SIDN(ShovelWindup) SIDN(VacuumSpinUp) SIDN(OrbLifetime) SIDN(OrbReach)
#undef SIDN
        logs::Write("StatId: %zu stats", g_statList.size());

        // ---- tools / player
        F.toolsUpdate      = GetM(K.tools, "Update", 0);
        F.toolsRefresh     = GetM(K.tools, "RefreshStats", 0);
        F.toolsRefreshAbil = GetM(K.tools, "RefreshAbilityNumbers", 0, false);
        F.statLateUpdate   = GetM(K.stat, "LateUpdate", 0, false);
        F.getFlying  = GetM(K.player, "get_Flying", 0);
        F.setFlying  = GetM(K.player, "set_Flying", 1);
        F.getNoclip  = GetM(K.player, "get_Noclip", 0);
        F.setNoclip  = GetM(K.player, "set_Noclip", 1);
        F.getPos     = GetM(K.player, "get_Position", 0);
        F.teleport   = GetM(K.player, "Teleport", 2);
        F.playerStatsChanged = GetM(K.player, "OnStatsChanged", 0, false);
        F.playerApplyCursor  = GetM(K.player, "ApplyCursor", 0, false);
        O.jetFuel  = Off(K.player, "jetFuel");
        O.jetOwned = Off(K.player, "jetOwned");
        if (F.teleport) logs::Write("PlayerController.Teleport(%s, %s)", il2::ParamTypeName(F.teleport.mi, 0), il2::ParamTypeName(F.teleport.mi, 1));
        if (K.player && O.jetFuel >= 0)
        {
            void* jf = il2::Field(K.player, "jetFuel");
            void* jk = il2::ClassFromFieldType(jf);
            logs::Write("PlayerController.jetFuel type 0x%02X (%s, %d bytes)", il2::FieldTypeEnum(jf), il2::ClassName(jk), il2::ValueSize(jk));
            if (il2::FieldTypeEnum(jf) != il2::T_VALUETYPE || il2::ValueSize(jk) < 8) O.jetFuel = -1;
        }

        // ---- boosts
        for (auto& [name, value] : il2::EnumValues(K.boostKind))
        {
            if (value < 0 || value > 64) continue;
            if ((int)g_boostKinds.size() <= value) g_boostKinds.resize(value + 1);
            g_boostKinds[value] = name;
        }
        F.boostActivate = GetM(K.boost, "Activate", 3);
        F.boostIsActive = GetM(K.boost, "IsActive", 1);
        F.boostDef      = GetM(K.boost, "Def", 1, false);
        O.bdefPower = Off(K.boostDef, "basePower");
        if (K.boostDef) O.bdefPowerType = il2::FieldTypeEnum(il2::Field(K.boostDef, "basePower"));
        if (F.boostActivate)
            logs::Write("BoostService.Activate(%s, %s, %s); %zu kinds", il2::ParamTypeName(F.boostActivate.mi, 0),
                        il2::ParamTypeName(F.boostActivate.mi, 1), il2::ParamTypeName(F.boostActivate.mi, 2), g_boostKinds.size());

        // ---- input, cursor, achievements, dev flags
        F.setGameplay = GetM(K.input, "SetGameplayEnabled", 1);
        F.getGameplay = GetM(K.input, "get_GameplayEnabled", 0);
        F.uiUpdate      = GetM(K.ui, "Update", 0);
        F.uiApplyCursor = GetM(K.ui, "ApplyCursor", 0, false);
        F.uiInstance    = GetM(K.ui, "get_Instance", 0, false);
        F.markCheated = GetM(K.ach, "MarkCheated", 0, false);
        F.onDevCheat  = GetM(K.ach, "OnDevCheat", 0, false);
        F.setSuperBucket = GetM(K.devFlags, "SetSuperBucket", 1, false);
        F.getSuperBucket = GetM(K.devFlags, "get_SuperBucket", 0, false);

        // ---- unity
        F.timeGet    = GetM(K.time, "get_timeScale", 0);
        F.timeSet    = GetM(K.time, "set_timeScale", 1);
        F.frameCount = GetM(K.time, "get_frameCount", 0);
        F.setLock    = GetM(K.cursor, "set_lockState", 1);
        F.setVisible = GetM(K.cursor, "set_visible", 1);
        F.getTransform = GetM(K.component, "get_transform", 0);
        F.getRotation  = GetM(K.transform, "get_rotation", 0);

        LoadWaypoints();
        return F.uiUpdate.fn != nullptr;
    }

    // Only hook a spend method whose signature really is (double) -> bool.
    bool SpendSig(const M& m)
    {
        return m && il2::ParamTypeEnum(m.mi, 0) == il2::T_R8 && il2::ReturnTypeEnum(m.mi) == il2::T_BOOLEAN;
    }
}

bool game::Init()
{
    if (!Resolve())
    {
        logs::Write("resolve failed: the game may have updated (classes above marked MISSING)");
        return false;
    }

    MH_STATUS s = MH_Initialize();
    if (s != MH_OK && s != MH_ERROR_ALREADY_INITIALIZED)
    {
        logs::Write("MinHook init failed: %s", MH_StatusToString(s));
        return false;
    }
    if (!Hook(F.uiUpdate, &hkUiUpdate, &oUiUpdate, "UIManager.Update")) return false;
    if (F.statLateUpdate) Hook(F.statLateUpdate, &hkStatLate, &oStatLate, "StatService.LateUpdate");
    if (F.toolsUpdate) Hook(F.toolsUpdate, &hkToolsUpdate, &oToolsUpdate, "ToolService.Update");
    if (F.uiApplyCursor) Hook(F.uiApplyCursor, &hkUiApplyCursor, &oUiApplyCursor, "UIManager.ApplyCursor");
    if (F.playerApplyCursor) Hook(F.playerApplyCursor, &hkPlayerApplyCursor, &oPlayerApplyCursor, "PlayerController.ApplyCursor");
    if (F.markCheated) Hook(F.markCheated, &hkMarkCheated, &oMarkCheated, "AchievementService.MarkCheated");
    if (F.onDevCheat) Hook(F.onDevCheat, &hkOnDevCheat, &oOnDevCheat, "AchievementService.OnDevCheat");

    if (SpendSig(F.trySpend)) Hook(F.trySpend, &hkTrySpend, &oTrySpend, "EconomyService.TrySpend");
    else logs::Write("EconomyService.TrySpend signature unexpected: free purchases disabled");
    if (SpendSig(F.canAfford)) Hook(F.canAfford, &hkCanAfford, &oCanAfford, "EconomyService.CanAfford");

    if (F.statGet)
    {
        if (g_statDouble) Hook(F.statGet, &hkGetD, &oGetD, "StatService.Get (double)");
        else Hook(F.statGet, &hkGetF, &oGetF, "StatService.Get (float)");
    }

    g_ready = true;
    std::lock_guard lock(g_snapMutex);
    g_snap.ready = true;
    return true;
}

game::Settings& game::Cfg() { return g_cfg; }

game::Snapshot game::Get()
{
    std::lock_guard lock(g_snapMutex);
    return g_snap;
}

const std::vector<game::StatInfo>& game::StatList() { return g_statList; }
const std::vector<std::string>& game::BoostKinds() { return g_boostKinds; }


// ---------------------------------------------------------------- commands
namespace
{
    char g_buf[192];
    void Status(const char* fmt, ...)
    {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(g_buf, sizeof(g_buf), fmt, ap);
        va_end(ap);
        g_status = g_buf;
        logs::Write("%s", g_buf);
    }
}

void game::SetMoney(double value)
{
    Queue([value] { if (SetDollars(value)) Status("Money set to $%.0f", Dollars()); });
}

void game::AddMoney(double amount)
{
    Queue([amount] {
        if (!S.economy) { g_status = "Load a save first"; return; }
        if (SetDollars(Dollars() + amount)) Status("%s $%.0f (now $%.0f)", amount >= 0 ? "Added" : "Removed", std::fabs(amount), Dollars());
    });
}

void game::AddGoldBars(double amount)
{
    Queue([amount] {
        if (!S.prestige || !F.addGold) { g_status = "Gold bars not available"; return; }
        bool ok = false;
        InvokeN(F.addGold, S.prestige, { amount }, &ok);
        Status(ok ? "Gold bars: %.0f" : "Could not add gold bars", ReadNumber(S.prestige, O.goldBars.off, O.goldBars.type));
    });
}

void game::AddLevels(int levels)
{
    Queue([levels] {
        if (!S.level || !F.addLevels) { g_status = "Levels not available"; return; }
        bool ok = false;
        InvokeN(F.addLevels, S.level, { (double)levels }, &ok);
        Status(ok ? "Level now %d" : "Could not add levels", (int)ReadNumber(S.level, O.level.off, O.level.type));
    });
}

void game::AddXp(double xp)
{
    Queue([xp] {
        if (!S.level || !F.addXp) { g_status = "XP not available"; return; }
        bool ok = false;
        InvokeN(F.addXp, S.level, { xp }, &ok);
        Status(ok ? "Added %.0f XP" : "Could not add XP", xp);
    });
}

void game::AddProfPoints(int points)
{
    Queue([points] {
        if (!S.prof || !F.addPoints) { g_status = "Proficiency points not available"; return; }
        bool ok = false;
        InvokeN(F.addPoints, S.prof, { (double)points }, &ok);
        Status(ok ? "Proficiency points: %d" : "Could not add points", (int)ReadNumber(S.prof, O.points.off, O.points.type));
    });
}

void game::MaxAllUpgrades()
{
    Queue([] {
        if (!S.upgrades || !F.upLevel) { g_status = "Upgrades not available (load a save)"; return; }
        if (!oTrySpend) { g_status = "Free purchases unavailable (see log)"; return; }
        RefreshUpgradeCache();
        g_forceFree = true;
        int levels = 0;
        // Several passes: some upgrades unlock only once others are bought.
        for (int pass = 0; pass < 8; ++pass)
        {
            int got = 0;
            for (auto& c : g_upCache) got += std::max(0, BuyUp(c, true));
            levels += got;
            if (!got) break;
        }
        g_forceFree = false;
        int maxed = 0;
        for (auto& c : g_upCache) maxed += UpLevel(c) >= c.maxLevel;
        g_upSnapFrame = 0;
        Status("Bought %d upgrade levels for free (%d of %zu maxed)", levels, maxed, g_upCache.size());
    });
}

void game::BuyUpgrade(int index, bool max)
{
    Queue([index, max] {
        if (!S.upgrades) return;
        RefreshUpgradeCache();
        if (index < 0 || index >= (int)g_upCache.size()) return;
        const UpCache& c = g_upCache[index];
        bool forced = !g_cfg.freeBuy && oTrySpend;
        if (forced) g_forceFree = true;
        int got = BuyUp(c, max);
        g_forceFree = false;
        g_upSnapFrame = 0;
        if (got > 0) Status("%s -> level %d", c.name.c_str(), UpLevel(c));
        else Status("%s: nothing to buy (maxed or locked)", c.name.c_str());
    });
}

void game::LearnAllProficiencies()
{
    Queue([] {
        if (!S.prof || !F.profNodes || !F.profLearn || !F.profRank) { g_status = "Proficiencies not available"; return; }
        bool ok = false;
        void* coll = il2::Invoke(F.profNodes.mi, S.prof, nullptr, &ok);
        std::vector<void*> nodes = ok ? Items(coll) : std::vector<void*>{};
        if (nodes.empty()) { g_status = "Open the proficiency board once first"; return; }
        double before = ReadNumber(S.prof, O.points.off, O.points.type);
        WriteNumber(S.prof, O.points.off, O.points.type, 1e9);   // plenty for every rank
        int ranks = 0;
        for (int pass = 0; pass < 10; ++pass)
        {
            int got = 0;
            for (void* n : nodes)
            {
                if (KlassOf(n) != K.profNode) continue;
                void* id = il2::Get<void*>(n, O.nodeId);
                int mx = il2::Get<int>(n, O.nodeMax);
                if (!id) continue;
                for (int i = 0; i < 50; ++i)
                {
                    int r = (int)InvokeRef(F.profRank, S.prof, id);
                    if (r >= mx) break;
                    bool lok = false;
                    InvokeRef(F.profLearn, S.prof, id, &lok);
                    if (!lok || (int)InvokeRef(F.profRank, S.prof, id) == r) break;
                    ++got;
                }
            }
            ranks += got;
            if (!got) break;
        }
        // Points back to what they were (through AddPoints so the UI updates).
        WriteNumber(S.prof, O.points.off, O.points.type, before + 1);
        if (F.addPoints) InvokeN(F.addPoints, S.prof, { -1.0 });
        if (std::fabs(ReadNumber(S.prof, O.points.off, O.points.type) - before) > 0.5) WriteNumber(S.prof, O.points.off, O.points.type, before);
        Status("Learned %d proficiency ranks for free", ranks);
    });
}

void game::MaxPrestigeUpgrades()
{
    Queue([] {
        if (!S.prestige || !F.prUpgrades || !F.prBuy || !F.prIsMaxed) { g_status = "Prestige upgrades not available"; return; }
        if (O.pdefIdType == il2::T_VALUETYPE) { g_status = "Prestige ids are enums in this version (see log)"; return; }
        bool ok = false;
        void* coll = il2::Invoke(F.prUpgrades.mi, S.prestige, nullptr, &ok);
        std::vector<void*> defs = ok ? Items(coll) : std::vector<void*>{};
        if (defs.empty()) { g_status = "No prestige upgrades found"; return; }
        double before = ReadNumber(S.prestige, O.goldBars.off, O.goldBars.type);
        WriteNumber(S.prestige, O.goldBars.off, O.goldBars.type, 1e15);
        int levels = 0;
        for (int pass = 0; pass < 8; ++pass)
        {
            int got = 0;
            for (void* d : defs)
            {
                if (KlassOf(d) != K.prestDef) continue;
                void* id = il2::Get<void*>(d, O.pdefId);
                if (!id) continue;
                for (int i = 0; i < 200 && InvokeRef(F.prIsMaxed, S.prestige, id) == 0.0; ++i)
                {
                    double lv = F.prLevel ? InvokeRef(F.prLevel, S.prestige, id) : -1;
                    bool bok = false;
                    InvokeRef(F.prBuy, S.prestige, id, &bok);
                    if (!bok || (F.prLevel && InvokeRef(F.prLevel, S.prestige, id) == lv)) break;
                    ++got;
                }
            }
            levels += got;
            if (!got) break;
        }
        WriteNumber(S.prestige, O.goldBars.off, O.goldBars.type, before);
        if (F.addGold) InvokeN(F.addGold, S.prestige, { 0.0 });   // nudge the UI
        Status("Bought %d prestige upgrade levels for free", levels);
    });
}

namespace
{
    bool BoostOne(int kind, float seconds)
    {
        if (!S.boost || !F.boostActivate) return false;
        double power = 1.0;
        if (F.boostDef && O.bdefPower >= 0)
        {
            bool ok = false;
            NumArg a;
            a.Set(il2::ParamTypeEnum(F.boostDef.mi, 0), kind);
            void* p[1] = { &a.u };
            void* d = il2::Invoke(F.boostDef.mi, F.boostDef.isStatic ? nullptr : S.boost, p, &ok);
            if (ok && d && KlassOf(d) == K.boostDef)
            {
                double bp = ReadNumber(d, O.bdefPower, O.bdefPowerType);
                if (bp > 0) power = bp;
            }
        }
        bool ok = false;
        InvokeN(F.boostActivate, S.boost, { (double)kind, (double)seconds, power }, &ok);
        return ok;
    }
}

void game::ActivateBoost(int kind, float seconds)
{
    Queue([kind, seconds] {
        if (!S.boost) { g_status = "Boosts not available (load a save)"; return; }
        const char* name = kind < (int)g_boostKinds.size() ? g_boostKinds[kind].c_str() : "?";
        Status(BoostOne(kind, seconds) ? "%s boost on for %.0fs" : "Could not start %s", name, seconds);
    });
}

void game::ActivateAllBoosts(float seconds)
{
    Queue([seconds] {
        if (!S.boost) { g_status = "Boosts not available (load a save)"; return; }
        int n = 0;
        for (int k = 0; k < (int)g_boostKinds.size(); ++k)
            if (!g_boostKinds[k].empty() && BoostOne(k, seconds)) ++n;
        Status("Started %d boosts for %.0fs", n, seconds);
    });
}

void game::SaveGame()
{
    Queue([] {
        if (!S.save || !F.saveSave) { g_status = "Save not available"; return; }
        bool ok = false;
        InvokeN(F.saveSave, S.save, {}, &ok);
        g_status = ok ? "Game saved" : "Save failed (see log)";
    });
}

void game::AddWaypoint(const std::string& name)
{
    Queue([name] {
        Vec3 p;
        if (!PlayerPos(&p)) { g_status = "No player position"; return; }
        std::string n = name.empty() ? "Waypoint " + std::to_string(g_waypoints.size() + 1) : name;
        for (char& ch : n) if (ch == ';' || ch == '\n') ch = ' ';
        g_waypoints.push_back({ n, p });
        SaveWaypoints();
        g_status = "Saved waypoint '" + n + "'";
    });
}

void game::TeleportWaypoint(int i)
{
    Queue([i] {
        if (i < 0 || i >= (int)g_waypoints.size()) return;
        Vec3 p = g_waypoints[i].pos;
        p.y += 0.3f;
        Teleport(p);
    });
}

void game::DeleteWaypoint(int i)
{
    Queue([i] {
        if (i < 0 || i >= (int)g_waypoints.size()) return;
        g_waypoints.erase(g_waypoints.begin() + i);
        SaveWaypoints();
    });
}

void game::TeleportPos(Vec3 p)
{
    Queue([p] { Teleport(p); });
}
