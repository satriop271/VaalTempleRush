// VaalTempleRush.cpp — Standalone POEFixer SDK v6 plugin for PoE 2 Vaal Temple (Atziri Rush).
// v0.2.1: "1 Glance, 1 Action" isometric 9x9 Atziri Rush overlay, dwell-filtered tooltip learner,
//         Hub-safe pre/post-run collapse diff logger (board_diffs.jsonl), and deep probe.

#include "VaalTempleAdvisor.h"

#include <imgui.h>
#include <plugin_sdk/PluginSDK.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

std::string NarrowAscii(const std::wstring& ws) {
    std::string out;
    out.reserve(ws.size());
    for (wchar_t wc : ws) {
        out.push_back((wc >= 0x20 && wc < 0x7F) ? static_cast<char>(wc) : '?');
    }
    return out;
}

bool IsPrintableAsciiString(const std::string& s, size_t minLen = 3, size_t maxLen = 140) {
    if (s.size() < minLen || s.size() > maxLen) return false;
    int alphaNum = 0;
    for (unsigned char c : s) {
        if (c < 0x20 || c >= 0x7F) return false;
        if (std::isalnum(c)) ++alphaNum;
    }
    return alphaNum >= 2;
}

bool IsPrintableWideString(const std::wstring& ws, std::string& narrowOut, size_t minLen = 3, size_t maxLen = 140) {
    if (ws.size() < minLen || ws.size() > maxLen) return false;
    int alphaNum = 0;
    narrowOut.clear();
    narrowOut.reserve(ws.size());
    for (wchar_t wc : ws) {
        if (wc < 0x20 || wc >= 0x7F) return false;
        if (std::isalnum(static_cast<unsigned char>(wc))) ++alphaNum;
        narrowOut.push_back(static_cast<char>(wc));
    }
    return alphaNum >= 2;
}

bool LooksLikePtr(uint64_t v) {
    return v >= 0x100000ULL && v <= 0x00007FFFFFFFFFFFULL && (v & 0x7ULL) == 0;
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    }
    return s;
}

std::string SanitizeLine(std::string s, size_t maxLen = 160) {
    for (char& c : s) {
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    }
    if (s.size() > maxLen) s.resize(maxLen);
    return s;
}

std::string ShortRoomTag(const std::string& name, int tier, const char* fallback) {
    if (name.empty()) return fallback;
    std::string tag = name;
    if (tag.size() > 8) tag = tag.substr(0, 8);
    if (tier > 0) tag += " T" + std::to_string(tier);
    return tag;
}

std::string JsonEscape(const std::string& s) {
    return VaalTemple::EscapeJson(s);
}

std::string NowStampFile() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_s(&tm, &tt);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
        tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
        tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

std::string NowIsoUtc() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    gmtime_s(&tm, &tt);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
        tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
        tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

bool ContainsAnyLower(const std::string& hayLower, const std::vector<const char*>& needles) {
    for (const char* n : needles) {
        if (hayLower.find(n) != std::string::npos) return true;
    }
    return false;
}

bool IsIncursionHubArea(const std::string& areaId) {
    return ToLowerAscii(areaId).find("incursionhub") != std::string::npos;
}

bool IsTempleLikeArea(const std::string& areaId, const std::string& areaName) {
    const std::string idLow = ToLowerAscii(areaId);
    // Reject normal Atlas maps (e.g. MapVaalFactory) that contain "vaal" in their areaId!
    if (idLow.rfind("map", 0) == 0) return false;
    static const std::vector<const char*> kKeys = { "incursion", "atziri" };
    return ContainsAnyLower(idLow, kKeys) || ContainsAnyLower(ToLowerAscii(areaName), kKeys);
}

bool IsInterestingTempleEntity(const PluginSDK::Entity& e) {
    if (e.EntityType == PluginSDK::EntityType::AreaTransition ||
        e.EntityType == PluginSDK::EntityType::NPC ||
        e.EntityType == PluginSDK::EntityType::Chest ||
        e.EntityType == PluginSDK::EntityType::Shrine ||
        e.EntityType == PluginSDK::EntityType::OtherImportant) {
        return true;
    }
    if (e.EntitySubtype == PluginSDK::EntitySubtype::PinnacleBoss ||
        e.EntitySubtype == PluginSDK::EntitySubtype::POIMonster ||
        e.EntitySubtype == PluginSDK::EntitySubtype::SpecialNPC) {
        return true;
    }
    if (e.Rarity >= 3) return true;

    static const std::vector<const char*> kPathKeys = {
        "incursion", "temple", "atziri", "architect", "xipocado", "beacon",
        "crystal", "medallion", "console", "altar", "vault", "royal",
        "checkpoint", "portal", "vaal"
    };
    const std::string pathL = ToLowerAscii(NarrowAscii(e.Path));
    const std::string tgtL  = ToLowerAscii(e.TgtPath);
    return ContainsAnyLower(pathL, kPathKeys) || ContainsAnyLower(tgtL, kPathKeys);
}

void ProbePointerStrings(const PluginSDK::MemoryService& mem, uint64_t ptr,
                         std::vector<std::string>& outHits, int maxHops = 2) {
    if (!LooksLikePtr(ptr) || outHits.size() >= 12) return;
    std::string narrow;
    const std::wstring ws0 = mem.ReadWString(static_cast<uintptr_t>(ptr));
    if (IsPrintableWideString(ws0, narrow)) {
        outHits.push_back("w@0=\"" + narrow + "\"");
        return;
    }
    const std::string s0 = mem.ReadString(static_cast<uintptr_t>(ptr));
    if (IsPrintableAsciiString(s0)) {
        outHits.push_back("a@0=\"" + s0 + "\"");
        return;
    }
    if (maxHops < 2) return;

    std::array<uint64_t, 16> sub{};
    if (!mem.Read(static_cast<uintptr_t>(ptr), sub.data(), sizeof(sub))) return;
    for (size_t i = 0; i < sub.size() && outHits.size() < 12; ++i) {
        const uint64_t p2 = sub[i];
        if (!LooksLikePtr(p2)) continue;
        const std::wstring ws1 = mem.ReadWString(static_cast<uintptr_t>(p2));
        if (IsPrintableWideString(ws1, narrow)) {
            char tag[32];
            std::snprintf(tag, sizeof(tag), "w[+0x%zx]=\"", i * 8);
            outHits.push_back(std::string(tag) + narrow + "\"");
            continue;
        }
        const std::string s1 = mem.ReadString(static_cast<uintptr_t>(p2));
        if (IsPrintableAsciiString(s1)) {
            char tag[32];
            std::snprintf(tag, sizeof(tag), "a[+0x%zx]=\"", i * 8);
            outHits.push_back(std::string(tag) + s1 + "\"");
        }
    }
}

struct Settings {
    std::string DataDir             = "E:\\POE Projects\\data\\vaal_temple";
    bool        ShowHud             = true;
    bool        LockHud             = false;
    bool        ShowConsoleOverlay  = true;
    bool        ShowLoopWarnings    = false;
    bool        ShowBufferHints     = true;
    bool        ShowCardBadges      = true;
    bool        ShowTileDebug       = false;
    bool        ShowDevButtons      = false;
    bool        IncludeRectOnlyUi   = true;
    bool        IncludeInvisibleUi  = false;
    bool        AutoLogTempleZones  = true;
    float       HudPosX             = 24.f;
    float       HudPosY             = 120.f;
    float       HudAlpha            = 0.88f;

    void Save(const std::filesystem::path& dir) const {
        const auto p = dir / "config" / "settings.json";
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::trunc);
        if (!out.is_open()) return;
        out << "{\n";
        out << "  \"DataDir\": \""            << JsonEscape(DataDir) << "\",\n";
        out << "  \"ShowHud\": "              << (ShowHud            ? "true" : "false") << ",\n";
        out << "  \"LockHud\": "              << (LockHud            ? "true" : "false") << ",\n";
        out << "  \"ShowConsoleOverlay\": "   << (ShowConsoleOverlay ? "true" : "false") << ",\n";
        out << "  \"ShowLoopWarnings\": "     << (ShowLoopWarnings   ? "true" : "false") << ",\n";
        out << "  \"ShowBufferHints\": "      << (ShowBufferHints    ? "true" : "false") << ",\n";
        out << "  \"ShowCardBadges\": "       << (ShowCardBadges     ? "true" : "false") << ",\n";
        out << "  \"ShowTileDebug\": "        << (ShowTileDebug      ? "true" : "false") << ",\n";
        out << "  \"ShowDevButtons\": "       << (ShowDevButtons     ? "true" : "false") << ",\n";
        out << "  \"IncludeRectOnlyUi\": "    << (IncludeRectOnlyUi  ? "true" : "false") << ",\n";
        out << "  \"IncludeInvisibleUi\": "   << (IncludeInvisibleUi ? "true" : "false") << ",\n";
        out << "  \"AutoLogTempleZones\": "   << (AutoLogTempleZones ? "true" : "false") << ",\n";
        out << "  \"HudPosX\": "              << HudPosX  << ",\n";
        out << "  \"HudPosY\": "              << HudPosY  << ",\n";
        out << "  \"HudAlpha\": "             << HudAlpha << "\n";
        out << "}\n";
    }

    void Load(const std::filesystem::path& dir) {
        const auto p = dir / "config" / "settings.json";
        std::ifstream in(p);
        if (!in.is_open()) return;
        const std::string c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto readBool = [&](const char* key, bool fb) {
            const size_t pos = c.find(std::string("\"") + key + "\"");
            if (pos == std::string::npos) return fb;
            const size_t colon = c.find(':', pos);
            if (colon == std::string::npos) return fb;
            const size_t t = c.find("true", colon);
            const size_t f = c.find("false", colon);
            if (t != std::string::npos && (f == std::string::npos || t < f)) return true;
            if (f != std::string::npos) return false;
            return fb;
        };
        auto readFloat = [&](const char* key, float lo, float hi, float& dst) {
            const size_t pos = c.find(std::string("\"") + key + "\"");
            if (pos == std::string::npos) return;
            const size_t colon = c.find(':', pos);
            if (colon == std::string::npos) return;
            const float v = std::strtof(c.c_str() + colon + 1, nullptr);
            if (v >= lo && v <= hi) dst = v;
        };
        ShowHud            = readBool("ShowHud", ShowHud);
        LockHud            = readBool("LockHud", LockHud);
        ShowConsoleOverlay = readBool("ShowConsoleOverlay", ShowConsoleOverlay);
        ShowLoopWarnings   = readBool("ShowLoopWarnings", ShowLoopWarnings);
        ShowBufferHints    = readBool("ShowBufferHints", ShowBufferHints);
        ShowCardBadges     = readBool("ShowCardBadges", ShowCardBadges);
        ShowTileDebug      = readBool("ShowTileDebug", ShowTileDebug);
        ShowDevButtons     = readBool("ShowDevButtons", ShowDevButtons);
        IncludeRectOnlyUi  = readBool("IncludeRectOnlyUi", IncludeRectOnlyUi);
        IncludeInvisibleUi = readBool("IncludeInvisibleUi", IncludeInvisibleUi);
        AutoLogTempleZones = readBool("AutoLogTempleZones", AutoLogTempleZones);
        readFloat("HudPosX",  0.f, 7680.f, HudPosX);
        readFloat("HudPosY",  0.f, 4320.f, HudPosY);
        readFloat("HudAlpha", 0.15f, 1.0f, HudAlpha);

        const size_t pos = c.find("\"DataDir\"");
        if (pos != std::string::npos) {
            const size_t colon = c.find(':', pos);
            const size_t q1 = (colon != std::string::npos) ? c.find('"', colon + 1) : std::string::npos;
            if (q1 != std::string::npos) {
                std::string val;
                for (size_t i = q1 + 1; i < c.size() && c[i] != '"'; ++i) {
                    if (c[i] == '\\' && i + 1 < c.size()) ++i;
                    val.push_back(c[i]);
                }
                if (!val.empty()) DataDir = std::move(val);
            }
        }
    }
};

} // namespace

class VaalTempleRushPlugin : public PluginSDK::Plugin {
public:
    const char* GetName() const override { return "VaalTempleRush"; }
    bool        WantsOverlay() const override { return true; }

