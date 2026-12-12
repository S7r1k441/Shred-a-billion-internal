// Trainer UI: sidebar + cards, Segoe UI / Segoe MDL2 icons, animated switches, toasts, watermark.
#include "menu.h"
#include "game.h"
#include "log.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

namespace
{
    // ------------------------------------------------------------------ theme
    ImFont* fBody = nullptr;   // Segoe UI 17
    ImFont* fSemi = nullptr;   // Segoe UI Semibold 17
    ImFont* fTitle = nullptr;  // Segoe UI Bold 26
    ImFont* fBig = nullptr;    // Segoe UI Bold 40 (balance)
    ImFont* fSmall = nullptr;  // Segoe UI 14
    ImFont* fIcon = nullptr;   // Segoe MDL2 Assets 18

    ImVec4 Accent(float a = 1.f)
    {
        const float* c = game::Cfg().accent;
        return ImVec4(c[0], c[1], c[2], a);
    }
    ImU32 AccentU(float a = 1.f) { return ImGui::ColorConvertFloat4ToU32(Accent(a)); }
    ImVec4 Mix(ImVec4 a, ImVec4 b, float t) { return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t); }

    const ImVec4 cBg    = ImVec4(0.055f, 0.058f, 0.068f, 0.98f);
    const ImVec4 cSide  = ImVec4(0.040f, 0.042f, 0.050f, 1.f);
    const ImVec4 cCard  = ImVec4(0.090f, 0.094f, 0.110f, 1.f);
    const ImVec4 cFrame = ImVec4(0.130f, 0.135f, 0.155f, 1.f);
    const ImVec4 cText  = ImVec4(0.93f, 0.94f, 0.96f, 1.f);
    const ImVec4 cMuted = ImVec4(0.55f, 0.57f, 0.63f, 1.f);
    const ImVec4 cGreen = ImVec4(0.40f, 0.90f, 0.55f, 1.f);
    const ImVec4 cGold  = ImVec4(1.00f, 0.77f, 0.18f, 1.f);

    // Segoe MDL2 Assets code points
    const char* IcoBank    = "\xEE\xA0\xA5";   // E825
    const char* IcoUp      = "\xEE\x9D\x8A";   // E74A
    const char* IcoRepair  = "\xEE\xA4\x8F";   // E90F
    const char* IcoPerson  = "\xEE\x9D\xBB";   // E77B
    const char* IcoWorld   = "\xEE\xA4\x89";   // E909
    const char* IcoChart   = "\xEE\xA7\x99";   // E9D9
    const char* IcoSetting = "\xEE\x9C\x93";   // E713
    const char* IcoPin     = "\xEE\x9C\x87";   // E707
    const char* IcoSave    = "\xEE\x9D\x8E";   // E74E
    const char* IcoInfo    = "\xEE\xA5\x86";   // E946
    const char* IcoStar    = "\xEE\x9C\xB5";   // E735 (favorite star)
    const char* IcoFlash   = "\xEE\xA5\x85";   // E945 (lightning)

    // ------------------------------------------------------------------ helpers
    std::string Money(double v)
    {
        char raw[64];
        snprintf(raw, sizeof(raw), "%.0f", std::floor(std::fabs(v)));
        std::string s = raw, out;
        int n = (int)s.size();
        for (int i = 0; i < n; ++i)
        {
            out += s[i];
            int left = n - i - 1;
            if (left > 0 && left % 3 == 0) out += ',';
        }
        return (v < 0 ? "-" : "") + out;
    }

    std::string Short(double v)
    {
        char b[32];
        double a = std::fabs(v);
        if (a >= 1e15) snprintf(b, sizeof(b), "%.2e", v);
        else if (a >= 1e12) snprintf(b, sizeof(b), "%.2fT", v / 1e12);
        else if (a >= 1e9) snprintf(b, sizeof(b), "%.2fB", v / 1e9);
        else if (a >= 1e6) snprintf(b, sizeof(b), "%.2fM", v / 1e6);
        else if (a >= 1e3) snprintf(b, sizeof(b), "%.1fK", v / 1e3);
        else snprintf(b, sizeof(b), "%.0f", v);
        return b;
    }

    std::string Num(double v)   // stats: small values keep decimals
    {
        char b[32];
        double a = std::fabs(v);
        if (a >= 1e6) return Short(v);
        if (a >= 100 || a == std::floor(a)) snprintf(b, sizeof(b), "%.0f", v);
        else if (a >= 1) snprintf(b, sizeof(b), "%.2f", v);
        else snprintf(b, sizeof(b), "%.3f", v);
        return b;
    }

    void Muted(const char* fmt, ...)
    {
        va_list ap;
        va_start(ap, fmt);
        ImGui::PushStyleColor(ImGuiCol_Text, cMuted);
        ImGui::TextWrappedV(fmt, ap);
        ImGui::PopStyleColor();
        va_end(ap);
    }

    void Small(const char* fmt, ...)
    {
        va_list ap;
        va_start(ap, fmt);
        ImGui::PushFont(fSmall);
        ImGui::PushStyleColor(ImGuiCol_Text, cMuted);
        ImGui::TextWrappedV(fmt, ap);
        ImGui::PopStyleColor();
        ImGui::PopFont();
        va_end(ap);
    }

    float Anim(ImGuiID id, float target, float speed = 12.f)
    {
        ImGuiStorage* st = ImGui::GetStateStorage();
        float v = st->GetFloat(id, target);
        v += (target - v) * std::min(1.f, ImGui::GetIO().DeltaTime * speed);
        st->SetFloat(id, v);
        return v;
    }

    // iOS-style switch with label (and optional muted hint underneath)
    bool Toggle(const char* label, bool* v, const char* hint = nullptr)
    {
        ImGui::PushID(label);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = 20.f, w = 38.f;
        float lineH = ImGui::GetTextLineHeight();
        float rowH = std::max(h, lineH) + (hint ? lineH * 0.95f : 0.f);
        float avail = ImGui::GetContentRegionAvail().x;
        bool pressed = ImGui::InvisibleButton("##t", ImVec2(avail, rowH));
        if (pressed) *v = !*v;
        bool hov = ImGui::IsItemHovered();
        float t = Anim(ImGui::GetID("anim"), *v ? 1.f : 0.f);

        ImVec2 sp(p.x + avail - w, p.y + (std::max(h, lineH) - h) * 0.5f);
        ImVec4 off = hov ? ImVec4(0.24f, 0.25f, 0.29f, 1) : ImVec4(0.19f, 0.20f, 0.23f, 1);
        dl->AddRectFilled(sp, ImVec2(sp.x + w, sp.y + h), ImGui::ColorConvertFloat4ToU32(Mix(off, Accent(), t)), h * 0.5f);
        float kx = sp.x + h * 0.5f + t * (w - h);
        dl->AddCircleFilled(ImVec2(kx, sp.y + h * 0.5f), h * 0.5f - 3.f, IM_COL32(255, 255, 255, 255), 20);

        ImGui::PushFont(fSemi);
        dl->AddText(ImVec2(p.x, p.y + (std::max(h, lineH) - lineH) * 0.5f), ImGui::GetColorU32(cText), label);
        ImGui::PopFont();
        if (hint)
        {
            ImGui::PushFont(fSmall);
            dl->AddText(ImVec2(p.x, p.y + std::max(h, lineH) + 1), ImGui::GetColorU32(cMuted), hint);
            ImGui::PopFont();
        }
        ImGui::PopID();
        return pressed;
    }

    bool Button(const char* label, ImVec2 size = ImVec2(0, 0), bool primary = true)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, primary ? Accent(0.85f) : cFrame);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, primary ? Accent() : ImVec4(0.18f, 0.19f, 0.22f, 1));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, primary ? Mix(Accent(), ImVec4(1, 1, 1, 1), 0.2f) : ImVec4(0.22f, 0.23f, 0.27f, 1));
        ImGui::PushFont(fSemi);
        bool r = ImGui::Button(label, size);
        ImGui::PopFont();
        ImGui::PopStyleColor(3);
        return r;
    }

    bool Ghost(const char* label, ImVec2 size = ImVec2(0, 0)) { return Button(label, size, false); }

    // Card = rounded child that sizes to its content.
    void BeginCard(const char* title, const char* icon = nullptr, const char* subtitle = nullptr)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, cCard);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 14));
        ImGui::BeginChild(title, ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
        if (icon)
        {
            ImGui::PushFont(fIcon);
            ImGui::PushStyleColor(ImGuiCol_Text, Accent());
            ImGui::TextUnformatted(icon);
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::SameLine(0, 10);
        }
        ImGui::PushFont(fSemi);
        ImGui::TextUnformatted(title);
        ImGui::PopFont();
        if (subtitle)
        {
            ImGui::PushFont(fSmall);
            Muted("%s", subtitle);
            ImGui::PopFont();
        }
        ImGui::Dummy(ImVec2(0, 4));
    }

    void EndCard()
    {
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 6));
    }

    bool BeginColumns(const char* id)
    {
        if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchSame)) return false;
        ImGui::TableNextColumn();
        return true;
    }
    void NextColumn() { ImGui::TableNextColumn(); }
    void EndColumns() { ImGui::EndTable(); }

    void Pill(const char* text, ImVec4 col)
    {
        ImGui::PushFont(fSmall);
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImVec2 sz(ts.x + 18, ts.y + 8);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), ImGui::ColorConvertFloat4ToU32(ImVec4(col.x, col.y, col.z, 0.16f)), sz.y * 0.5f);
        dl->AddCircleFilled(ImVec2(p.x + 9, p.y + sz.y * 0.5f), 3.f, ImGui::ColorConvertFloat4ToU32(col));
        dl->AddText(ImVec2(p.x + 15, p.y + 4), ImGui::ColorConvertFloat4ToU32(col), text);
        ImGui::Dummy(sz);
        ImGui::PopFont();
    }

    // Indented slider under a toggle: "x 25"
    void MulSlider(const char* id, float* v, float mn, float mx, const char* fmt = "x %.1f", bool log = false)
    {
        ImGui::Indent(4);
        ImGui::SetNextItemWidth(-1);
        ImGui::PushID(id);
        ImGui::SliderFloat("##m", v, mn, mx, fmt, log ? ImGuiSliderFlags_Logarithmic : 0);
        ImGui::PopID();
        ImGui::Unindent(4);
        ImGui::Dummy(ImVec2(0, 2));
    }

    bool ContainsI(const std::string& hay, const char* needle)
    {
        if (!*needle) return true;
        std::string a = hay, b = needle;
        for (auto& c : a) c = (char)std::tolower((unsigned char)c);
        for (auto& c : b) c = (char)std::tolower((unsigned char)c);
        return a.find(b) != std::string::npos;
    }

    void NeedSave(const game::Snapshot& s)
    {
        if (!s.inGame) { ImGui::PushStyleColor(ImGuiCol_Text, Accent()); ImGui::TextWrapped("Load into your vault first."); ImGui::PopStyleColor(); }
    }

    // ------------------------------------------------------------------ pages
    void PageMoney(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        static double amount = 1000000, setTo = 1000000;

        BeginCard("Balance", IcoBank);
        ImGui::PushFont(fBig);
        ImGui::PushStyleColor(ImGuiCol_Text, cGreen);
        ImGui::Text("$ %s", Money(s.dollars).c_str());
        ImGui::PopStyleColor();
        ImGui::PopFont();
        ImGui::PushFont(fSmall);
        Muted("Lifetime $%s   |   Total $%s   |   $%s / sec", Short(s.lifetime).c_str(), Short(s.total).c_str(), Short(s.dps).c_str());
        ImGui::PopFont();
        NeedSave(s);
        EndCard();

        if (BeginColumns("money_cols"))
        {
            BeginCard("Quick add", nullptr, "Straight into your wallet (doesn't count as lifetime earnings).");
            const double presets[] = { 1e3, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e12 };
            const char* labels[] = { "+1K", "+100K", "+1M", "+10M", "+100M", "+1B", "+10B", "+1T" };
            float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 3) / 4.f;
            for (int i = 0; i < 8; ++i)
            {
                if (i % 4) ImGui::SameLine();
                if (Button(labels[i], ImVec2(bw, 34), i >= 2)) game::AddMoney(presets[i]);
            }
            EndCard();

            NextColumn();
            BeginCard("Custom amount");
            ImGui::SetNextItemWidth(-1);
            ImGui::InputDouble("##amount", &amount, 0, 0, "%.0f");
            float hw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.f;
            if (Button("Add", ImVec2(hw, 32))) game::AddMoney(amount);
            ImGui::SameLine();
            if (Ghost("Remove", ImVec2(hw, 32))) game::AddMoney(-amount);
            ImGui::SetNextItemWidth(hw);
            ImGui::InputDouble("##setto", &setTo, 0, 0, "%.0f");
            ImGui::SameLine();
            if (Ghost("Set exact", ImVec2(hw, 0))) game::SetMoney(setTo);
            EndCard();
            EndColumns();
        }

        if (BeginColumns("money_cols2"))
        {
            BeginCard("Spending", IcoFlash);
            Toggle("Free purchases", &c.freeBuy, "Upgrades and everything else cost nothing.");
            Small("Money never goes down; earning still adds.");
            EndCard();

            NextColumn();
            BeginCard("Income", IcoChart);
            Toggle("Money multiplier", &c.moneyMul, "Every shredded bill pays more.");
            if (c.moneyMul) MulSlider("mm", &c.moneyMulVal, 2.f, 1000.f, "x %.0f", true);
            Toggle("Always crit", &c.alwaysCrit);
            Toggle("Always lucky", &c.alwaysLucky);
            EndCard();
            EndColumns();
        }

        BeginCard("Gold bars", IcoStar, "Prestige currency.");
        ImGui::Text("%s gold bars", Money(s.goldBars).c_str());
        const double gb[] = { 10, 100, 1000, 100000 };
        const char* gl[] = { "+10", "+100", "+1K", "+100K" };
        for (int i = 0; i < 4; ++i)
        {
            if (i) ImGui::SameLine();
            if (Button(gl[i], ImVec2(80, 30), i > 0)) game::AddGoldBars(gb[i]);
        }
        EndCard();
    }

    void PageProgress(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        if (BeginColumns("prog_cols"))
        {
            BeginCard("Level", IcoUp);
            ImGui::PushFont(fTitle);
            ImGui::Text("Level %d", s.level);
            ImGui::PopFont();
            Small("XP %s", Short(s.xp).c_str());
            ImGui::Dummy(ImVec2(0, 2));
            if (Button("+1 level", ImVec2(90, 30))) game::AddLevels(1);
            ImGui::SameLine();
            if (Button("+10", ImVec2(60, 30))) game::AddLevels(10);
            ImGui::SameLine();
            if (Ghost("+50", ImVec2(60, 30))) game::AddLevels(50);
            ImGui::Dummy(ImVec2(0, 4));
            Toggle("XP multiplier", &c.xpMul);
            if (c.xpMul) MulSlider("xm", &c.xpMulVal, 2.f, 500.f, "x %.0f", true);
            EndCard();

            NextColumn();
            BeginCard("Proficiencies", IcoChart);
            ImGui::Text("%d points", s.profPoints);
            if (s.profNodes) Small("%d of %d nodes maxed", s.profLearned, s.profNodes);
            else Small("Open the proficiency board once to list the nodes.");
            ImGui::Dummy(ImVec2(0, 2));
            if (Button("+10 pts", ImVec2(80, 30))) game::AddProfPoints(10);
            ImGui::SameLine();
            if (Button("+100", ImVec2(70, 30))) game::AddProfPoints(100);
            ImGui::SameLine();
            if (Ghost("+1000", ImVec2(70, 30))) game::AddProfPoints(1000);
            ImGui::Dummy(ImVec2(0, 4));
            if (Button("Learn every proficiency (free)", ImVec2(-1, 34))) game::LearnAllProficiencies();
            Small("Uses the game's own Learn; your points are left as they were.");
            EndCard();
            EndColumns();
        }

        BeginCard("Prestige upgrades", IcoStar, "Gold-bar upgrades in the vault.");
        if (s.prestigeCount) ImGui::Text("%d of %d maxed", s.prestigeMaxed, s.prestigeCount);
        else Small("None listed yet.");
        if (Button("Max all prestige upgrades (free)", ImVec2(300, 34))) game::MaxPrestigeUpgrades();
        Small("Your gold bars are left as they were.");
        EndCard();
        NeedSave(s);
    }

    void PageUpgrades(const game::Snapshot& s)
    {
        static char filter[64] = "";
        static int cat = -1000;
        static bool hideMaxed = false;

        int levels = 0, maxLevels = 0, maxed = 0;
        for (auto& u : s.upgrades)
        {
            levels += std::min(u.level, u.maxLevel);
            maxLevels += u.maxLevel;
            maxed += u.level >= u.maxLevel;
        }

        BeginCard("All upgrades", IcoUp, "Bought through the game's own shop code, so the save stays consistent.");
        if (s.upgrades.empty())
        {
            Muted(s.inGame ? "No upgrades found yet (see the log on the Settings page)." : "Load into your vault to see upgrades.");
            EndCard();
            return;
        }
        float frac = maxLevels ? (float)levels / maxLevels : 0.f;
        char ov[80];
        snprintf(ov, sizeof(ov), "%d / %d levels  (%d of %zu maxed)", levels, maxLevels, maxed, s.upgrades.size());
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, Accent());
        ImGui::ProgressBar(frac, ImVec2(-1, 22), ov);
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 2));
        if (Button("Max every upgrade (free)", ImVec2(-1, 36))) game::MaxAllUpgrades();
        Small("Locked tiers open as earlier upgrades are bought, so it runs several passes. Press again if anything is left.");
        EndCard();

        BeginCard("Upgrade list");
        ImGui::SetNextItemWidth(220);
        ImGui::InputTextWithHint("##f", "Search upgrades...", filter, sizeof(filter));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160);
        std::string catLabel = "All categories";
        for (auto& up : s.upgrades) if (up.category == cat) { catLabel = up.catName; break; }
        if (ImGui::BeginCombo("##cat", catLabel.c_str()))
        {
            if (ImGui::Selectable("All categories", cat == -1000)) cat = -1000;
            std::vector<int> seen;
            for (auto& u : s.upgrades)
            {
                if (std::find(seen.begin(), seen.end(), u.category) != seen.end()) continue;
                seen.push_back(u.category);
                ImGui::PushID(u.category);
                if (ImGui::Selectable(u.catName.c_str(), cat == u.category)) cat = u.category;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::Checkbox("Hide maxed", &hideMaxed);

        if (ImGui::BeginTable("ups", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_PadOuterX, ImVec2(0, 330)))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Upgrade", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed, 90);
            ImGui::TableSetupColumn("Level", ImGuiTableColumnFlags_WidthFixed, 100);
            ImGui::TableSetupColumn("Next", ImGuiTableColumnFlags_WidthFixed, 70);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 96);
            ImGui::TableHeadersRow();
            for (auto& u : s.upgrades)
            {
                if (cat != -1000 && u.category != cat) continue;
                if (hideMaxed && u.level >= u.maxLevel) continue;
                if (!ContainsI(u.name, filter) && !ContainsI(u.id, filter)) continue;
                ImGui::PushID(u.index);
                ImGui::TableNextRow(0, 30);
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(u.name.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", u.id.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::PushFont(fSmall); Muted("%s", u.catName.c_str()); ImGui::PopFont();
                ImGui::TableNextColumn();
                {
                    float f = u.maxLevel ? (float)u.level / u.maxLevel : 1.f;
                    char lv[32];
                    snprintf(lv, sizeof(lv), "%d / %d", u.level, u.maxLevel);
                    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, u.level >= u.maxLevel ? cGreen : Accent());
                    ImGui::ProgressBar(f, ImVec2(-1, 18), lv);
                    ImGui::PopStyleColor();
                }
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                if (u.level >= u.maxLevel) { ImGui::PushStyleColor(ImGuiCol_Text, cGreen); ImGui::TextUnformatted("MAX"); ImGui::PopStyleColor(); }
                else ImGui::Text("$%s", Short(u.nextCost).c_str());
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(u.level >= u.maxLevel);
                if (Ghost("+1", ImVec2(38, 0))) game::BuyUpgrade(u.index, false);
                ImGui::SameLine(0, 4);
                if (Button("Max", ImVec2(48, 0))) game::BuyUpgrade(u.index, true);
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        Small("+1 and Max here are free too.");
        EndCard();
    }

    void PageTools(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        if (BeginColumns("tool_cols"))
        {
            BeginCard("Collecting", IcoRepair);
            Toggle("Infinite backpack", &c.infBag, "The bag holds a trillion bills.");
            Toggle("Super vacuum", &c.superVac, "More suction, range and a wider cone.");
            if (c.superVac) MulSlider("vac", &c.vacMul, 2.f, 100.f, "suction x %.0f");
            if (c.superVac && c.vacMul > 60.f) Small("Very high suction can stutter.");
            Toggle("Fast hands", &c.fastHands, "Pick up, carry, bucket and deposit faster.");
            if (c.fastHands) MulSlider("hands", &c.handMul, 1.5f, 20.f);
            Toggle("Long reach", &c.longReach, "Grab, deposit and catch orbs from further away.");
            if (c.longReach) MulSlider("reach", &c.reachMul, 1.5f, 10.f);
            EndCard();

            NextColumn();
            BeginCard("Moves & machines", IcoFlash);
            Toggle("No move cooldowns", &c.noCooldown, "Armful, Heave, Pound, Twister, Rally, magnet pulse.");
            Toggle("Big shovel", &c.bigShovel, "Bigger, faster scoops.");
            if (c.bigShovel) MulSlider("shovel", &c.shovelMul, 1.5f, 10.f);
            Toggle("Fast shredder", &c.fastShredder, "The shredder chews through bills faster.");
            if (c.fastShredder) MulSlider("shred", &c.shredderMul, 1.5f, 50.f, "x %.1f", true);
            Toggle("Super bucket", &c.superBucket, "The game's own dev cheat for the bucket.");
            EndCard();
            EndColumns();
        }
        Small("These sit on top of your upgrades: buying more keeps working, and switching off puts your real values back.");
        NeedSave(s);
    }

    void PagePlayer(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        if (BeginColumns("player_cols"))
        {
            BeginCard("Movement", IcoPerson);
            Toggle("Speed", &c.speedOn);
            if (c.speedOn) MulSlider("spd", &c.speedMul, 1.2f, 6.f);
            Toggle("Super jump", &c.jumpOn);
            if (c.jumpOn) MulSlider("jmp", &c.jumpMul, 1.2f, 10.f);
            Toggle("Fly", &c.fly, "The game's own fly mode.");
            Toggle("Noclip", &c.noclip, "Through walls and piles of money.");
            EndCard();

            NextColumn();
            BeginCard("Jetpack", IcoFlash);
            Toggle("Infinite jetpack fuel", &c.infJet, "Once you own the jetpack.");
            if (s.jetMax > 0)
            {
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, Accent());
                char ov[48];
                snprintf(ov, sizeof(ov), "%.0f / %.0f", s.jetFuel, s.jetMax);
                ImGui::ProgressBar(s.jetMax > 0 ? s.jetFuel / s.jetMax : 0.f, ImVec2(-1, 18), ov);
                ImGui::PopStyleColor();
            }
            else Small(s.jetOwned ? "Fuel unknown." : "No jetpack yet.");
            ImGui::Dummy(ImVec2(0, 6));
            if (s.playerOk) Small("Position  %.1f  %.1f  %.1f", s.playerPos.x, s.playerPos.y, s.playerPos.z);
            Pill(s.flying ? "FLYING" : "WALKING", s.flying ? cGreen : cMuted);
            ImGui::SameLine();
            Pill(s.noclip ? "NOCLIP" : "SOLID", s.noclip ? cGreen : cMuted);
            EndCard();
            EndColumns();
        }
        NeedSave(s);
    }

    void PageBoosts(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        static float seconds = 300.f;
        BeginCard("Start a boost", IcoFlash, "The same boosts the orbs give you.");
        if (!s.boostsOk) { Muted(s.inGame ? "Boosts not found (see the log)." : "Load into your vault first."); EndCard(); return; }
        ImGui::PushFont(fSmall); Muted("Duration"); ImGui::PopFont();
        ImGui::SetNextItemWidth(-1);
        ImGui::SliderFloat("##dur", &seconds, 10.f, 3600.f, "%.0f seconds", ImGuiSliderFlags_Logarithmic);
        ImGui::Dummy(ImVec2(0, 4));
        const auto& kinds = game::BoostKinds();
        float bw = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 2) / 3.f;
        int shown = 0;
        for (int k = 0; k < (int)kinds.size(); ++k)
        {
            if (kinds[k].empty()) continue;
            if (shown % 3) ImGui::SameLine();
            ++shown;
            bool active = k < (int)s.boostActive.size() && s.boostActive[k];
            ImGui::PushID(k);
            std::string label = kinds[k];
            // DoubleMoney -> Double Money
            std::string pretty;
            for (size_t i = 0; i < label.size(); ++i)
            {
                if (i && isupper((unsigned char)label[i]) && islower((unsigned char)label[i - 1])) pretty += ' ';
                pretty += label[i];
            }
            if (active) pretty += "  (on)";
            if (Button(pretty.c_str(), ImVec2(bw, 38), !active)) game::ActivateBoost(k, seconds);
            ImGui::PopID();
        }
        ImGui::Dummy(ImVec2(0, 4));
        if (Button("Start every boost", ImVec2(-1, 36))) game::ActivateAllBoosts(seconds);
        EndCard();

        BeginCard("Orbs", IcoStar);
        Toggle("Longer boosts", &c.longBoosts, "Boosts from orbs last longer.");
        if (c.longBoosts) MulSlider("bd", &c.boostDurMul, 2.f, 50.f, "x %.0f");
        Toggle("More orbs", &c.moreOrbs, "Orbs show up far more often and stay longer.");
        EndCard();
    }

    void PageWorld(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        static char wpName[48] = "";
        if (BeginColumns("world_cols"))
        {
            BeginCard("Game speed", IcoWorld);
            Toggle("Change game speed", &c.timeOn, "Everything runs faster or slower.");
            if (c.timeOn) MulSlider("ts", &c.timeScale, 0.1f, 10.f, "x %.2f");
            Small("Now x %.2f", s.timeScale);
            EndCard();

            NextColumn();
            BeginCard("Save", IcoSave);
            if (Button("Save game now", ImVec2(-1, 34))) game::SaveGame();
            Small("Writes your save right away.");
            EndCard();
            EndColumns();
        }

        BeginCard("Waypoints", IcoPin, "Save spots and teleport back. Kept between sessions.");
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 160);
        ImGui::InputTextWithHint("##wpn", "Name (optional)", wpName, sizeof(wpName));
        ImGui::SameLine();
        if (Button("Save here", ImVec2(-1, 0))) { game::AddWaypoint(wpName); wpName[0] = 0; }
        if (s.playerOk) Small("You are at %.1f  %.1f  %.1f", s.playerPos.x, s.playerPos.y, s.playerPos.z);
        if (!s.waypoints.empty() && ImGui::BeginTable("wps", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX))
        {
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthFixed, 170);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 120);
            for (int i = 0; i < (int)s.waypoints.size(); ++i)
            {
                const auto& w = s.waypoints[i];
                ImGui::PushID(i);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(w.name.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::PushFont(fSmall); Muted("%.0f, %.0f, %.0f", w.pos.x, w.pos.y, w.pos.z); ImGui::PopFont();
                ImGui::TableNextColumn();
                if (Button("Go", ImVec2(56, 0))) game::TeleportWaypoint(i);
                ImGui::SameLine(0, 4);
                if (Ghost("Del", ImVec2(52, 0))) game::DeleteWaypoint(i);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        EndCard();
    }

    void PageStats(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        static char filter[64] = "";
        static bool onlyOn = false;
        BeginCard("Stats editor", IcoChart, "Every stat the game computes from your upgrades. Set a value or multiply the game's own.");
        if (!s.statsOk) { Muted("Load into your vault first."); EndCard(); return; }
        ImGui::SetNextItemWidth(240);
        ImGui::InputTextWithHint("##sf", "Search stats...", filter, sizeof(filter));
        ImGui::SameLine();
        ImGui::Checkbox("Only overridden", &onlyOn);
        ImGui::SameLine();
        if (Ghost("Clear all"))
            for (auto& st : game::StatList()) c.statMode[st.id] = game::ModeOff;

        if (ImGui::BeginTable("stats", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_PadOuterX, ImVec2(0, 420)))
        {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Stat", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Game / now", ImGuiTableColumnFlags_WidthFixed, 130);
            ImGui::TableSetupColumn("Mode", ImGuiTableColumnFlags_WidthFixed, 90);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 120);
            ImGui::TableHeadersRow();
            for (auto& st : game::StatList())
            {
                if (st.id >= (int)s.stats.size()) continue;
                if (onlyOn && !c.statMode[st.id]) continue;
                if (!ContainsI(st.name, filter)) continue;
                ImGui::PushID(st.id);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(st.name.c_str());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::PushFont(fSmall);
                bool changed = std::fabs(s.stats[st.id] - s.statBase[st.id]) > 1e-9;
                if (changed) { Muted("%s", Num(s.statBase[st.id]).c_str()); ImGui::SameLine(0, 4); ImGui::TextColored(cGreen, "-> %s", Num(s.stats[st.id]).c_str()); }
                else Muted("%s", Num(s.stats[st.id]).c_str());
                ImGui::PopFont();
                ImGui::TableNextColumn();
                int was = c.statMode[st.id];
                const char* modes[] = { "Off", "Set", "Multiply" };
                ImGui::SetNextItemWidth(-1);
                ImGui::Combo("##mode", &c.statMode[st.id], modes, 3);
                if (c.statMode[st.id] != was)
                {
                    if (c.statMode[st.id] == game::ModeSet) c.statVal[st.id] = (float)std::max(1.0, s.statBase[st.id]);
                    if (c.statMode[st.id] == game::ModeMul) c.statVal[st.id] = 2.f;
                }
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(!c.statMode[st.id]);
                ImGui::SetNextItemWidth(-1);
                ImGui::InputFloat("##val", &c.statVal[st.id], 0, 0, c.statMode[st.id] == game::ModeMul ? "x %.3g" : "%.4g");
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        Small("Toggles on the other pages win over this table for the stats they use.");
        EndCard();
    }

    void PageSettings(const game::Snapshot& s)
    {
        game::Settings& c = game::Cfg();
        if (BeginColumns("set_cols"))
        {
            BeginCard("Look", IcoSetting);
            ImGui::PushFont(fSmall); Muted("Accent color"); ImGui::PopFont();
            ImGui::ColorEdit3("##accent", c.accent, ImGuiColorEditFlags_NoInputs);
            ImGui::SameLine();
            const float presets[][3] = { { 0.90f, 0.20f, 0.24f }, { 0.98f, 0.55f, 0.10f }, { 0.20f, 0.65f, 1.0f }, { 0.55f, 0.35f, 1.0f }, { 0.25f, 0.85f, 0.50f } };
            for (int i = 0; i < 5; ++i)
            {
                ImGui::PushID(i);
                ImVec4 col(presets[i][0], presets[i][1], presets[i][2], 1);
                if (ImGui::ColorButton("##p", col, ImGuiColorEditFlags_NoTooltip, ImVec2(22, 22))) memcpy(c.accent, presets[i], sizeof(c.accent));
                ImGui::PopID();
                ImGui::SameLine();
            }
            ImGui::NewLine();
            ImGui::Dummy(ImVec2(0, 4));
            Toggle("Watermark", &c.watermark, "Small tag at the top while the menu is closed.");
            Toggle("Notifications", &c.toasts, "Pop-ups for actions like purchases and teleports.");
            Toggle("Keep achievements", &c.guardAchievements, "Stops the game marking the save as cheated.");
            EndCard();

            NextColumn();
            BeginCard("Hotkeys & status", IcoInfo);
            ImGui::Text("Insert / F8"); ImGui::SameLine(110); Muted("Open / close menu");
            ImGui::Dummy(ImVec2(0, 4));
            Pill(s.ready ? "Hooks ready" : "Hooks waiting", s.ready ? cGreen : Accent());
            ImGui::SameLine();
            Pill(s.inGame ? "In a save" : "Main menu", s.inGame ? cGreen : cMuted);
            ImGui::PushFont(fSmall);
            Muted("Log: %ls", (logs::Dir() + L"trainer.log").c_str());
            ImGui::PopFont();
            EndCard();
            EndColumns();
        }

        BeginCard("Log");
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.06f, 0.06f, 0.07f, 1));
        ImGui::BeginChild("log", ImVec2(0, 220), ImGuiChildFlags_Border);
        ImGui::PushFont(fSmall);
        for (auto& l : logs::Recent(150)) ImGui::TextUnformatted(l.c_str());
        ImGui::PopFont();
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.f);
        ImGui::EndChild();
        ImGui::PopStyleColor();
        EndCard();
    }

    // ------------------------------------------------------------------ shell
    struct Page { const char* name; const char* icon; const char* sub; void (*draw)(const game::Snapshot&); };
    const Page kPages[] = {
        { "Money", IcoBank, "Cash, free purchases, income and gold bars", PageMoney },
        { "Progress", IcoUp, "Levels, XP, proficiencies and prestige", PageProgress },
        { "Upgrades", IcoChart, "Buy or max every upgrade for free", PageUpgrades },
        { "Tools", IcoRepair, "Backpack, vacuum, shovel and moves", PageTools },
        { "Player", IcoPerson, "Speed, jump, fly, noclip and jetpack", PagePlayer },
        { "Boosts", IcoFlash, "Start any boost, longer boosts, more orbs", PageBoosts },
        { "World", IcoWorld, "Game speed, saving and waypoints", PageWorld },
        { "Stats", IcoStar, "Edit any of the game's stats", PageStats },
        { "Settings", IcoSetting, "Look, achievements and log", PageSettings },
    };
    int g_page = 0;
    bool g_wasOpen = false;
    double g_openedAt = 0;

    bool NavItem(const Page& p, bool selected, float width)
    {
        ImGui::PushID(p.name);
        ImVec2 pos = ImGui::GetCursorScreenPos();
        ImVec2 size(width, 40);
        bool pressed = ImGui::InvisibleButton("##nav", size);
        bool hov = ImGui::IsItemHovered();
        float t = Anim(ImGui::GetID("sel"), selected ? 1.f : 0.f, 14.f);
        float h = Anim(ImGui::GetID("hov"), hov ? 1.f : 0.f, 16.f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec4 bg = Mix(ImVec4(1, 1, 1, 0.04f * h), Accent(0.16f), t);
        dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ImGui::ColorConvertFloat4ToU32(bg), 8.f);
        if (t > 0.01f) dl->AddRectFilled(ImVec2(pos.x, pos.y + 10), ImVec2(pos.x + 3, pos.y + size.y - 10), AccentU(t), 2.f);
        ImVec4 tc = Mix(cMuted, cText, std::max(t, h * 0.7f));
        ImGui::PushFont(fIcon);
        dl->AddText(ImVec2(pos.x + 16, pos.y + (size.y - fIcon->FontSize) * 0.5f), ImGui::ColorConvertFloat4ToU32(t > 0.5f ? Accent() : tc), p.icon);
        ImGui::PopFont();
        ImGui::PushFont(fSemi);
        dl->AddText(ImVec2(pos.x + 46, pos.y + (size.y - fSemi->FontSize) * 0.5f), ImGui::ColorConvertFloat4ToU32(tc), p.name);
        ImGui::PopFont();
        ImGui::PopID();
        return pressed;
    }

    // ------------------------------------------------------------------ toasts
    struct Toast { std::string text; double born; };
    std::deque<Toast> g_toasts;
    uint32_t g_lastToastId = 0;

    void DrawToasts(const game::Snapshot& s)
    {
        if (s.statusId != g_lastToastId)
        {
            g_lastToastId = s.statusId;
            if (!s.status.empty() && game::Cfg().toasts)
            {
                g_toasts.push_back({ s.status, ImGui::GetTime() });
                while (g_toasts.size() > 4) g_toasts.pop_front();
            }
        }
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        float y = disp.y - 24;
        double now = ImGui::GetTime();
        for (int i = (int)g_toasts.size() - 1; i >= 0; --i)
        {
            const Toast& t = g_toasts[i];
            double age = now - t.born;
            if (age > 3.5) continue;
            float a = (float)std::min({ 1.0, age * 6.0, (3.5 - age) * 3.0 });
            float slide = (1.f - (float)std::min(1.0, age * 6.0)) * 30.f;
            ImGui::PushFont(fSemi);
            ImVec2 ts = ImGui::CalcTextSize(t.text.c_str());
            ImVec2 sz(ts.x + 40, ts.y + 22);
            ImVec2 p(disp.x - sz.x - 24 + slide, y - sz.y);
            dl->AddRectFilled(ImVec2(p.x + 2, p.y + 3), ImVec2(p.x + sz.x + 2, p.y + sz.y + 3), IM_COL32(0, 0, 0, (int)(90 * a)), 10.f);
            dl->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), ImGui::ColorConvertFloat4ToU32(ImVec4(0.09f, 0.095f, 0.11f, 0.97f * a)), 10.f);
            dl->AddRectFilled(ImVec2(p.x, p.y + 6), ImVec2(p.x + 4, p.y + sz.y - 6), AccentU(a), 2.f);
            dl->AddText(ImVec2(p.x + 22, p.y + 11), ImGui::ColorConvertFloat4ToU32(ImVec4(cText.x, cText.y, cText.z, a)), t.text.c_str());
            ImGui::PopFont();
            y -= sz.y + 10;
        }
        while (!g_toasts.empty() && now - g_toasts.front().born > 3.5) g_toasts.pop_front();
    }

    int ActiveCount()
    {
        const game::Settings& c = game::Cfg();
        int n = c.freeBuy + c.moneyMul + c.xpMul + c.alwaysCrit + c.alwaysLucky + c.infBag + c.superVac + c.noCooldown + c.bigShovel +
                c.fastHands + c.superBucket + c.longReach + c.fastShredder + c.speedOn + c.jumpOn + c.infJet + c.fly + c.noclip +
                c.longBoosts + c.moreOrbs + c.timeOn;
        for (auto& st : game::StatList()) n += c.statMode[st.id] != 0;
        return n;
    }

    void DrawWatermark(const game::Snapshot& s)
    {
        if (!game::Cfg().watermark) return;
        char text[96];
        snprintf(text, sizeof(text), "SHRED A BILLION   %d active   INS / F8", ActiveCount());
        ImGui::PushFont(fSmall);
        ImVec2 ts = ImGui::CalcTextSize(text);
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        ImVec2 sz(ts.x + 30, ts.y + 12);
        ImVec2 p((disp.x - sz.x) * 0.5f, 10);
        ImDrawList* dl = ImGui::GetForegroundDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), IM_COL32(12, 13, 16, 200), sz.y * 0.5f);
        dl->AddCircleFilled(ImVec2(p.x + 12, p.y + sz.y * 0.5f), 3.5f, s.inGame ? AccentU() : IM_COL32(120, 120, 130, 255));
        dl->AddText(ImVec2(p.x + 21, p.y + 6), IM_COL32(230, 232, 238, 255), text);
        ImGui::PopFont();
    }
}

