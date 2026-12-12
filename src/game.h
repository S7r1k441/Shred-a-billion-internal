#pragma once
#include "il2cpp_api.h"
#include <string>
#include <vector>

namespace game
{
    constexpr int kMaxStat = 160;   // StatId has ~100 entries; room for updates

    struct Upgrade
    {
        int index = 0;               // position in the cached list
        std::string name, id, catName;
        int category = 0;
        int level = 0, maxLevel = 0;
        double nextCost = 0;
    };

    struct Waypoint
    {
        std::string name;
        Vec3 pos{};
    };

    struct Snapshot
    {
        bool ready = false;          // il2cpp resolved and hooks in
        bool inGame = false;         // services registered (a save is loaded)
        double dollars = 0, lifetime = 0, total = 0;
        double goldBars = 0;
        int    level = 0;    double xp = 0;
        int    profPoints = 0;
        double dps = 0;              // IncomeService.DollarsPerSecond

        // player
        bool  playerOk = false;
        Vec3  playerPos{};
        bool  flying = false, noclip = false;
        float jetFuel = 0, jetMax = 0;
        bool  jetOwned = false;
        float timeScale = 1.f;

        // stats (index = StatId)
        bool  statsOk = false;
        std::vector<double> stats;     // what the game uses now (after overrides)
        std::vector<double> statBase;  // the game's own value underneath an override

        // upgrades / proficiency / prestige
        std::vector<Upgrade> upgrades;
        int profNodes = 0, profLearned = 0;
        int prestigeCount = 0, prestigeMaxed = 0;

        // boosts
        bool  boostsOk = false;
        std::vector<int> boostActive;  // per BoostKind: 1 if active

        std::vector<Waypoint> waypoints;

        std::string status;          // last action result
        uint32_t statusId = 0;       // bumps on every new status (for toasts)
    };

    struct StatInfo { std::string name; int id; };
    const std::vector<StatInfo>& StatList();    // every StatId (filled at Init)
    const std::vector<std::string>& BoostKinds();

    enum StatMode : int { ModeOff = 0, ModeSet = 1, ModeMul = 2 };

    struct Settings
    {
        bool  menuOpen = false;

        // money
        bool  freeBuy = false;       // TrySpend/CanAfford always succeed, money never goes down

        // income / progress multipliers (stat overrides)
        bool  moneyMul = false;      float moneyMulVal = 10.f;
        bool  xpMul = false;         float xpMulVal = 10.f;
        bool  alwaysCrit = false;
        bool  alwaysLucky = false;

        // tools
        bool  infBag = false;
        bool  superVac = false;      float vacMul = 25.f;
        bool  noCooldown = false;
        bool  bigShovel = false;     float shovelMul = 3.f;
        bool  fastHands = false;     float handMul = 5.f;
        bool  superBucket = false;   // the game's own dev flag
        bool  longReach = false;     float reachMul = 3.f;
        bool  fastShredder = false;  float shredderMul = 5.f;

        // player
        bool  speedOn = false;       float speedMul = 2.f;
        bool  jumpOn = false;        float jumpMul = 2.5f;
        bool  infJet = false;
        bool  fly = false;
        bool  noclip = false;

        // boosts
        bool  longBoosts = false;    float boostDurMul = 10.f;
        bool  moreOrbs = false;

        // world
        bool  timeOn = false;        float timeScale = 1.f;

        // free-form overrides from the Stats page (index = StatId)
        int   statMode[kMaxStat] = {};
        float statVal[kMaxStat] = {};

        // menu
        bool  guardAchievements = true;   // block MarkCheated / OnDevCheat
        bool  watermark = true;
        bool  toasts = true;
        float accent[3] = { 0.90f, 0.20f, 0.24f };
    };

    bool Init();                    // call once from the init thread
    Settings& Cfg();
    Snapshot  Get();                // copy for the render thread

    // Queued and run on Unity's main thread next frame.
    void SetMoney(double value);
    void AddMoney(double amount);
    void AddGoldBars(double amount);
    void AddLevels(int levels);
    void AddXp(double xp);
    void AddProfPoints(int points);

    void MaxAllUpgrades();          // every upgrade to max through the game's own BuyMax, free
    void BuyUpgrade(int index, bool max);
    void LearnAllProficiencies();   // every node to max rank, points given back afterwards
    void MaxPrestigeUpgrades();     // every gold-bar upgrade, gold bars given back afterwards

    void ActivateBoost(int kind, float seconds);
    void ActivateAllBoosts(float seconds);

    void SaveGame();
    void AddWaypoint(const std::string& name);
    void TeleportWaypoint(int i);
    void DeleteWaypoint(int i);
    void TeleportPos(Vec3 p);
}