    void OnEnable(bool /*isGameAttached*/) override {
        if (ctx()->ImGuiContext) {
            ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        }
        m_s.Load(DirectoryPath());
        std::snprintf(m_dirBuf, sizeof(m_dirBuf), "%s", m_s.DataDir.c_str());
        m_labels.Load(ResolveDataDir());
        m_labels.roomNames[0][4] = "Entrance";
        m_roomIdMap.Load(ResolveDataDir());
        m_preRunSnap = VaalTemple::LoadPreRunSnapshot(ResolveDataDir());
        m_lastAreaCounter = 0;
        m_pendingTempleZoneDump = false;
        ctx()->Log.Info("VaalTempleRush v0.6.0 enabled (Directed Room Placement + 7-Leaf Atziri Buffer + Lock-All Atziri)");
    }

    void OnDisable() override {
        m_s.Save(DirectoryPath());
        m_labels.Save(ResolveDataDir());
        m_roomIdMap.Save(ResolveDataDir());
        ctx()->Log.Info("VaalTempleRush disabled");
    }

    void SaveSettings() override {
        m_s.Save(DirectoryPath());
        m_labels.Save(ResolveDataDir());
        m_roomIdMap.Save(ResolveDataDir());
    }

    void DrawSettings() override {
        if (ctx()->ImGuiContext) {
            ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        }

        ImGui::TextColored(ImVec4(0.96f, 0.78f, 0.30f, 1.0f), "Vaal Temple Rush — Atziri Advisor & Telemetry (v0.6.0)");
        ImGui::TextDisabled("1-Glance isometric 9x9 overlay + hover tooltip learner + collapse diff logger.");
        ImGui::Separator();

        if (ImGui::InputText("Data folder", m_dirBuf, sizeof(m_dirBuf))) {
            if (m_dirBuf[0] != '\0') m_s.DataDir = m_dirBuf;
        }
        ImGui::Checkbox("Show floating HUD bar", &m_s.ShowHud);
        ImGui::SameLine();
        ImGui::Checkbox("Lock HUD", &m_s.LockHud);
        ImGui::SameLine();
        ImGui::Checkbox("Show Dev buttons (Dump/Arch/Atz)", &m_s.ShowDevButtons);
        ImGui::SliderFloat("HUD Opacity", &m_s.HudAlpha, 0.2f, 1.0f, "%.2f");

        ImGui::Checkbox("Show Temple Console 9x9 isometric overlay", &m_s.ShowConsoleOverlay);
        ImGui::Checkbox("Show 2x2 Loop-Trap warnings (LOOP!)", &m_s.ShowLoopWarnings);
        ImGui::SameLine();
        ImGui::Checkbox("Show flank BUFFER hints", &m_s.ShowBufferHints);
        ImGui::SameLine();
        ImGui::Checkbox("Show Room Card badges", &m_s.ShowCardBadges);
        ImGui::SameLine();
        ImGui::Checkbox("Show tile debug strip on hover", &m_s.ShowTileDebug);

        ImGui::Checkbox("Auto-log Temple zones & collapse diffs (board_diffs.jsonl)", &m_s.AutoLogTempleZones);

        ImGui::Separator();
        if (ImGui::Button("Dump UI + UiRoot Tooltip Probe (Ctrl+Shift+T)")) {
            CaptureFullDump("manual_dump");
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset Learned Tile Labels")) {
            m_labels = VaalTemple::PersistentLabels{};
            m_labels.roomNames[0][4] = "Entrance";
            m_labels.Save(ResolveDataDir());
            m_statusMsg = "Cleared learned board_state.json room labels.";
        }

        ImGui::Text("Area: %s (%s) | Lv %d | Console: %s | Spine: %d/9 | Diffs logged: %d",
            m_areaName.c_str(), m_areaId.c_str(), m_areaLevel,
            m_board.open ? "OPEN" : "closed", m_board.spineOccupied, m_diffCount);
        if (!m_board.lastTooltipDebug.empty()) {
            ImGui::TextDisabled("Last hover tooltip: %s", m_board.lastTooltipDebug.c_str());
        }
        if (!m_statusMsg.empty()) {
            ImGui::TextColored(ImVec4(0.40f, 0.92f, 0.55f, 1.0f), "%s", m_statusMsg.c_str());
        }
    }

    void DrawUI() override {
        if (!ctx()->Game.IsInGame()) {
            ctx()->Overlay.SetWantsOverlayInput(false);
            return;
        }
        if (ctx()->ImGuiContext) {
            ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
        }

        TickZoneTracking();
        TickHotkey();
        UpdateLiveConsoleBoard();
        if (m_board.open && m_s.ShowConsoleOverlay) {
            DrawConsoleOverlay();
        }
        DrawCompactHud();
    }

private:
    std::filesystem::path ResolveDataDir() const {
        if (!m_s.DataDir.empty()) return std::filesystem::path(m_s.DataDir);
        return DirectoryPath() / "data";
    }

    void TickHotkey() {
        const bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0;
        const bool keyT  = (GetAsyncKeyState('T')        & 0x8000) != 0;
        const bool combo = ctrl && shift && keyT;
        if (combo && !m_prevHotkey && (ctx()->Game.IsForeground() || ctx()->Game.IsMenuVisible())) {
            CaptureFullDump("hotkey_dump");
        }
        m_prevHotkey = combo;
    }

    void TickZoneTracking() {
        const auto now = std::chrono::steady_clock::now();
        if (m_lastZonePoll.time_since_epoch().count() != 0 &&
            (now - m_lastZonePoll) < std::chrono::milliseconds(500)) {
            return;
        }
        m_lastZonePoll = now;

        const auto snap = ctx()->Game.GetSnapshot(PluginSDK::EntityType::Player);
        const std::string newAreaId = ctx()->Game.GetAreaId();

        if (snap.AreaChangeCounter != m_lastAreaCounter || newAreaId != m_areaId) {
            if (m_inTempleZone && m_s.AutoLogTempleZones) {
                const double durSec = std::chrono::duration<double>(now - m_zoneEnterTime).count();
                AppendTelemetryLine("zone_exit", "", "", durSec);
            }

            m_lastAreaCounter = snap.AreaChangeCounter;
            m_areaId          = newAreaId;
            m_areaName        = snap.CurrentAreaName;
            m_areaHash        = snap.CurrentAreaHash;
            m_areaLevel       = snap.CurrentAreaLevel;
            m_zoneEnterTime   = now;
            m_isHubArea       = IsIncursionHubArea(m_areaId);
            m_inTempleZone    = IsTempleLikeArea(m_areaId, m_areaName);
            m_pendingTempleZoneDump = m_inTempleZone && !m_isHubArea && m_s.AutoLogTempleZones;
            m_dumpedRoomsRev  = 0;

            if (m_inTempleZone && !m_isHubArea) {
                m_enteredActiveTempleSinceSnap = true;
                m_lastActiveTempleLevel        = m_areaLevel;
                m_lastActiveTempleAreaId       = m_areaId;
            }
            if (m_inTempleZone && m_s.AutoLogTempleZones) {
                AppendTelemetryLine("zone_enter", "", "", 0.0);
            }
        }

        if (m_pendingTempleZoneDump) {
            bool ready = false;
            const uint64_t rev = ctx()->Terrain.GetAreaRoomsRevision(&ready);
            const double elapsed = std::chrono::duration<double>(now - m_zoneEnterTime).count();
            if ((ready && rev != 0 && rev != m_dumpedRoomsRev) || elapsed >= 4.0) {
                m_pendingTempleZoneDump = false;
                m_dumpedRoomsRev = rev;
                const std::string stamp = NowStampFile();
                const std::string zoneFile = DumpZoneJson(stamp, "auto_temple_enter");
                AppendTelemetryLine("auto_temple_zone_dump", "", zoneFile, 0.0);
                m_statusMsg = "Auto-dumped active Temple -> " + zoneFile;
                ctx()->Log.Info(m_statusMsg.c_str());
            }
        }
    }

    uintptr_t FindTempleConsoleRoot() const {
        const auto& ui = ctx()->Ui;
        const uintptr_t root = ui.GetGameUiRoot();
        if (!root) return 0;
        const bool hasCtrl = ui.HasControlNames();
        for (uintptr_t top : ui.GetChildren(root)) {
            if (!top || !ui.IsVisible(top)) continue;
            const auto ch = ui.GetChildren(top);
            if (ch.size() < 8) continue;
            for (uintptr_t sub : ch) {
                if (!sub) continue;
                if (ui.GetChildren(sub).size() == 81 && hasCtrl) {
                    const uintptr_t c0 = ui.GetChildAt(sub, 0);
                    if (c0 && ui.GetControlName(c0) == "(0, 0)") return top;
                }
                for (uintptr_t leaf : ui.GetChildren(sub)) {
                    if (leaf && ui.GetText(leaf) == "Temple Console") return top;
                }
            }
        }
        return 0;
    }