void menu::Style()
{
    ImGuiIO& io = ImGui::GetIO();
    auto load = [&](const char* file, float size, const ImWchar* ranges = nullptr) -> ImFont* {
        char path[260];
        snprintf(path, sizeof(path), "C:\\Windows\\Fonts\\%s", file);
        FILE* f = nullptr;
        if (fopen_s(&f, path, "rb") || !f) return nullptr;
        fclose(f);
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        return io.Fonts->AddFontFromFileTTF(path, size, &cfg, ranges);
    };
    static const ImWchar iconRanges[] = { 0xE700, 0xF8FF, 0 };
    fBody = load("segoeui.ttf", 17.f);
    if (!fBody) fBody = io.Fonts->AddFontDefault();
    fSemi = load("seguisb.ttf", 17.f);
    fTitle = load("segoeuib.ttf", 26.f);
    fBig = load("segoeuib.ttf", 40.f);
    fSmall = load("segoeui.ttf", 14.f);
    fIcon = load("segmdl2.ttf", 18.f, iconRanges);
    if (!fSemi) fSemi = fBody;
    if (!fTitle) fTitle = fBody;
    if (!fBig) fBig = fTitle;
    if (!fSmall) fSmall = fBody;
    if (!fIcon) fIcon = fBody;
    io.FontDefault = fBody;

    ImGuiStyle& st = ImGui::GetStyle();
    ImGui::StyleColorsDark();
    st.WindowRounding = 14; st.ChildRounding = 10; st.FrameRounding = 7; st.GrabRounding = 7; st.PopupRounding = 8;
    st.ScrollbarRounding = 8; st.TabRounding = 7;
    st.WindowBorderSize = 1; st.ChildBorderSize = 0; st.FrameBorderSize = 0; st.PopupBorderSize = 1;
    st.WindowPadding = ImVec2(0, 0); st.FramePadding = ImVec2(10, 6); st.ItemSpacing = ImVec2(8, 7);
    st.CellPadding = ImVec2(8, 5); st.ScrollbarSize = 10; st.GrabMinSize = 12;
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = cText;
    c[ImGuiCol_TextDisabled] = cMuted;
    c[ImGuiCol_WindowBg] = cBg;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.085f, 0.10f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.07f);
    c[ImGuiCol_FrameBg] = cFrame;
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.17f, 0.175f, 0.20f, 1);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.20f, 0.205f, 0.235f, 1);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = ImVec4(1, 1, 1, 0.10f);
    c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1, 1, 1, 0.18f);
    c[ImGuiCol_ScrollbarGrabActive] = ImVec4(1, 1, 1, 0.25f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.11f, 0.115f, 0.135f, 1);
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.025f);
    c[ImGuiCol_TableBorderLight] = ImVec4(1, 1, 1, 0.05f);
    c[ImGuiCol_Separator] = ImVec4(1, 1, 1, 0.07f);
}