    void UpdateLiveConsoleBoard() {
        const uintptr_t consoleRoot = FindTempleConsoleRoot();
        if (!consoleRoot) {
            m_wasConsoleOpen = false;
            m_board.open = false;
            m_board.consoleRoot = 0;
            m_prevSelectedCardIdx = -1;
            m_lastSelectedCardName.clear();
            m_selectedMedallionIdx = -1;
            m_hoverKind = 0;
            m_hoverId = -1;
            return;
        }

        const auto& ui  = ctx()->Ui;
        const auto& mem = ctx()->Memory;
        const bool hasCtrl = ui.HasControlNames();

        VaalTemple::ConsoleBoard next{};
        next.open = true;
        next.consoleRoot = consoleRoot;
        next.lastTooltipDebug = m_board.lastTooltipDebug;

        std::vector<uintptr_t> rectAddrs;
        rectAddrs.reserve(100);

        struct CellRef { int x; int y; bool isAtziri; size_t rectIdx; };
        std::vector<CellRef> cellRefs;
        cellRefs.reserve(82);

        const auto consoleCh = ui.GetChildren(consoleRoot);
        for (uintptr_t sub : consoleCh) {
            if (!sub) continue;
            const auto sch = ui.GetChildren(sub);
            if (sch.size() == 81) {
                for (size_t i = 0; i < 81; ++i) {
                    const uintptr_t c = sch[i];
                    int gx = static_cast<int>(i / 9), gy = static_cast<int>(i % 9);
                    if (hasCtrl) {
                        const std::string cn = ui.GetControlName(c);
                        int px = -1, py = -1;
                        if (std::sscanf(cn.c_str(), "(%d, %d)", &px, &py) == 2 &&
                            px >= 0 && px < 9 && py >= 0 && py < 9) {
                            gx = px;
                            gy = py;
                        }
                    }
                    auto& cell = next.cells[gx][gy];
                    cell.gx = gx;
                    cell.gy = gy;
                    cell.addr = c;
                    uint64_t emptyTex = 0;
                    if (mem.Read(c + VaalTemple::kOffsetEmptyTileTex, &emptyTex, sizeof(emptyTex))) {
                        cell.occupied = (emptyTex == 0) || (gx == 0 && gy == 4);
                    }
                    uint8_t hov = 0;
                    if (mem.Read(c + VaalTemple::kOffsetHoverFlag, &hov, sizeof(hov))) {
                        cell.hovered = (hov & 1u) != 0;
                    }
                    // Read +0x504..+0x507 in one 32-bit read: [0]=canPlace, [2]=roomTypeId, [3]&0xF=doorMask, &0x20=isLocked, &0x40=isFixedDoors
                    uint32_t cellState = 0;
                    if (mem.Read(c + VaalTemple::kOffsetCanPlace, &cellState, sizeof(cellState))) {
                        cell.canPlace     = (cellState & 0xFFu) != 0;
                        cell.roomTypeId   = static_cast<uint8_t>((cellState >> 16) & 0xFFu);
                        cell.doorMask     = static_cast<uint8_t>((cellState >> 24) & 0x0Fu);
                        cell.isLocked     = ((cellState >> 24) & 0x20u) != 0;
                        cell.isFixedDoors = ((cellState >> 24) & 0x40u) != 0;
                    }
                    if (cell.occupied) {
                        uint64_t texObj = 0, texStrPtr = 0;
                        if (mem.Read(c + VaalTemple::kOffsetTileTex, &texObj, sizeof(texObj)) &&
                            LooksLikePtr(texObj) &&
                            mem.Read(static_cast<uintptr_t>(texObj) + 0x8, &texStrPtr, sizeof(texStrPtr)) &&
                            LooksLikePtr(texStrPtr)) {
                            std::string texName;
                            if (IsPrintableWideString(mem.ReadWString(static_cast<uintptr_t>(texStrPtr)), texName, 4, 180)) {
                                cell.isPathTile = (texName.find("/Path") != std::string::npos);
                            }
                        }
                    }
                    cellRefs.push_back({ gx, gy, false, rectAddrs.size() });
                    rectAddrs.push_back(c);
                }
            } else if (sch.size() == 1 && hasCtrl) {
                const std::string cn = ui.GetControlName(sch[0]);
                if (cn == "(9, 4)") {
                    next.atziriCell.gx = 9;
                    next.atziriCell.gy = 4;
                    next.atziriCell.addr = sch[0];
                    next.atziriCell.occupied = true;
                    uint8_t hov = 0;
                    if (mem.Read(sch[0] + VaalTemple::kOffsetHoverFlag, &hov, sizeof(hov))) {
                        next.atziriCell.hovered = (hov & 1u) != 0;
                    }
                    cellRefs.push_back({ 9, 4, true, rectAddrs.size() });
                    rectAddrs.push_back(sch[0]);
                }
            } else if (sch.size() == 3) {
                const std::string hdr0 = ui.GetText(sch[0]);
                if (hdr0.find("Room Cards") != std::string::npos) {
                    const auto rch = ui.GetChildren(sch[2]);
                    for (size_t i = 0; i < rch.size(); ++i) {
                        VaalTemple::HandCard hc;
                        hc.index = static_cast<int>(i);
                        hc.addr = rch[i];
                        const auto cch = ui.GetChildren(rch[i]);
                        if (!cch.empty() && cch[0]) hc.selected = ui.IsVisible(cch[0]);
                        for (uintptr_t leaf : cch) {
                            const std::string t = SanitizeLine(ui.GetText(leaf), 64);
                            if (!t.empty()) hc.name = t;
                        }
                        uint32_t cardState = 0;
                        if (mem.Read(rch[i] + VaalTemple::kOffsetCardState, &cardState, sizeof(cardState))) {
                            const uint8_t cardTypeId = static_cast<uint8_t>((cardState >> 8) & 0xFFu);
                            const uint8_t cardDoors  = static_cast<uint8_t>((cardState >> 16) & 0x0Fu);
                            if (cardTypeId == 0x01u || ToLowerAscii(hc.name) == "path") {
                                hc.doorMask = cardDoors;
                            } else if (cardTypeId != 0 && !hc.name.empty() &&
                                       m_roomIdMap.Learn(cardTypeId, hc.name)) {
                                m_roomIdMap.Save(ResolveDataDir());
                            }
                        }
                        if (hc.selected) next.selectedCardIdx = static_cast<int>(i);
                        next.cards.push_back(std::move(hc));
                    }
                } else if (hdr0.find("Medallions") != std::string::npos) {
                    std::sscanf(hdr0.c_str(), "Medallions (%d/%d)", &next.medallionsCur, &next.medallionsMax);
                    const auto mch = ui.GetChildren(sch[2]);
                    for (size_t i = 0; i < mch.size(); ++i) {
                        VaalTemple::MedallionSlot ms;
                        ms.index = static_cast<int>(i);
                        ms.addr = mch[i];
                        uint8_t hov = 0;
                        if (mem.Read(mch[i] + VaalTemple::kOffsetHoverFlag, &hov, sizeof(hov))) {
                            ms.hovered = (hov & 1u) != 0;
                        }
                        if (i < m_labels.medallionNames.size()) {
                            ms.learnedName = m_labels.medallionNames[i];
                        }
                        // Ground-truth medallion type from +0x528 icon texture (no hover required!)
                        uint64_t mTexObj = 0, mTexStr = 0;
                        if (mem.Read(mch[i] + VaalTemple::kOffsetMedallionTex, &mTexObj, sizeof(mTexObj)) &&
                            LooksLikePtr(mTexObj) &&
                            mem.Read(static_cast<uintptr_t>(mTexObj) + 0x8, &mTexStr, sizeof(mTexStr)) &&
                            LooksLikePtr(mTexStr)) {
                            std::string texPath;
                            if (IsPrintableWideString(mem.ReadWString(static_cast<uintptr_t>(mTexStr)), texPath, 4, 180)) {
                                const std::string autoName = VaalTemple::MapMedallionTexToName(texPath);
                                if (!autoName.empty()) {
                                    // Always overwrite stale cached medallion labels (e.g. old "Uromoti (...)" after slot changed!)
                                    const std::string autoLow = ToLowerAscii(autoName);
                                    const std::string learnedLow = ToLowerAscii(ms.learnedName);
                                    const bool sameBase = (learnedLow.rfind(autoLow, 0) == 0);
                                    if (!sameBase || ms.learnedName.find('(') == std::string::npos) {
                                        ms.learnedName = autoName;
                                        if (i < m_labels.medallionNames.size() && m_labels.medallionNames[i] != autoName) {
                                            m_labels.medallionNames[i] = autoName;
                                            m_labels.Save(ResolveDataDir());
                                        }
                                    }
                                }
                            }
                        }
                        ms.targetRoom = VaalTemple::ExtractMedallionRoomPayload(ms.learnedName);
                        next.medallions.push_back(std::move(ms));
                    }
                } else {
                    // Bottom bar [8]: [0]->[0] action text, [1]->[0] crystals text
                    const uintptr_t b0 = ui.GetChildAt(sch[0], 0);
                    const uintptr_t b1 = ui.GetChildAt(sch[1], 0);
                    if (b0) {
                        const std::string t0 = SanitizeLine(ui.GetText(b0), 48);
                        if (!t0.empty()) next.actionText = t0;
                    }
                    if (b1) {
                        const std::string t1 = SanitizeLine(ui.GetText(b1), 64);
                        const size_t sp = t1.find_last_of(' ');
                        next.crystalsText = (sp != std::string::npos) ? t1.substr(sp + 1) : t1;
                    }
                }
            }
        }

        const size_t cardRectBase = rectAddrs.size();
        for (const auto& hc : next.cards) rectAddrs.push_back(hc.addr);
        const size_t medRectBase = rectAddrs.size();
        for (const auto& ms : next.medallions) rectAddrs.push_back(ms.addr);

        const auto rects = ui.ComputeScreenRects(rectAddrs);
        auto applyRect = [&](size_t idx, float& rx, float& ry, float& rw, float& rh, bool& ok, uintptr_t fallbackAddr) {
            if (idx < rects.size() && rects[idx].ok && rects[idx].w > 1.f) {
                rx = rects[idx].x; ry = rects[idx].y; rw = rects[idx].w; rh = rects[idx].h; ok = true;
            } else {
                ok = ui.ComputeScreenRect(fallbackAddr, rx, ry, rw, rh) && rw > 1.f;
            }
        };
        for (const auto& cr : cellRefs) {
            auto& dst = cr.isAtziri ? next.atziriCell : next.cells[cr.x][cr.y];
            applyRect(cr.rectIdx, dst.rx, dst.ry, dst.rw, dst.rh, dst.hasRect, dst.addr);
        }
        for (size_t i = 0; i < next.cards.size(); ++i) {
            auto& hc = next.cards[i];
            applyRect(cardRectBase + i, hc.rx, hc.ry, hc.rw, hc.rh, hc.hasRect, hc.addr);
        }
        for (size_t i = 0; i < next.medallions.size(); ++i) {
            auto& ms = next.medallions[i];
            applyRect(medRectBase + i, ms.rx, ms.ry, ms.rw, ms.rh, ms.hasRect, ms.addr);
        }

        // Count occupied cells first so a 0-occupied transient frame never wipes persistent labels
        int nextOccupiedCount = 0;
        for (int x = 0; x < 9; ++x) {
            for (int y = 0; y < 9; ++y) {
                if (next.cells[x][y].occupied) ++nextOccupiedCount;
            }
        }

        // Sync persistent labels, clear vacated cells (only on valid board), and auto-tag newly placed card
        bool labelsDirty = false;
        int newlyOccupiedCount = 0;
        int newlyVacatedCount = 0;
        int newlyX = -1, newlyY = -1;
        for (int x = 0; x < 9; ++x) {
            for (int y = 0; y < 9; ++y) {
                auto& cell = next.cells[x][y];
                if (!cell.occupied) {
                    if (m_wasConsoleOpen && m_board.cells[x][y].occupied) ++newlyVacatedCount;
                    if (nextOccupiedCount >= 1 && !(x == 0 && y == 4) &&
                        (!m_labels.roomNames[x][y].empty() || m_labels.roomTiers[x][y] != 0)) {
                        m_labels.roomNames[x][y].clear();
                        m_labels.roomTiers[x][y] = 0;
                        labelsDirty = true;
                    }
                } else {
                    if (m_wasConsoleOpen && !m_board.cells[x][y].occupied) {
                        ++newlyOccupiedCount;
                        newlyX = x;
                        newlyY = y;
                    }
                    cell.roomName = m_labels.roomNames[x][y];
                    cell.roomTier = m_labels.roomTiers[x][y];
                    if (cell.roomName.empty() && cell.roomTypeId != 0 && !m_roomIdMap.names[cell.roomTypeId].empty()) {
                        cell.roomName = m_roomIdMap.names[cell.roomTypeId];
                    }
                    if (cell.roomName.empty() && cell.isPathTile && !(x == 0 && y == 4)) {
                        cell.roomName = "Path";
                    }
                }
            }
        }
        // Gate placement auto-tagging on a card actually being selected on the immediately preceding frame
        bool roomIdMapDirty = false;
        const bool cardWasSelected = (m_prevSelectedCardIdx >= 0) && !m_lastSelectedCardName.empty();
        if (newlyOccupiedCount == 1 && cardWasSelected && !(newlyX == 0 && newlyY == 4)) {
            m_labels.roomNames[newlyX][newlyY] = m_lastSelectedCardName;
            m_labels.roomTiers[newlyX][newlyY] = (ToLowerAscii(m_lastSelectedCardName) == "path") ? 0 : 1;
            next.cells[newlyX][newlyY].roomName = m_labels.roomNames[newlyX][newlyY];
            next.cells[newlyX][newlyY].roomTier = m_labels.roomTiers[newlyX][newlyY];
            labelsDirty = true;
            if (m_roomIdMap.Learn(next.cells[newlyX][newlyY].roomTypeId, m_lastSelectedCardName)) {
                roomIdMapDirty = true;
            }

            const std::string ev = "room_placed:" + m_lastSelectedCardName + "@(" +
                                   std::to_string(newlyX) + "," + std::to_string(newlyY) + ")";
            AppendTelemetryLine(ev.c_str(), "", "", 0.0);
            m_statusMsg = "Placed " + m_lastSelectedCardName + " at (" +
                          std::to_string(newlyX) + "," + std::to_string(newlyY) + ")";
        }

        const bool prevWasSacrifice = (m_prevSelectedCardIdx >= 0) &&
            (VaalTemple::LookupRoomInfo(m_lastSelectedCardName).role == VaalTemple::RoomRole::ActionSacrifice);

        m_prevSelectedCardIdx = next.selectedCardIdx;
        if (next.selectedCardIdx >= 0 && next.selectedCardIdx < static_cast<int>(next.cards.size())) {
            m_lastSelectedCardName = next.cards[next.selectedCardIdx].name;
        } else {
            m_lastSelectedCardName.clear();
        }

        // Hover tooltip learning via GetUiRoot() with 200ms same-target dwell
        const auto nowTp = std::chrono::steady_clock::now();
        int curHoverKind = 0; // 1 = cell, 2 = medallion
        int curHoverId = -1;
        if (next.selectedCardIdx < 0) {
            for (int x = 0; x < 9 && curHoverKind == 0; ++x) {
                for (int y = 0; y < 9; ++y) {
                    if (next.cells[x][y].occupied && next.cells[x][y].hovered && !(x == 0 && y == 4)) {
                        curHoverKind = 1;
                        curHoverId = x * 9 + y;
                        break;
                    }
                }
            }
        }
        if (curHoverKind == 0) {
            for (const auto& ms : next.medallions) {
                if (ms.hovered && ms.index >= 0 && ms.index < static_cast<int>(m_labels.medallionNames.size())) {
                    curHoverKind = 2;
                    curHoverId = ms.index;
                    break;
                }
            }
        }
        if (curHoverKind != m_hoverKind || curHoverId != m_hoverId) {
            m_hoverKind = curHoverKind;
            m_hoverId = curHoverId;
            m_hoverSince = nowTp;
        } else if (curHoverKind != 0 &&
                   std::chrono::duration_cast<std::chrono::milliseconds>(nowTp - m_hoverSince).count() >= 200) {
            if (curHoverKind == 1) {
                const int hx = curHoverId / 9, hy = curHoverId % 9;
                std::string tName, tRaw;
                int tTier = 0;
                if (VaalTemple::TryExtractHoveredTooltip(ui, false, tName, tTier, tRaw)) {
                    next.lastTooltipDebug = "(" + std::to_string(hx) + "," + std::to_string(hy) + ") " + tRaw;
                    if (!tName.empty() && (m_labels.roomNames[hx][hy] != tName ||
                        (tTier > 0 && m_labels.roomTiers[hx][hy] != tTier))) {
                        m_labels.roomNames[hx][hy] = tName;
                        if (tTier > 0) m_labels.roomTiers[hx][hy] = tTier;
                        next.cells[hx][hy].roomName = tName;
                        next.cells[hx][hy].roomTier = m_labels.roomTiers[hx][hy];
                        labelsDirty = true;
                    }
                    if (!tName.empty() && m_roomIdMap.Learn(next.cells[hx][hy].roomTypeId, tName)) {
                        roomIdMapDirty = true;
                    }
                }
            } else if (curHoverKind == 2 && curHoverId < static_cast<int>(next.medallions.size())) {
                std::string mName, mRaw;
                int dummyTier = 0;
                if (VaalTemple::TryExtractHoveredTooltip(ui, true, mName, dummyTier, mRaw)) {
                    next.lastTooltipDebug = "Med[" + std::to_string(curHoverId) + "] " + mRaw;
                    if (!mName.empty() && m_labels.medallionNames[curHoverId] != mName) {
                        m_labels.medallionNames[curHoverId] = mName;
                        next.medallions[curHoverId].learnedName = mName;
                        labelsDirty = true;
                    }
                }
            }
        }
        if (labelsDirty) m_labels.Save(ResolveDataDir());
        if (roomIdMapDirty) m_roomIdMap.Save(ResolveDataDir());

        // Track clicked targetable medallion with ground-truth auto-clear when 0/81 cells have +0x504==1
        int anyCanPlaceCount = 0;
        for (int x = 0; x < 9; ++x)
            for (int y = 0; y < 9; ++y)
                if (next.cells[x][y].canPlace) ++anyCanPlaceCount;

        const bool lbtn = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        const bool lbtnEdge = lbtn && !m_prevLbtn;
        m_prevLbtn = lbtn;
        const bool rbtn = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        const bool esc  = (GetAsyncKeyState(VK_ESCAPE)  & 0x8000) != 0;

        if (next.selectedCardIdx >= 0 || rbtn || esc || newlyOccupiedCount > 0 || newlyVacatedCount > 0) {
            m_selectedMedallionIdx = -1;
        } else if (lbtnEdge) {
            int clickedMed = -1;
            for (const auto& ms : next.medallions) {
                const auto tm = VaalTemple::GetMedallionTargetMode(ms.learnedName);
                if (ms.hovered && (tm == VaalTemple::TargetMode::EmptyCell ||
                                   tm == VaalTemple::TargetMode::OccupiedCell || !ms.targetRoom.empty())) {
                    clickedMed = ms.index;
                    break;
                }
            }
            if (clickedMed >= 0) {
                m_selectedMedallionIdx = (m_selectedMedallionIdx == clickedMed) ? -1 : clickedMed;
            } else {
                // Clicked anywhere outside a medallion -> clear selection!
                m_selectedMedallionIdx = -1;
            }
        } else if (m_selectedMedallionIdx >= 0 && !lbtn && anyCanPlaceCount == 0) {
            // Ground-truth auto-clear: PoE 2 has 0 cells highlighted -> medallion is NOT active!
            m_selectedMedallionIdx = -1;
        }

        if (m_selectedMedallionIdx >= 0 && m_selectedMedallionIdx < static_cast<int>(next.medallions.size())) {
            next.selectedMedallionIdx = m_selectedMedallionIdx;
            next.medallions[m_selectedMedallionIdx].selected = true;
        } else {
            m_selectedMedallionIdx = -1;
        }

        // Enable ground-truth +0x504 canPlace filtering, +0x507 door bitmask BFS, and card-verified Architect Console mode
        next.isArchitectConsole = !m_isHubArea && m_inTempleZone && VaalTemple::LooksLikeArchitectHand(next);
        next.hasCanPlaceData    = (next.selectedCardIdx >= 0) || (next.selectedMedallionIdx >= 0);
        next.hasDoorMasks       = (next.cells[0][4].doorMask != 0);

        VaalTemple::AnalyzeBoard(next);

        // Pre/Post-run automatic collapse diff check (debounced 2s so 1-by-1 collapse animations log 1 combined diff!)
        const auto curSnap = VaalTemple::MakeSnapshot(next, NowIsoUtc());
        if (m_isHubArea && curSnap.valid) {
            const auto nowDiff = std::chrono::steady_clock::now();
            const bool isSacrificeDelete = prevWasSacrifice && (m_preRunSnap.occupiedCount - curSnap.occupiedCount == 1);
            if (m_s.AutoLogTempleZones && m_preRunSnap.valid && !isSacrificeDelete &&
                curSnap.occupiedCount < m_preRunSnap.occupiedCount) {
                if (!m_pendingCollapseActive) {
                    m_pendingCollapseBase = m_preRunSnap;
                    m_pendingCollapseActive = true;
                }
                m_lastCollapseDropTime = nowDiff;
                m_enteredActiveTempleSinceSnap = false;
            } else if (m_pendingCollapseActive &&
                       (curSnap.occupiedCount > m_preRunSnap.occupiedCount ||
                        std::chrono::duration_cast<std::chrono::milliseconds>(nowDiff - m_lastCollapseDropTime).count() >= 2000)) {
                const auto& endSnap = (curSnap.occupiedCount > m_preRunSnap.occupiedCount) ? m_preRunSnap : curSnap;
                const int del = VaalTemple::AppendCollapseDiffJsonl(
                    ResolveDataDir(), m_pendingCollapseBase, endSnap,
                    m_lastActiveTempleLevel, m_lastActiveTempleAreaId);
                if (del > 0) {
                    ++m_diffCount;
                    m_statusMsg = "Logged collapse diff: -" + std::to_string(del) +
                                  " rooms -> board_diffs.jsonl";
                    ctx()->Log.Info(m_statusMsg.c_str());
                }
                m_pendingCollapseActive = false;
            }
            const bool occChanged = !m_preRunSnap.valid || (curSnap.occupiedCount != m_preRunSnap.occupiedCount);
            m_preRunSnap = curSnap;
            if (occChanged) {
                VaalTemple::SavePreRunSnapshot(ResolveDataDir(), m_preRunSnap);
            }
        }

        m_board = std::move(next);
        m_wasConsoleOpen = true;
    }

    void DrawConsoleOverlay() {
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (!dl) return;

        // Determine active card or medallion role for contextual board filtering
        const bool cardSelected = (m_board.selectedCardIdx >= 0 &&
                                   m_board.selectedCardIdx < static_cast<int>(m_board.cards.size())) ||
                                  (m_board.selectedMedallionIdx >= 0 &&
                                   m_board.selectedMedallionIdx < static_cast<int>(m_board.medallions.size()));
        VaalTemple::RoomRole activeRole = VaalTemple::RoomRole::Unknown;
        if (m_board.selectedMedallionIdx >= 0 && m_board.selectedMedallionIdx < static_cast<int>(m_board.medallions.size())) {
            const auto& sm = m_board.medallions[m_board.selectedMedallionIdx];
            activeRole = sm.targetRoom.empty() ? VaalTemple::RoomRole::RewardLeaf : VaalTemple::ClassifyRoomName(sm.targetRoom);
        } else if (m_board.selectedCardIdx >= 0 && m_board.selectedCardIdx < static_cast<int>(m_board.cards.size())) {
            activeRole = m_board.cards[m_board.selectedCardIdx].role;
        } else if (m_board.bestCardIdx >= 0 && m_board.bestCardIdx < static_cast<int>(m_board.cards.size())) {
            activeRole = m_board.cards[m_board.bestCardIdx].role;
        }

        float boardMinY = 1e9f, boardMinX = 1e9f, boardMaxX = -1e9f;

        // 1. Draw 9x9 isometric cell guides ("1 Glance, 1 Action": never cover occupied tile centers!)
        for (int x = 0; x < 9; ++x) {
            for (int y = 0; y < 9; ++y) {
                const auto& c = m_board.cells[x][y];
                if (!c.hasRect) continue;
                boardMinY = (std::min)(boardMinY, c.ry);
                boardMinX = (std::min)(boardMinX, c.rx);
                boardMaxX = (std::max)(boardMaxX, c.rx + c.rw);

                const bool isPrimary = (x == m_board.primaryTargetX && y == m_board.primaryTargetY);

                if (c.occupied) {
                    if (isPrimary && m_board.activeTargetMode == VaalTemple::TargetMode::OccupiedCell) {
                        // Occupied #1 target (SACRIFICE #1 / UPGRADE #1 / LOCK #1): bright border + top tag, clear center
                        const ImU32 pCol = (activeRole == VaalTemple::RoomRole::ActionSacrifice)
                            ? IM_COL32(255, 195, 55, 250) : IM_COL32(65, 255, 135, 250);
                        VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                            IM_COL32(255, 220, 80, 26), pCol, 3.0f, 0.90f, nullptr);
                        const ImVec2 tsz = ImGui::CalcTextSize(m_board.primaryTargetTag.c_str());
                        const ImVec2 tp(c.rx + c.rw * 0.5f - tsz.x * 0.5f, c.ry - 2.f);
                        dl->AddRectFilled(ImVec2(tp.x - 4.f, tp.y - 1.f), ImVec2(tp.x + tsz.x + 4.f, tp.y + tsz.y + 1.f),
                                          IM_COL32(12, 15, 20, 230), 3.0f);
                        dl->AddText(tp, pCol, m_board.primaryTargetTag.c_str());
                        continue;
                    }
                    // Thin non-obstructive outline only — preserves native room icons and doorways
                    if (c.isDisconnectedTarget) {
                        VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                            0, IM_COL32(255, 205, 65, 200), 1.8f, 0.90f, nullptr);
                    } else if (y == 4) {
                        const ImU32 bCol = c.isBridge ? IM_COL32(245, 210, 65, 165) : IM_COL32(70, 230, 130, 155);
                        VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                            0, bCol, 1.5f, 0.90f, nullptr);
                    }
                    continue;
                }

                // Empty cells: State 0 (cards.empty()) or OccupiedCell mode draws nothing noisy on empty tiles
                if (m_board.readyToRun || m_board.activeTargetMode == VaalTemple::TargetMode::OccupiedCell) continue;