void menu::Render()
{
    game::Snapshot s = game::Get();
    ImGuiStyle& st = ImGui::GetStyle();

    // live accent on the generic widgets
    ImVec4* c = st.Colors;
    c[ImGuiCol_CheckMark] = Accent();
    c[ImGuiCol_SliderGrab] = Accent(0.9f);
    c[ImGuiCol_SliderGrabActive] = Accent();
    c[ImGuiCol_Header] = Accent(0.25f);
    c[ImGuiCol_HeaderHovered] = Accent(0.35f);
    c[ImGuiCol_HeaderActive] = Accent(0.45f);
    c[ImGuiCol_Button] = cFrame;
    c[ImGuiCol_ButtonHovered] = Accent(0.7f);
    c[ImGuiCol_ButtonActive] = Accent();
    c[ImGuiCol_TextSelectedBg] = Accent(0.35f);
    c[ImGuiCol_NavHighlight] = Accent();
    c[ImGuiCol_PlotHistogram] = Accent();

    // fade in
    if (!g_wasOpen) g_openedAt = ImGui::GetTime();
    g_wasOpen = true;
    float t = (float)std::min(1.0, (ImGui::GetTime() - g_openedAt) * 7.0);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, t);

    ImVec2 disp = ImGui::GetIO().DisplaySize;
    ImVec2 size(920, 660);
    ImGui::SetNextWindowSize(size, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2((disp.x - size.x) * 0.5f, (disp.y - size.y) * 0.5f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(780, 500), ImVec2(1600, 1200));
    if (!ImGui::Begin("##trainer", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                                                ImGuiWindowFlags_NoScrollWithMouse))
    {
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    const float sideW = 210.f;

    // sidebar
    dl->AddRectFilled(wp, ImVec2(wp.x + sideW, wp.y + ws.y), ImGui::ColorConvertFloat4ToU32(cSide), st.WindowRounding, ImDrawFlags_RoundCornersLeft);
    dl->AddLine(ImVec2(wp.x + sideW, wp.y), ImVec2(wp.x + sideW, wp.y + ws.y), IM_COL32(255, 255, 255, 14));

    ImGui::SetCursorPos(ImVec2(22, 22));
    ImGui::BeginGroup();
    ImGui::PushFont(fTitle);
    ImGui::TextUnformatted("SHRED");
    ImGui::SameLine(0, 6);
    ImGui::PushStyleColor(ImGuiCol_Text, Accent());
    ImGui::TextUnformatted("A BILLION");
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PushFont(fSmall);
    Muted("INTERNAL  v1.0");
    ImGui::PopFont();
    ImGui::EndGroup();

    ImGui::SetCursorPos(ImVec2(12, 98));
    ImGui::BeginGroup();
    for (int i = 0; i < (int)(sizeof(kPages) / sizeof(kPages[0])); ++i)
    {
        if (NavItem(kPages[i], g_page == i, sideW - 24)) g_page = i;
        ImGui::Dummy(ImVec2(0, 1));
    }
    ImGui::EndGroup();

    // sidebar footer: balance + state
    ImGui::SetCursorPos(ImVec2(22, ws.y - 64));
    ImGui::BeginGroup();
    ImGui::PushFont(fSmall);
    Muted(s.inGame ? "BALANCE" : "NOT IN A SAVE");
    ImGui::PopFont();
    ImGui::PushFont(fSemi);
    ImGui::PushStyleColor(ImGuiCol_Text, s.inGame ? cGreen : cMuted);
    ImGui::Text("$ %s", Short(s.dollars).c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::EndGroup();

    // header
    const Page& page = kPages[g_page];
    ImGui::SetCursorPos(ImVec2(sideW + 26, 20));
    ImGui::BeginGroup();
    ImGui::PushFont(fTitle);
    ImGui::TextUnformatted(page.name);
    ImGui::PopFont();
    ImGui::PushFont(fSmall);
    Muted("%s", page.sub);
    ImGui::PopFont();
    ImGui::EndGroup();

    ImGui::SetCursorPos(ImVec2(ws.x - 230, 28));
    ImGui::BeginGroup();
    Pill(s.inGame ? "IN GAME" : (s.ready ? "MAIN MENU" : "LOADING"), s.inGame ? cGreen : cMuted);
    ImGui::SameLine();
    char act[32];
    snprintf(act, sizeof(act), "%d ACTIVE", ActiveCount());
    Pill(act, ActiveCount() ? cGold : cMuted);
    ImGui::EndGroup();

    // content
    ImGui::SetCursorPos(ImVec2(sideW + 14, 84));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12, 4));
    ImGui::BeginChild("content", ImVec2(ws.x - sideW - 22, ws.y - 92), ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (!s.ready)
    {
        BeginCard("Starting up");
        Muted("Waiting for the game's hooks. Check the Settings page log if this stays.");
        EndCard();
    }
    page.draw(s);
    ImGui::EndChild();

    ImGui::End();
    ImGui::PopStyleVar();
}

void menu::RenderAlways(bool menuOpen)
{
    game::Snapshot s = game::Get();
    if (!menuOpen)
    {
        DrawWatermark(s);
        g_wasOpen = false;   // replay the fade next time it opens
    }
    DrawToasts(s);
}

void menu::DrawEsp() {}