                if (isPrimary) {
                    // Semantic Color #1: Bright Green = CLICK HERE
                    VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                        IM_COL32(45, 245, 120, 52), IM_COL32(65, 255, 135, 250), 3.0f, 0.88f,
                        m_board.primaryTargetTag.c_str(), IM_COL32(235, 255, 240, 255));
                    continue;
                }

                // When no card is selected (State 1), keep the board ultra-clean (only primary #1 target)
                if (!cardSelected) continue;

                // State 2: Card-contextual secondary hints (max 3 semantic colors)
                if (activeRole == VaalTemple::RoomRole::AvoidSpine && y == 4) {
                    // Semantic Color #3: Red = AVOID
                    VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                        IM_COL32(245, 55, 55, 32), IM_COL32(255, 75, 75, 220), 2.0f, 0.84f, "NO SPINE");
                    continue;
                }

                switch (c.hint) {
                    case VaalTemple::EmptyHint::SpineLater:
                        if (activeRole == VaalTemple::RoomRole::Path) {
                            VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                                IM_COL32(45, 220, 115, 16), IM_COL32(65, 235, 135, 120), 1.4f, 0.84f, nullptr);
                        }
                        break;
                    case VaalTemple::EmptyHint::BridgeStep:
                        if (activeRole == VaalTemple::RoomRole::Path) {
                            VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                                IM_COL32(255, 205, 55, 32), IM_COL32(255, 220, 75, 210), 2.0f, 0.86f, c.hintTag.c_str());
                        }
                        break;
                    case VaalTemple::EmptyHint::UpgradeAdj:
                        if (activeRole == VaalTemple::RoomRole::Fodder || activeRole == VaalTemple::RoomRole::RewardLeaf) {
                            VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                                IM_COL32(255, 195, 45, 34), IM_COL32(255, 210, 65, 220), 2.0f, 0.86f, "UPGRADE");
                        }
                        break;
                    case VaalTemple::EmptyHint::FlankBuffer:
                        if (m_s.ShowBufferHints && activeRole != VaalTemple::RoomRole::Path) {
                            VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                                IM_COL32(55, 210, 245, 20), IM_COL32(75, 225, 255, 165), 1.5f, 0.82f, "BAIT");
                        }
                        break;
                    case VaalTemple::EmptyHint::LoopTrap:
                        if (m_s.ShowLoopWarnings) {
                            VaalTemple::DrawIsoCellDiamond(dl, c.rx, c.ry, c.rw, c.rh,
                                IM_COL32(245, 55, 55, 24), IM_COL32(255, 75, 75, 190), 1.8f, 0.82f, "LOOP!");
                        }
                        break;
                    default:
                        break;
                }
            }
        }

        // 2. Draw Atziri's Chamber (9, 4) — door-verified "ATZIRI READY" when +0x507 door bitmasks confirm East door!
        if (m_board.atziriCell.hasRect) {
            const auto& a = m_board.atziriCell;
            const bool ready = m_board.atziriCell.inEntranceComp;
            const ImU32 col = ready ? IM_COL32(90, 255, 145, 240) : IM_COL32(255, 185, 75, 200);
            const char* lbl = ready ? (m_board.hasDoorMasks ? "ATZIRI READY" : "SPINE 9/9") : nullptr;
            VaalTemple::DrawIsoCellDiamond(dl, a.rx, a.ry, a.rw, a.rh, 0, col, 2.2f, 0.90f, lbl);
        }

        // 3. Draw Room Card role badges on the left card strip
        if (m_s.ShowCardBadges) {
            for (int i = 0; i < static_cast<int>(m_board.cards.size()); ++i) {
                const auto& card = m_board.cards[i];
                if (!card.hasRect || card.advice.empty()) continue;
                const bool isBest = (!cardSelected && i == m_board.bestCardIdx);
                ImU32 col = IM_COL32(185, 205, 225, 200);
                if (isBest || card.selected) col = IM_COL32(75, 255, 140, 250);
                else if (card.role == VaalTemple::RoomRole::AvoidSpine) col = IM_COL32(255, 85, 85, 240);
                else if (card.role == VaalTemple::RoomRole::RoyalAccess || card.role == VaalTemple::RoomRole::RewardLeaf) {
                    col = IM_COL32(255, 210, 75, 220);
                } else if (card.role == VaalTemple::RoomRole::Fodder) {
                    col = IM_COL32(85, 225, 255, 215);
                }

                const ImVec2 tsz = ImGui::CalcTextSize(card.advice.c_str());
                const ImVec2 bp(card.rx + 12.f, card.ry + 8.f);
                dl->AddRectFilled(ImVec2(bp.x - 4.f, bp.y - 2.f),
                                  ImVec2(bp.x + tsz.x + 4.f, bp.y + tsz.y + 2.f),
                                  IM_COL32(12, 15, 20, 225), 3.0f);
                dl->AddRect(ImVec2(bp.x - 4.f, bp.y - 2.f),
                            ImVec2(bp.x + tsz.x + 4.f, bp.y + tsz.y + 2.f), col, 3.0f, 0, isBest ? 2.0f : 1.0f);
                dl->AddText(bp, col, card.advice.c_str());
            }
        }

        // 4. Medallion micro-hints + bright green highlight for REROLL #1 / USE #1 / BURN SLOT / LOCK #1 + priority guide
        float medMaxX = 0.f, medMaxY = 0.f;
        for (int i = 0; i < static_cast<int>(m_board.medallions.size()); ++i) {
            const auto& ms = m_board.medallions[i];
            if (!ms.hasRect) continue;
            if (ms.rx + ms.rw > medMaxX) medMaxX = ms.rx + ms.rw;
            if (ms.ry + ms.rh > medMaxY) medMaxY = ms.ry + ms.rh;
            const bool isBestMed = (i == m_board.bestMedallionIdx) && !m_board.bestMedallionTag.empty();
            if (isBestMed || ms.selected) {
                const bool isBurn = (!ms.selected && m_board.bestMedallionTag == "BURN SLOT");
                const ImU32 hiCol = isBurn ? IM_COL32(255, 175, 65, 250) : IM_COL32(75, 255, 140, 250);
                dl->AddRect(ImVec2(ms.rx - 2.f, ms.ry - 2.f), ImVec2(ms.rx + ms.rw + 2.f, ms.ry + ms.rh + 2.f),
                            hiCol, 5.0f, 0, 3.0f);
                const char* tag = ms.selected ? "ACTIVE" : m_board.bestMedallionTag.c_str();
                const ImVec2 bsz = ImGui::CalcTextSize(tag);
                const ImVec2 bp(ms.rx + ms.rw * 0.5f - bsz.x * 0.5f, ms.ry - bsz.y - 4.f);
                dl->AddRectFilled(ImVec2(bp.x - 4.f, bp.y - 2.f), ImVec2(bp.x + bsz.x + 4.f, bp.y + bsz.y + 2.f),
                                  IM_COL32(12, 24, 16, 235), 3.0f);
                dl->AddRect(ImVec2(bp.x - 4.f, bp.y - 2.f), ImVec2(bp.x + bsz.x + 4.f, bp.y + bsz.y + 2.f),
                            hiCol, 3.0f);
                dl->AddText(bp, isBurn ? IM_COL32(255, 230, 175, 255) : IM_COL32(195, 255, 210, 255), tag);
            }
            if (ms.learnedName.empty()) continue;
            const std::string hint = VaalTemple::GetMedallionHint(ms.learnedName);
            if (hint.empty()) continue;
            const ImVec2 tsz = ImGui::CalcTextSize(hint.c_str());
            const ImVec2 mp(ms.rx + ms.rw * 0.5f - tsz.x * 0.5f, ms.ry + ms.rh + 2.f);
            dl->AddRectFilled(ImVec2(mp.x - 3.f, mp.y - 1.f), ImVec2(mp.x + tsz.x + 3.f, mp.y + tsz.y + 1.f),
                              IM_COL32(12, 15, 20, 215), 3.0f);
            dl->AddText(mp, IM_COL32(255, 215, 95, 240), hint.c_str());
        }
        if (m_board.medallionsMax > 0 && m_board.medallionsCur >= m_board.medallionsMax &&
            !m_board.medallions.empty() && m_board.medallions[0].hasRect) {
            const char* warn = "MEDALLIONS FULL (Burn Quipolatl / overflow first)";
            const ImVec2 tsz = ImGui::CalcTextSize(warn);
            const float wx = (std::max)(20.f, m_board.medallions[0].rx + m_board.medallions[0].rw - tsz.x - 8.f);
            const float wy = m_board.medallions[0].ry - 62.f;
            dl->AddRectFilled(ImVec2(wx - 6.f, wy - 3.f), ImVec2(wx + tsz.x + 6.f, wy + tsz.y + 3.f),
                              IM_COL32(45, 16, 16, 230), 4.0f);
            dl->AddRect(ImVec2(wx - 6.f, wy - 3.f), ImVec2(wx + tsz.x + 6.f, wy + tsz.y + 3.f),
                        IM_COL32(255, 110, 80, 240), 4.0f);
            dl->AddText(ImVec2(wx, wy), IM_COL32(255, 195, 120, 255), warn);
        }
        // Compact Atziri-Rush Medallion Priority Guide (shown ONLY while Temple Console / Layout is open)
        if (boardMinY < 1e8f) {
            static constexpr const char* kGuideLines[4] = {
                "MEDALLION GUIDE (Atziri Rush)",
                "KEEP: Puhuarte | Juatalotli (Atziri) | Uromoti",
                "USE:  Hayoxi (+Crys) | Xipocado (+Loot)",
                "BURN @5-6: Quipolatl -> Estazunti (non-Atz)"
            };
            static constexpr ImU32 kGuideCols[4] = {
                IM_COL32(250, 215, 115, 255),
                IM_COL32(125, 245, 165, 245),
                IM_COL32(115, 225, 255, 245),
                IM_COL32(255, 185, 95, 245)
            };
            float boxW = 0.f, lineH = 0.f;
            for (const char* ln : kGuideLines) {
                const ImVec2 sz = ImGui::CalcTextSize(ln);
                if (sz.x > boxW) boxW = sz.x;
                if (sz.y > lineH) lineH = sz.y;
            }
            const float padX = 8.f, padY = 6.f, gapY = 3.f;
            const float boxH = padY * 2.f + 4.f * lineH + 3.f * gapY;
            const ImVec2 disp = ImGui::GetIO().DisplaySize;
            const float anchorRight = (medMaxX > 0.f) ? medMaxX : (disp.x - 18.f);
            const float gx = (std::max)(16.f, anchorRight - boxW - padX * 2.f);
            const float rawGy = (medMaxY > 0.f) ? (medMaxY + 26.f) : (disp.y - boxH - 24.f);
            const float gy = (std::min)(rawGy, (std::max)(40.f, disp.y - boxH - 14.f));
            dl->AddRectFilled(ImVec2(gx, gy), ImVec2(gx + boxW + padX * 2.f, gy + boxH),
                              IM_COL32(10, 13, 20, 225), 5.0f);
            dl->AddRect(ImVec2(gx, gy), ImVec2(gx + boxW + padX * 2.f, gy + boxH),
                        IM_COL32(120, 155, 195, 180), 5.0f, 0, 1.2f);
            for (int li = 0; li < 4; ++li) {
                dl->AddText(ImVec2(gx + padX, gy + padY + li * (lineH + gapY)), kGuideCols[li], kGuideLines[li]);
            }
        }

        // 5. Dynamic minY 1-line action header above the isometric board
        if (boardMinY < 1e8f && !m_board.phaseBanner.empty()) {
            const ImVec2 tsz = ImGui::CalcTextSize(m_board.phaseBanner.c_str());
            const float centerX = (boardMinX + boardMaxX) * 0.5f;
            const float bx = (std::max)(20.f, centerX - tsz.x * 0.5f);
            const float by = (std::max)(36.f, boardMinY - 34.f);
            const ImU32 borderCol = m_board.readyToRun
                ? IM_COL32(75, 255, 140, 240)
                : (m_board.spineComplete ? IM_COL32(85, 225, 255, 230) : IM_COL32(255, 205, 65, 235));
            dl->AddRectFilled(ImVec2(bx - 10.f, by - 4.f), ImVec2(bx + tsz.x + 10.f, by + tsz.y + 4.f),
                              IM_COL32(12, 15, 22, 235), 4.0f);
            dl->AddRect(ImVec2(bx - 10.f, by - 4.f), ImVec2(bx + tsz.x + 10.f, by + tsz.y + 4.f),
                        borderCol, 4.0f, 0, 1.5f);
            dl->AddText(ImVec2(bx, by), IM_COL32(248, 245, 235, 255), m_board.phaseBanner.c_str());

            // 6. Optional 1-line hover tile debug strip (Settings -> Show tile debug strip on hover)
            if (m_s.ShowTileDebug) {
                const VaalTemple::GridCell* hc = nullptr;
                for (int x = 0; x < 9 && !hc; ++x)
                    for (int y = 0; y < 9; ++y)
                        if (m_board.cells[x][y].hovered) { hc = &m_board.cells[x][y]; break; }
                if (!hc && m_board.atziriCell.hovered) hc = &m_board.atziriCell;
                if (hc) {
                    char dbg[192];
                    const std::string doors = VaalTemple::FormatDoorMask(hc->doorMask);
                    const std::string detail = hc->occupied
                        ? (hc->roomName.empty() ? "(unnamed)" : hc->roomName)
                        : (hc->hintTag.empty() ? "empty" : hc->hintTag);
                    std::snprintf(dbg, sizeof(dbg), "(%d,%d) occ=%d id=0x%02x d=%s lk=%d fx=%d cp=%d conn=%d | %s",
                        hc->gx, hc->gy, hc->occupied ? 1 : 0, static_cast<unsigned>(hc->roomTypeId),
                        doors.c_str(), hc->isLocked ? 1 : 0, hc->isFixedDoors ? 1 : 0, hc->canPlace ? 1 : 0, hc->inEntranceComp ? 1 : 0, detail.c_str());
                    const ImVec2 dsz = ImGui::CalcTextSize(dbg);
                    const float dx = (std::max)(20.f, centerX - dsz.x * 0.5f);
                    const float dy = by + tsz.y + 8.f;
                    dl->AddRectFilled(ImVec2(dx - 8.f, dy - 2.f), ImVec2(dx + dsz.x + 8.f, dy + dsz.y + 2.f),
                                      IM_COL32(10, 14, 22, 230), 3.0f);
                    dl->AddRect(ImVec2(dx - 8.f, dy - 2.f), ImVec2(dx + dsz.x + 8.f, dy + dsz.y + 2.f),
                                IM_COL32(140, 200, 255, 210), 3.0f);
                    dl->AddText(ImVec2(dx, dy), IM_COL32(215, 235, 255, 255), dbg);
                }
            }
        }
    }

    void CaptureFullDump(const char* tag) {
        const std::string stamp     = NowStampFile();
        if (m_board.open) {
            VaalTemple::SaveAdvisorSnapshotFiles(ResolveDataDir(), stamp, NowIsoUtc(), m_board);
        }
        const std::string uiFile    = DumpUiTree(stamp, tag);
        const std::string zoneFile  = DumpZoneJson(stamp, tag);
        const std::string probeFile = DumpConsoleDeepProbe(stamp, tag);
        AppendTelemetryLine(tag, probeFile.empty() ? uiFile : (uiFile + ";" + probeFile), zoneFile, 0.0);
        ++m_captureCount;
        m_statusMsg = std::string("[") + tag + "] Saved latest_snapshot.txt + " + uiFile
                    + (probeFile.empty() ? "" : (" + " + probeFile));
        ctx()->Log.Info(m_statusMsg.c_str());
    }

    void LogSimpleEvent(const char* tag) {
        const double durSec = m_inTempleZone
            ? std::chrono::duration<double>(std::chrono::steady_clock::now() - m_zoneEnterTime).count()
            : 0.0;
        AppendTelemetryLine(tag, "", "", durSec);
        m_statusMsg = std::string("Logged event: ") + tag + " (Lv " + std::to_string(m_areaLevel) + ")";
        ctx()->Log.Info(m_statusMsg.c_str());
    }

    std::string DumpConsoleDeepProbe(const std::string& stamp, const char* tag) {
        const uintptr_t consoleRoot = FindTempleConsoleRoot();
        if (!consoleRoot) return "";

        const auto dir = ResolveDataDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::string fname = std::string("console_probe_") + tag + "_" + stamp + ".txt";
        std::ofstream out(dir / fname, std::ios::trunc);
        if (!out.is_open()) return "";

        const auto& ui  = ctx()->Ui;
        const auto& mem = ctx()->Memory;
        const bool hasCtrl = ui.HasControlNames();

        out << "# VaalTempleRush v0.2.2-probe Deep Console + Ground-Truth Memory Probe | tag=" << tag
            << " | utc=" << NowIsoUtc()
            << " | consoleAddr=0x" << std::hex << consoleRoot << std::dec << "\n\n";

        auto dumpSubtreeAll = [&](const char* sectionName, uintptr_t startNode, int maxDepth, bool visibleOnly) {
            out << "=== SUBTREE: " << sectionName << " (0x" << std::hex << startNode << std::dec << ") ===\n";
            if (!startNode) { out << "(null)\n\n"; return; }
            int count = 0;
            auto walk = [&](auto&& self, uintptr_t n, int d, int idx) -> void {
                if (!n || d > maxDepth || count >= 3000) return;
                const bool vis = ui.IsVisible(n);
                if (visibleOnly && !vis) return;
                const auto el  = ui.Read(n);
                const std::string ctrl = hasCtrl ? SanitizeLine(ui.GetControlName(n)) : "";
                const std::string sid  = SanitizeLine(ui.GetStringId(n));
                const std::string txt  = SanitizeLine(ui.GetText(n));
                const auto ch          = ui.GetChildren(n);
                float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
                const bool hasR = ui.ComputeScreenRect(n, x, y, w, h);

                for (int i = 0; i < d; ++i) out << "  ";
                out << "[" << idx << "] @0x" << std::hex << n << std::dec << (vis ? " VIS" : " HID");
                if (!ctrl.empty()) out << " ctrl=\"" << ctrl << "\"";
                if (!sid.empty())  out << " id=\""   << sid  << "\"";
                if (!txt.empty())  out << " txt=\""  << txt  << "\"";
                if (hasR) {
                    out << " rect=(" << static_cast<int>(x) << "," << static_cast<int>(y)
                        << "," << static_cast<int>(w) << "x" << static_cast<int>(h) << ")";
                }
                if (el.Valid) {
                    out << " t=" << el.ElementType << " f=0x" << std::hex << el.Flags << std::dec;
                }
                out << " ch=" << ch.size() << "\n";
                ++count;
                for (size_t i = 0; i < ch.size() && count < 3000; ++i) {
                    self(self, ch[i], d + 1, static_cast<int>(i));
                }
            };
            walk(walk, startNode, 0, 0);
            out << "\n";
        };

        // 1. Dump ALL non-GameUiRoot branches of GetUiRoot() (where PoE 2 attaches active hover tooltips!)
        const uintptr_t uiRoot   = ui.GetUiRoot();
        const uintptr_t gameRoot = ui.GetGameUiRoot();
        if (uiRoot) {
            const auto topCh = ui.GetChildren(uiRoot);
            out << "# UiRoot=0x" << std::hex << uiRoot << " GameUiRoot=0x" << gameRoot
                << std::dec << " topChildren=" << topCh.size() << "\n\n";
            for (size_t i = 0; i < topCh.size(); ++i) {
                if (topCh[i] && topCh[i] != gameRoot) {
                    const std::string lbl = "UiRootChild[" + std::to_string(i) + "]";
                    dumpSubtreeAll(lbl.c_str(), topCh[i], 14, false);
                }
            }
        }

        dumpSubtreeAll("TempleConsole", consoleRoot, 6, true);

        // 2. Extended container vector scan on TempleConsoleRoot up to 0x2000 bytes
        out << "=== EXTENDED CONTAINER PROBE: TempleConsoleRoot (0x2000 bytes) ===\n";
        std::vector<uint64_t> bigBuf(1024, 0);
        if (mem.Read(consoleRoot, bigBuf.data(), bigBuf.size() * sizeof(uint64_t))) {
            for (size_t q = 0x100 / 8; q + 2 < bigBuf.size(); ++q) {
                const uint64_t b = bigBuf[q], e = bigBuf[q + 1], c = bigBuf[q + 2];
                if (LooksLikePtr(b) && e >= b && c >= e && (e - b) >= 24 && (e - b) <= 65536 && (c - b) <= 131072) {
                    out << "  vec? +0x" << std::hex << (q * 8)
                        << " begin=0x" << b << " bytes=" << std::dec << (e - b) << " cap=" << (c - b);
                    std::array<uint64_t, 64> vdata{};
                    const size_t toRead = (std::min)(static_cast<size_t>(e - b), sizeof(vdata));
                    if (mem.Read(static_cast<uintptr_t>(b), vdata.data(), toRead)) {
                        int hits = 0;
                        for (size_t k = 0; k < toRead / 8 && hits < 12; ++k) {
                            std::vector<std::string> local;
                            ProbePointerStrings(mem, vdata[k], local, 2);
                            for (const auto& h : local) {
                                out << " [v+0x" << std::hex << (k * 8) << std::dec << "]:" << h;
                                if (++hits >= 12) break;
                            }
                        }
                    }
                    out << "\n";
                }
            }
        }

        // 3. 1-Shot Ground-Truth Probe: canPlace diff, +0x458 identity, occupied cells, CanvasChild6, medallions
        const auto conCh = ui.GetChildren(consoleRoot);
        std::vector<uintptr_t> gridCells;
        uintptr_t canvasChild6 = (conCh.size() > 6) ? conCh[6] : 0;
        std::vector<uintptr_t> medSlots;
        for (uintptr_t sub : conCh) {
            if (!sub) continue;
            const auto sch = ui.GetChildren(sub);
            if (sch.size() == 81) {
                gridCells = sch;
            } else if (sch.size() == 3 && ui.GetText(sch[0]).find("Medallions") != std::string::npos) {
                medSlots = ui.GetChildren(sch[2]);
            }
        }

        // 3a. Empty-cell diff (+0x000..+0x700, 4-byte stride) vs (0,0) to expose PoE 2's canPlace highlight
        if (gridCells.size() == 81) {
            out << "\n=== PROBE 3A: EMPTY-CELL DIFF vs (0,0) (+0x000..+0x700) ===\n";
            std::vector<uint32_t> refBuf(0x700 / 4, 0);
            if (mem.Read(gridCells[0], refBuf.data(), 0x700)) {
                std::unordered_map<uint32_t, int> diffFreq;
                struct CellDiff { int idx; std::vector<std::pair<uint32_t, uint32_t>> diffs; };
                std::vector<CellDiff> samples;
                for (size_t i = 1; i < 81; ++i) {
                    uint64_t emptyTex = 0;
                    if (!mem.Read(gridCells[i] + VaalTemple::kOffsetEmptyTileTex, &emptyTex, 8) || emptyTex == 0) continue;
                    std::vector<uint32_t> cur(0x700 / 4, 0);
                    if (!mem.Read(gridCells[i], cur.data(), 0x700)) continue;
                    CellDiff cd{ static_cast<int>(i), {} };
                    for (uint32_t off = 0x380; off < 0x700; off += 4) {
                        if (cur[off / 4] != refBuf[off / 4]) {
                            diffFreq[off]++;
                            if (cd.diffs.size() < 24) cd.diffs.push_back({ off, cur[off / 4] });
                        }
                    }
                    if (!cd.diffs.empty() && samples.size() < 25) samples.push_back(std::move(cd));
                }
                out << "  Diff offsets frequency (in 0x380..0x700 across empty cells):";
                for (const auto& [off, cnt] : diffFreq) {
                    if (cnt < 60) out << " +0x" << std::hex << off << "(" << std::dec << cnt << ")";
                }
                out << "\n";
                for (const auto& cd : samples) {
                    out << "  empty(" << (cd.idx / 9) << "," << (cd.idx % 9) << "):";
                    for (const auto& [off, val] : cd.diffs) {
                        if (diffFreq[off] < 60) {
                            out << " +0x" << std::hex << off << "=0x" << val << std::dec;
                        }
                    }
                    out << "\n";
                }
            }

            // 3b. Occupied cells (+0x380..+0x700) pointer strings + +0x504 canPlace check
            out << "\n=== PROBE 3B: OCCUPIED CELLS (+0x380..+0x700) ===\n";
            out << "  Occupied cells with +0x504 != 0:";
            for (size_t i = 0; i < 81; ++i) {
                uint64_t emptyTex = 1;
                if (!mem.Read(gridCells[i] + VaalTemple::kOffsetEmptyTileTex, &emptyTex, 8)) continue;
                if (emptyTex != 0 && i != 4) continue;
                uint32_t cp = 0;
                if (mem.Read(gridCells[i] + VaalTemple::kOffsetCanPlace, &cp, 4) && cp != 0) {
                    out << " (" << (i / 9) << "," << (i % 9) << ")=0x" << std::hex << cp << std::dec;
                }
            }
            out << "\n";
            int occPrinted = 0;
            for (size_t i = 0; i < 81 && occPrinted < 4; ++i) {
                uint64_t emptyTex = 1;
                if (!mem.Read(gridCells[i] + VaalTemple::kOffsetEmptyTileTex, &emptyTex, 8)) continue;
                if (emptyTex != 0 && i != 4) continue;
                if (occPrinted == 2 && (i % 9) == 4) continue; // prefer a non-spine occupied cell for 3rd sample
                std::vector<uint64_t> qbuf((0x700 - 0x380) / 8, 0);
                if (!mem.Read(gridCells[i] + 0x380, qbuf.data(), qbuf.size() * 8)) continue;
                out << "  occ(" << (i / 9) << "," << (i % 9) << ") @0x" << std::hex << gridCells[i] << std::dec << ":";
                int hits = 0;
                for (size_t k = 0; k < qbuf.size() && hits < 14; ++k) {
                    std::vector<std::string> local;
                    ProbePointerStrings(mem, qbuf[k], local, 2);
                    for (const auto& h : local) {
                        out << " [+0x" << std::hex << (0x380 + k * 8) << std::dec << "]:" << h;
                        if (++hits >= 14) break;
                    }
                }
                out << "\n";
                ++occPrinted;
            }

            // 3c. TempleConsoleRoot +0x458 (648 bytes = 81 qwords) identity check
            out << "\n=== PROBE 3C: TempleConsoleRoot +0x458 (81 qwords) ===\n";
            uint64_t v458Begin = 0, v458End = 0;
            if (mem.Read(consoleRoot + 0x458, &v458Begin, 8) && mem.Read(consoleRoot + 0x460, &v458End, 8) &&
                LooksLikePtr(v458Begin) && v458End > v458Begin && (v458End - v458Begin) <= 1024) {
                const size_t nQ = static_cast<size_t>((v458End - v458Begin) / 8);
                std::vector<uint64_t> v458(nQ, 0);
                if (mem.Read(static_cast<uintptr_t>(v458Begin), v458.data(), nQ * 8)) {
                    int sameAsGrid = 0;
                    for (size_t i = 0; i < nQ && i < 81; ++i) {
                        if (v458[i] == gridCells[i]) ++sameAsGrid;
                    }
                    out << "  count=" << nQ << " sameAsGridCells=" << sameAsGrid << "\n";
                    for (size_t idx : { size_t(4), size_t(13), size_t(12), size_t(49) }) {
                        if (idx >= nQ || !LooksLikePtr(v458[idx])) continue;
                        out << "  v458[" << idx << "] @0x" << std::hex << v458[idx] << std::dec << ":";
                        std::vector<std::string> local;
                        ProbePointerStrings(mem, v458[idx], local, 2);
                        for (const auto& h : local) out << " " << h;
                        out << "\n";
                    }
                }
            }

            // 3g. Room icon lookup table (TempleConsoleRoot +0xb30) & occupied non-Path cell children
            out << "\n=== PROBE 3G: ROOM ICON TABLE (+0xb30) & OCCUPIED CELL CHILDREN ===\n";
            uint64_t iconBegin = 0, iconEnd = 0;
            if (mem.Read(consoleRoot + 0xb30, &iconBegin, 8) && mem.Read(consoleRoot + 0xb38, &iconEnd, 8) &&
                LooksLikePtr(iconBegin) && iconEnd > iconBegin && (iconEnd - iconBegin) <= 4096) {
                const size_t nEnt = static_cast<size_t>((iconEnd - iconBegin) / 16);
                std::vector<uint64_t> ibuf(nEnt * 2, 0);
                if (mem.Read(static_cast<uintptr_t>(iconBegin), ibuf.data(), nEnt * 16)) {
                    out << "  +0xb30 entries=" << nEnt << ":\n";
                    for (size_t e = 0; e < nEnt; ++e) {
                        const uint64_t q0 = ibuf[e * 2];
                        const uint64_t q1 = ibuf[e * 2 + 1];
                        std::string iconStr;
                        if (LooksLikePtr(q1)) {
                            uint64_t sp = 0;
                            if (mem.Read(static_cast<uintptr_t>(q1) + 0x8, &sp, 8) && LooksLikePtr(sp)) {
                                std::string s;
                                if (IsPrintableWideString(mem.ReadWString(static_cast<uintptr_t>(sp)), s, 4, 200)) {
                                    const size_t sl = s.find_last_of('/');
                                    const size_t bar = s.find('|');
                                    iconStr = (sl != std::string::npos) ? s.substr(sl + 1, (bar != std::string::npos && bar > sl) ? (bar - sl - 1) : std::string::npos) : s;
                                }
                            }
                        }
                        if (!iconStr.empty() || q0 != 0) {
                            char eb[64];
                            std::snprintf(eb, sizeof(eb), "  [%2zu/0x%02zx] q0=0x%llx icon=%s\n",
                                e, e, static_cast<unsigned long long>(q0), iconStr.empty() ? "-" : iconStr.c_str());
                            out << eb;
                        }
                    }
                }
            }
            int nonPathPrinted = 0;
            for (size_t i = 0; i < 81 && nonPathPrinted < 8; ++i) {
                uint64_t emptyTex = 1;
                if (!mem.Read(gridCells[i] + VaalTemple::kOffsetEmptyTileTex, &emptyTex, 8) || emptyTex != 0) continue;
                uint32_t st = 0;
                mem.Read(gridCells[i] + VaalTemple::kOffsetCanPlace, &st, 4);
                const uint8_t rid = static_cast<uint8_t>((st >> 16) & 0xFFu);
                if (rid == 0x01 || rid == 0x15) continue;
                const auto ch = ui.GetChildren(gridCells[i]);
                out << "  cell(" << (i / 9) << "," << (i % 9) << ") id=0x" << std::hex << static_cast<unsigned>(rid)
                    << " st=0x" << st << std::dec << " ch=" << ch.size() << ":";
                for (size_t ci = 0; ci < ch.size() && ci < 6; ++ci) {
                    std::vector<uint64_t> cbuf(0x380 / 8, 0);
                    if (!mem.Read(ch[ci], cbuf.data(), cbuf.size() * 8)) continue;
                    for (size_t k = 0; k < cbuf.size(); ++k) {
                        std::vector<std::string> local;
                        ProbePointerStrings(mem, cbuf[k], local, 1);
                        for (const auto& h : local) {
                            if (h.find("RoomIcons") != std::string::npos || h.find("Icon") != std::string::npos ||
                                h.find("Tier") != std::string::npos || h.find("Incursion2/Rooms") != std::string::npos) {
                                out << " ch[" << ci << "][+0x" << std::hex << (k * 8) << std::dec << "]=" << h;
                            }
                        }
                    }
                }
                out << "\n";
                ++nonPathPrinted;
            }
        }

        // 3d. CanvasChild6 (+0x000..+0x800) pointer strings
        if (canvasChild6) {
            out << "\n=== PROBE 3D: CanvasChild6 @0x" << std::hex << canvasChild6 << std::dec << " ===\n";
            std::vector<uint64_t> cbuf(0x800 / 8, 0);
            if (mem.Read(canvasChild6, cbuf.data(), 0x800)) {
                int hits = 0;
                for (size_t k = 0x100 / 8; k < cbuf.size() && hits < 20; ++k) {
                    std::vector<std::string> local;
                    ProbePointerStrings(mem, cbuf[k], local, 2);
                    for (const auto& h : local) {
                        out << "  [+0x" << std::hex << (k * 8) << std::dec << "]:" << h << "\n";
                        if (++hits >= 20) break;
                    }
                }
            }
        }

        // 3e. Medallion slots diff (Med[0] vs Med[1] in +0x380..+0x700) + TempleConsoleRoot +0x498
        out << "\n=== PROBE 3E: MEDALLIONS (slots=" << medSlots.size() << ") ===\n";
        if (medSlots.size() >= 2) {
            std::vector<uint32_t> m0(0x700 / 4, 0), m1(0x700 / 4, 0);
            if (mem.Read(medSlots[0], m0.data(), 0x700) && mem.Read(medSlots[1], m1.data(), 0x700)) {
                out << "  Med[0] vs Med[1] diffs (0x380..0x700):";
                for (uint32_t off = 0x380; off < 0x700; off += 4) {
                    if (m0[off / 4] != m1[off / 4]) {
                        out << " +0x" << std::hex << off << "(" << m0[off / 4] << "!=" << m1[off / 4] << ")" << std::dec;
                    }
                }
                out << "\n";
            }
        }
        for (size_t i = 0; i < medSlots.size() && i < 4; ++i) {
            std::vector<uint64_t> mbuf((0x700 - 0x380) / 8, 0);
            if (!mem.Read(medSlots[i] + 0x380, mbuf.data(), mbuf.size() * 8)) continue;
            out << "  Med[" << i << "] @0x" << std::hex << medSlots[i] << std::dec << ":";
            int hits = 0;
            for (size_t k = 0; k < mbuf.size() && hits < 10; ++k) {
                std::vector<std::string> local;
                ProbePointerStrings(mem, mbuf[k], local, 2);
                for (const auto& h : local) {
                    out << " [+0x" << std::hex << (0x380 + k * 8) << std::dec << "]:" << h;
                    if (++hits >= 10) break;
                }
            }
            out << "\n";
        }
        uint64_t v498Begin = 0, v498End = 0;
        if (mem.Read(consoleRoot + 0x498, &v498Begin, 8) && mem.Read(consoleRoot + 0x4a0, &v498End, 8) &&
            LooksLikePtr(v498Begin) && v498End > v498Begin && (v498End - v498Begin) <= 512) {
            const size_t nQ = static_cast<size_t>((v498End - v498Begin) / 8);
            std::vector<uint64_t> v498(nQ, 0);
            if (mem.Read(static_cast<uintptr_t>(v498Begin), v498.data(), nQ * 8)) {
                out << "  vec498 (nQ=" << nQ << "):";
                for (size_t k = 0; k < nQ; ++k) {
                    std::vector<std::string> local;
                    ProbePointerStrings(mem, v498[k], local, 2);
                    for (const auto& h : local) out << " [k=" << k << "]:" << h;
                }
                out << "\n";
            }
        }
        // 3f. Room Cards + children texture/door probe (scan ch[1]/ch[2] +0x000..+0x380 + Path card diff!)
        out << "\n=== PROBE 3F: ROOM CARDS (" << m_board.cards.size() << ") ===\n";
        std::vector<size_t> pathCardIdxs;
        for (size_t i = 0; i < m_board.cards.size(); ++i) {
            const auto& hc = m_board.cards[i];
            if (ToLowerAscii(hc.name) == "path") pathCardIdxs.push_back(i);
            out << "  Card[" << i << "] \"" << hc.name << "\" @0x" << std::hex << hc.addr << std::dec << ":";
            auto dumpWidgetStrsRange = [&](uintptr_t waddr, const char* lbl, uint32_t startOff, uint32_t endOff) {
                std::vector<uint64_t> wbuf((endOff - startOff) / 8, 0);
                if (!mem.Read(waddr + startOff, wbuf.data(), wbuf.size() * 8)) return;
                int hits = 0;
                for (size_t k = 0; k < wbuf.size() && hits < 10; ++k) {
                    std::vector<std::string> local;
                    ProbePointerStrings(mem, wbuf[k], local, 2);
                    for (const auto& h : local) {
                        if (h.find("ButtonGeneric") != std::string::npos || h.find("Fontin") != std::string::npos) continue;
                        if (h.find(".dds") == std::string::npos && h.find("Path") == std::string::npos &&
                            h.find("Incursion") == std::string::npos) continue;
                        out << " " << lbl << "[+0x" << std::hex << (startOff + k * 8) << std::dec << "]:" << h;
                        if (++hits >= 10) break;
                    }
                }
            };
            dumpWidgetStrsRange(hc.addr, "self", 0x180, 0x700);
            const auto cch = ui.GetChildren(hc.addr);
            for (size_t ci = 0; ci < cch.size() && ci < 4; ++ci) {
                char clbl[16];
                std::snprintf(clbl, sizeof(clbl), "ch[%zu]", ci);
                dumpWidgetStrsRange(cch[ci], clbl, 0x000, 0x380);
            }
            out << "\n";
        }
        if (pathCardIdxs.size() >= 2) {
            const auto& p0 = m_board.cards[pathCardIdxs[0]];
            const auto& p1 = m_board.cards[pathCardIdxs[1]];
            std::vector<uint32_t> b0(0x700 / 4, 0), b1(0x700 / 4, 0);
            if (mem.Read(p0.addr, b0.data(), 0x700) && mem.Read(p1.addr, b1.data(), 0x700)) {
                out << "  Path[" << pathCardIdxs[0] << "] vs Path[" << pathCardIdxs[1] << "] self diffs (0x380..0x700):";
                for (uint32_t off = 0x380; off < 0x700; off += 4) {
                    if (b0[off / 4] != b1[off / 4]) {
                        out << " +0x" << std::hex << off << "(" << b0[off / 4] << "!=" << b1[off / 4] << ")" << std::dec;
                    }
                }
                out << "\n";
            }
            const auto c0 = ui.GetChildren(p0.addr);
            const auto c1 = ui.GetChildren(p1.addr);
            for (size_t ci : { size_t(1), size_t(2) }) {
                if (ci >= c0.size() || ci >= c1.size()) continue;
                std::vector<uint32_t> cb0(0x380 / 4, 0), cb1(0x380 / 4, 0);
                if (mem.Read(c0[ci], cb0.data(), 0x380) && mem.Read(c1[ci], cb1.data(), 0x380)) {
                    out << "  Path[" << pathCardIdxs[0] << "] vs Path[" << pathCardIdxs[1] << "] ch[" << ci << "] diffs (0x180..0x380):";
                    for (uint32_t off = 0x180; off < 0x380; off += 4) {
                        if (cb0[off / 4] != cb1[off / 4]) {
                            out << " +0x" << std::hex << off << "(" << cb0[off / 4] << "!=" << cb1[off / 4] << ")" << std::dec;
                        }
                    }
                    out << "\n";
                }
            }
        }
        return fname;
    }

    std::string DumpUiTree(const std::string& stamp, const char* tag) {
        const auto dir = ResolveDataDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::string fname = std::string("ui_") + tag + "_" + stamp + ".txt";
        std::ofstream out(dir / fname, std::ios::trunc);
        if (!out.is_open()) return "";

        const auto& ui = ctx()->Ui;
        const bool hasCtrl = ui.HasControlNames();
        out << "# VaalTempleRush UI Dump | tag=" << tag
            << " | utc=" << NowIsoUtc()
            << " | areaId=" << m_areaId
            << " | areaLv=" << m_areaLevel << "\n";

        int written = 0;
        constexpr int kMaxNodes = 30000;
        constexpr int kMaxDepth = 22;

        auto walk = [&](auto&& self, uintptr_t node, int depth, int idx) -> void {
            if (!node || depth > kMaxDepth || written >= kMaxNodes) return;
            const bool vis = (depth == 0) ? true : ui.IsVisible(node);
            if (!vis && !m_s.IncludeInvisibleUi) return;

            const std::string ctrl = hasCtrl ? SanitizeLine(ui.GetControlName(node)) : std::string();
            if (depth <= 2 && ctrl == "chat_box") return;

            const auto elem = ui.Read(node);
            const std::string sid  = SanitizeLine(ui.GetStringId(node));
            const std::string txt  = SanitizeLine(ui.GetText(node));
            const auto children    = ui.GetChildren(node);

            float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
            const bool hasRect = ui.ComputeScreenRect(node, x, y, w, h) && (w > 1.f && h > 1.f);

            const bool emit = (depth <= 2) ||
                              !ctrl.empty() || !sid.empty() || !txt.empty() ||
                              (m_s.IncludeRectOnlyUi && hasRect);
            if (emit) {
                for (int i = 0; i < depth; ++i) out << "  ";
                out << "[" << idx << "]";
                if (!vis) out << " HIDDEN";
                if (!ctrl.empty()) out << " ctrl=\"" << ctrl << "\"";
                if (!sid.empty())  out << " id=\""   << sid  << "\"";
                if (!txt.empty())  out << " txt=\""  << txt  << "\"";
                if (hasRect) {
                    out << " rect=(" << static_cast<int>(x) << "," << static_cast<int>(y)
                        << "," << static_cast<int>(w) << "x" << static_cast<int>(h) << ")";
                }
                if (elem.Valid) {
                    out << " t=" << elem.ElementType << " f=0x" << std::hex << elem.Flags << std::dec;
                }
                out << " ch=" << children.size() << "\n";
                ++written;
            }
            for (size_t i = 0; i < children.size() && written < kMaxNodes; ++i) {
                self(self, children[i], depth + 1, static_cast<int>(i));
            }
        };

        const uintptr_t startRoot = ui.GetUiRoot() ? ui.GetUiRoot() : ui.GetGameUiRoot();
        walk(walk, startRoot, 0, 0);
        out << "# total_written=" << written << "\n";
        return fname;
    }

    std::string DumpZoneJson(const std::string& stamp, const char* tag) {
        const auto dir = ResolveDataDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::string fname = std::string("zone_") + tag + "_" + stamp + ".json";
        std::ofstream out(dir / fname, std::ios::trunc);
        if (!out.is_open()) return "";

        const auto snap  = ctx()->Game.GetSnapshot(PluginSDK::EntityType::Player);
        const auto mods  = ctx()->Game.GetAreaMods();
        const auto rooms = ctx()->Terrain.GetAreaRooms();
        const std::string areaId = ctx()->Game.GetAreaId();

        std::vector<PluginSDK::Entity> interesting;
        ctx()->Entities.Enumerate([&](const PluginSDK::Entity& e) {
            if (interesting.size() < 400 && IsInterestingTempleEntity(e)) {
                interesting.push_back(e);
            }
            return interesting.size() < 400;
        });

        out << "{\n";
        out << "  \"utc\": \""        << NowIsoUtc() << "\",\n";
        out << "  \"tag\": \""        << JsonEscape(tag) << "\",\n";
        out << "  \"areaId\": \""     << JsonEscape(areaId) << "\",\n";
        out << "  \"areaName\": \""   << JsonEscape(snap.CurrentAreaName) << "\",\n";
        out << "  \"areaHash\": \""   << JsonEscape(snap.CurrentAreaHash) << "\",\n";
        out << "  \"areaLevel\": "    << snap.CurrentAreaLevel << ",\n";
        out << "  \"isTown\": "       << (snap.IsTown ? "true" : "false") << ",\n";
        out << "  \"isHideout\": "    << (snap.IsHideout ? "true" : "false") << ",\n";
        out << "  \"playerGrid\": ["  << snap.Player.GridPositionX << ", " << snap.Player.GridPositionY << "],\n";

        out << "  \"areaMods\": [\n";
        for (size_t i = 0; i < mods.size(); ++i) {
            const auto& m = mods[i];
            out << "    {\"statId\": \"" << JsonEscape(m.statId)
                << "\", \"value\": " << m.value
                << ", \"text\": \"" << JsonEscape(m.text) << "\"}"
                << (i + 1 < mods.size() ? "," : "") << "\n";
        }
        out << "  ],\n";

        out << "  \"areaRoomsReady\": " << (rooms.Ready ? "true" : "false") << ",\n";
        out << "  \"areaRooms\": [\n";
        for (size_t i = 0; i < rooms.Rooms.size(); ++i) {
            const auto& r = rooms.Rooms[i];
            out << "    {\"name\": \"" << JsonEscape(r.Name)
                << "\", \"grid\": [" << r.GridX << ", " << r.GridY << "]"
                << ", \"tiles\": [" << r.MinTileX << ", " << r.MinTileY << ", " << r.MaxTileX << ", " << r.MaxTileY << "]"
                << ", \"graph\": " << r.GraphIndex
                << ", \"room\": " << r.RoomIndex << "}"
                << (i + 1 < rooms.Rooms.size() ? "," : "") << "\n";
        }
        out << "  ],\n";

        out << "  \"entities\": [\n";
        for (size_t i = 0; i < interesting.size(); ++i) {
            const auto& e = interesting[i];
            out << "    {\"id\": " << e.Id
                << ", \"type\": " << static_cast<int>(e.EntityType)
                << ", \"subtype\": " << static_cast<int>(e.EntitySubtype)
                << ", \"rarity\": " << e.Rarity
                << ", \"hp\": [" << e.CurrentHP << ", " << e.MaxHP << "]"
                << ", \"opened\": " << (e.IsChestOpened ? "true" : "false")
                << ", \"grid\": [" << e.GridPositionX << ", " << e.GridPositionY << "]"
                << ", \"path\": \"" << JsonEscape(NarrowAscii(e.Path)) << "\""
                << ", \"tgt\": \"" << JsonEscape(e.TgtPath) << "\"}"
                << (i + 1 < interesting.size() ? "," : "") << "\n";
        }
        out << "  ]\n}\n";
        return fname;
    }

    void AppendTelemetryLine(const char* eventType, const std::string& uiFile,
                             const std::string& zoneFile, double durationSec) {
        const auto dir = ResolveDataDir();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        std::ofstream out(dir / "telemetry.jsonl", std::ios::app);
        if (!out.is_open()) return;
        out << "{\"utc\":\"" << NowIsoUtc()
            << "\",\"event\":\"" << JsonEscape(eventType)
            << "\",\"areaId\":\"" << JsonEscape(m_areaId)
            << "\",\"areaName\":\"" << JsonEscape(m_areaName)
            << "\",\"areaHash\":\"" << JsonEscape(m_areaHash)
            << "\",\"areaLevel\":" << m_areaLevel
            << ",\"durationSec\":" << std::fixed << std::setprecision(1) << durationSec
            << ",\"uiFile\":\"" << JsonEscape(uiFile)
            << "\",\"zoneFile\":\"" << JsonEscape(zoneFile)
            << "\"}\n";
    }

    void DrawCompactHud() {
        if (!m_s.ShowHud) {
            ctx()->Overlay.SetWantsOverlayInput(false);
            return;
        }
        const bool menuOpen = ctx()->Game.IsMenuVisible();
        const bool interactive = !m_s.LockHud || menuOpen;

        ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize |
                                 ImGuiWindowFlags_NoTitleBar |
                                 ImGuiWindowFlags_NoSavedSettings;
        if (!interactive) {
            flags |= ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoMove;
        }

        ImGui::SetNextWindowPos(ImVec2(m_s.HudPosX, m_s.HudPosY), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowBgAlpha(m_s.HudAlpha);
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.95f, 0.72f, 0.22f, 0.85f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.2f);

        bool hovered = false;
        if (ImGui::Begin("##VaalTempleRushHud", nullptr, flags)) {
            hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
            if (interactive) {
                const ImVec2 pos = ImGui::GetWindowPos();
                if (std::abs(pos.x - m_s.HudPosX) > 1.f || std::abs(pos.y - m_s.HudPosY) > 1.f) {
                    m_s.HudPosX = pos.x;
                    m_s.HudPosY = pos.y;
                }
            }

            ImGui::TextColored(ImVec4(0.98f, 0.80f, 0.28f, 1.0f), "VTR");
            ImGui::SameLine();
            if (m_board.open) {
                ImGui::TextColored(m_board.spineComplete ? ImVec4(0.35f, 0.96f, 0.55f, 1.f)
                                                         : ImVec4(0.98f, 0.82f, 0.32f, 1.f),
                    "Spine %d/9 | Leaf %d", m_board.spineOccupied, m_board.leafBufferCount);
            } else if (m_isHubArea) {
                ImGui::TextDisabled("Hub | Diffs:%d", m_diffCount);
            } else if (m_areaLevel > 0 && m_areaLevel < 75 && m_inTempleZone) {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Lv%d (<75!)", m_areaLevel);
            } else {
                ImGui::TextDisabled("Lv%d | #%d", m_areaLevel, m_captureCount);
            }
            if (interactive && m_s.ShowDevButtons) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Dump"))  CaptureFullDump("hud_dump");
                ImGui::SameLine();
                if (ImGui::SmallButton("Arch"))  LogSimpleEvent("architect_kill");
                ImGui::SameLine();
                if (ImGui::SmallButton("Atz"))   LogSimpleEvent("atziri_kill");
            }
        }
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        ctx()->Overlay.SetWantsOverlayInput(interactive && hovered);
    }

    Settings                              m_s;
    VaalTemple::PersistentLabels          m_labels;
    VaalTemple::RoomIdMap                 m_roomIdMap;
    VaalTemple::ConsoleBoard              m_board;
    VaalTemple::BoardSnapshot             m_preRunSnap;
    VaalTemple::BoardSnapshot             m_pendingCollapseBase;
    bool                                  m_pendingCollapseActive = false;
    std::chrono::steady_clock::time_point m_lastCollapseDropTime{};
    int                                   m_prevSelectedCardIdx = -1;
    int                                   m_selectedMedallionIdx = -1;
    bool                                  m_prevLbtn = false;
    std::string                           m_lastSelectedCardName;
    int                                   m_hoverKind = 0;
    int                                   m_hoverId = -1;
    std::chrono::steady_clock::time_point m_hoverSince{};
    bool                                  m_wasConsoleOpen = false;
    bool                                  m_enteredActiveTempleSinceSnap = false;
    int                                   m_lastActiveTempleLevel = 0;
    std::string                           m_lastActiveTempleAreaId;
    int                                   m_diffCount = 0;
    char                                  m_dirBuf[512] = {};
    uint64_t                              m_lastAreaCounter = 0;
    uint64_t                              m_dumpedRoomsRev  = 0;
    std::string                           m_areaId;
    std::string                           m_areaName;
    std::string                           m_areaHash;
    int                                   m_areaLevel = 0;
    bool                                  m_isHubArea = false;
    bool                                  m_inTempleZone = false;
    bool                                  m_pendingTempleZoneDump = false;
    bool                                  m_prevHotkey = false;
    int                                   m_captureCount = 0;
    std::string                           m_statusMsg;
    std::chrono::steady_clock::time_point m_lastZonePoll{};
    std::chrono::steady_clock::time_point m_zoneEnterTime{};
};

extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() {
    return new VaalTempleRushPlugin();
}

extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* p) {
    delete p;
}

POEFIXER_PLUGIN_INFO(
    "VaalTempleRush",
    "Vaal Temple Rush",
    "0.6.0",
    "satriop271",
    "Vaal Temple Atziri Rush: Directed Room Placement, Frame-1 Auto-ID, 7-Leaf Atziri Buffer, Smart Lock-First, Loop Guard.")
