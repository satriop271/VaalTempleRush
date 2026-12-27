// VaalTempleAdvisor.h — PoE 2 (0.5.x) Vaal Temple 9x9 board parser, Atziri Rush advisor,
// GetUiRoot() hover-tooltip room/medallion learner, and pre/post-run collapse diff logger.

#pragma once

#include <imgui.h>
#include <plugin_sdk/PluginSDK.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <queue>
#include <sstream>
#include <string>
#include <vector>

namespace VaalTemple {

// Confirmed on PoE 2 0.5.x across live captures:
// - Empty cell: widget +0x430 != 0 (points to Incursion2TileEmpty.dds descriptor).
// - Occupied cell: widget +0x430 == 0; +0x518 -> [+0x8] = Path*.dds or RoomGeneric.dds.
// - Hovered button/cell/medallion: widget +0x3fc bit 0 == 1.
// - Valid placement/target highlight: cell +0x504 low byte != 0 (works for BOTH empty & occupied cells!).
// - Room Type ID: cell +0x506 (uint8_t; 0x01=Path, 0x12=Altar of Sacrifice, 0x15=Entrance).
// - 4-way Door Bitmask: cell +0x507 low nibble (0x01=N, 0x02=E, 0x04=S, 0x08=W).
// - Medallion icon texture: medallion widget +0x528 -> [+0x8] = Medallion*.dds.
// - Hand card state: card widget +0x520 (uint32_t: [1]=roomTypeId, [2]&0xF=4-bit NESW doorMask).
constexpr uintptr_t kOffsetEmptyTileTex = 0x430;
constexpr uintptr_t kOffsetHoverFlag    = 0x3fc;
constexpr uintptr_t kOffsetCanPlace     = 0x504; // uint32_t: [0]=canPlace, [2]=roomTypeId, [3]&0xF=doorMask
constexpr uintptr_t kOffsetTileTex      = 0x518;
constexpr uintptr_t kOffsetCardState    = 0x520; // uint32_t: [1]=roomTypeId, [2]&0xF=doorMask (0x1=N,0x2=E,0x4=S,0x8=W)
constexpr uintptr_t kOffsetMedallionTex = 0x528;

enum class RoomRole {
    Unknown,
    Path,
    Entrance,
    Atziri,
    Architect,
    RoyalAccess,
    ActionSacrifice, // "Sacrifice Room" card spawned by Altar of Sacrifice (targets an OCCUPIED cell!)
    Fodder,          // Garrison / Armoury / Smithy / Golem Works — flank buffer & upgrade feeder
    RewardLeaf,      // Vaults / Corruption / Sacrificial / Thaumaturge / Alchemy / Spymaster / Synthflesh / Surgeon
    AvoidSpine,      // Generator / Dynamo or Commander — never place on y=4 / (8,4)
};

enum class RoomFamily {
    Unknown,
    Path,
    Entrance,
    Atziri,
    Architect,
    RoyalAccess,
    ActionSacrifice,
    Garrison,
    Armoury,
    Smithy,
    GolemWorks,
    Commander,
    Generator,
    Spymaster,
    Synthflesh,
    FleshSurgeon,
    AlchemyLab,
    Corruption,
    Thaumaturge,
    Sacrificial,
    Vault,
    ForestBiome,
};

enum class TargetMode {
    None,
    EmptyCell,
    OccupiedCell,
    Global,
};

struct RoomInfo {
    RoomFamily family      = RoomFamily::Unknown;
    RoomRole   role        = RoomRole::Unknown;
    TargetMode targetMode  = TargetMode::EmptyCell;
    bool       isHighValue = false;
};

enum class EmptyHint {
    None,
    SpineNext,    // Next y=4 gap toward Atziri (highest priority for Path)
    SpineLater,   // Remaining y=4 gaps
    BridgeStep,   // First empty tile on shortest path to disconnected pre-spawned room (Architect/Vault)
    UpgradeAdj,   // Non-loop cell adjacent to a known room that upgrades with a card in hand
    FlankBuffer,  // Non-loop 1-tile flank (y=3 or y=5) adjacent to occupied spine
    LoopTrap,     // Touches >=2 connected Entrance-component tiles without bridging a new cluster
};

inline std::string LowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    }
    return s;
}

inline std::string EscapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c >= 0x20) out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}

// Single Canonical Room & Action-Card Registry (PoE 2 0.5.x).
// All T1/T2/T3/T4 & converted names, roles, target modes, high-value flags, and upgrade pairs derive from here.
inline RoomInfo LookupRoomInfo(const std::string& rawName) {
    const std::string n = LowerAscii(rawName);
    if (n.empty()) return { RoomFamily::Unknown, RoomRole::Unknown, TargetMode::None, false };

    // Exact / high-priority special action cards first (MUST precede "sacrific" room check!)
    if (n == "sacrifice room" || n.find("sacrifice room") != std::string::npos) {
        return { RoomFamily::ActionSacrifice, RoomRole::ActionSacrifice, TargetMode::OccupiedCell, false };
    }
    if (n == "path" || n == "pathway") {
        return { RoomFamily::Path, RoomRole::Path, TargetMode::EmptyCell, false };
    }
    if (n.find("entrance") != std::string::npos) {
        return { RoomFamily::Entrance, RoomRole::Entrance, TargetMode::None, false };
    }
    if (n.find("atziri") != std::string::npos) {
        return { RoomFamily::Atziri, RoomRole::Atziri, TargetMode::None, false };
    }
    if (n.find("architect") != std::string::npos) {
        return { RoomFamily::Architect, RoomRole::Architect, TargetMode::None, false };
    }
    if (n.find("royal access") != std::string::npos) {
        return { RoomFamily::RoyalAccess, RoomRole::RoyalAccess, TargetMode::EmptyCell, true };
    }

    auto has = [&](std::initializer_list<const char*> keys) {
        for (const char* k : keys) if (n.find(k) != std::string::npos) return true;
        return false;
    };

    if (has({"commander"})) {
        return { RoomFamily::Commander, RoomRole::AvoidSpine, TargetMode::EmptyCell, false };
    }
    if (has({"dynamo", "shrine of empowerment", "solar nexus", "infinite horizon", "generator", "power station"})) {
        return { RoomFamily::Generator, RoomRole::AvoidSpine, TargetMode::EmptyCell, false };
    }
    if (has({"guardhouse", "barracks", "hall of war", "warrior assembly", "garrison"})) {
        return { RoomFamily::Garrison, RoomRole::Fodder, TargetMode::EmptyCell, false };
    }
    if (has({"depot", "arsenal", "gallery", "armoury", "weaponry"})) {
        return { RoomFamily::Armoury, RoomRole::Fodder, TargetMode::EmptyCell, false };
    }
    if (has({"bronzeworks", "chamber of iron", "golden forge", "smithy"})) {
        return { RoomFamily::Smithy, RoomRole::Fodder, TargetMode::EmptyCell, false };
    }
    if (has({"workshop", "automaton lab", "stone legion", "golem"})) {
        return { RoomFamily::GolemWorks, RoomRole::Fodder, TargetMode::EmptyCell, false };
    }
    if (has({"spymaster", "hall of shadows", "omnipresent panopticon", "espionage core"})) {
        return { RoomFamily::Spymaster, RoomRole::RewardLeaf, TargetMode::EmptyCell, true };
    }
    if (has({"prosthetic", "synthflesh", "crucible of transcendence"})) {
        return { RoomFamily::Synthflesh, RoomRole::RewardLeaf, TargetMode::EmptyCell, false };
    }
    if (has({"surgeon"})) {
        return { RoomFamily::FleshSurgeon, RoomRole::RewardLeaf, TargetMode::EmptyCell, false };
    }
    if (has({"chamber of souls", "core machinarium", "grand phylactory", "alchemy"})) {
        return { RoomFamily::AlchemyLab, RoomRole::RewardLeaf, TargetMode::EmptyCell, true };
    }
    if (has({"crimson hall", "catalyst", "locus", "corruption"})) {
        return { RoomFamily::Corruption, RoomRole::RewardLeaf, TargetMode::EmptyCell, true };
    }
    if (has({"thaumaturge"})) {
        return { RoomFamily::Thaumaturge, RoomRole::RewardLeaf, TargetMode::EmptyCell, true };
    }
    if (has({"altar of sacrifice", "hall of offerings", "apex of ascension", "apex of sacrifice", "sacrificial"})) {
        return { RoomFamily::Sacrificial, RoomRole::RewardLeaf, TargetMode::EmptyCell, true };
    }
    if (has({"forest biome"})) {
        return { RoomFamily::ForestBiome, RoomRole::RewardLeaf, TargetMode::EmptyCell, false };
    }
    if (has({"sealed vault", "vault of reverence", "kishara", "ancient ruins", "vault"})) {
        return { RoomFamily::Vault, RoomRole::RewardLeaf, TargetMode::EmptyCell, true };
    }
    return { RoomFamily::Unknown, RoomRole::RewardLeaf, TargetMode::EmptyCell, false };
}

inline RoomRole ClassifyRoomName(const std::string& rawName) {
    return LookupRoomInfo(rawName).role;
}

inline bool UpgradesOneWay(RoomFamily a, RoomFamily b) {
    if (a == RoomFamily::Garrison && (b == RoomFamily::Commander || b == RoomFamily::Armoury ||
                                      b == RoomFamily::Spymaster || b == RoomFamily::Synthflesh)) return true;
    if (a == RoomFamily::Armoury && (b == RoomFamily::Smithy || b == RoomFamily::AlchemyLab)) return true;
    if (a == RoomFamily::Smithy && (b == RoomFamily::GolemWorks || b == RoomFamily::Generator)) return true;
    if (a == RoomFamily::FleshSurgeon && b == RoomFamily::Synthflesh) return true;
    if (a == RoomFamily::Generator && (b == RoomFamily::GolemWorks || b == RoomFamily::Thaumaturge ||
                                       b == RoomFamily::Sacrificial || b == RoomFamily::Synthflesh)) return true;
    if (a == RoomFamily::Thaumaturge && (b == RoomFamily::AlchemyLab || b == RoomFamily::Corruption ||
                                         b == RoomFamily::Sacrificial)) return true;
    if (a == RoomFamily::Corruption && b == RoomFamily::Sacrificial) return true;
    return false;
}

// 0.5.x confirmed adjacency upgrade & conversion pairs (strictly symmetric).
inline bool TriggersAdjacencyUpgrade(const std::string& cardName, const std::string& boardRoomName) {
    const RoomFamily fa = LookupRoomInfo(cardName).family;
    const RoomFamily fb = LookupRoomInfo(boardRoomName).family;
    if (fa == RoomFamily::Unknown || fb == RoomFamily::Unknown) return false;
    return UpgradesOneWay(fa, fb) || UpgradesOneWay(fb, fa);
}

// Directed PoE 2 room-to-room closed-wall placement legality (separate from symmetric TriggersAdjacencyUpgrade!):
// E.g. Dynamo (Generator), Workshop (GolemWorks), and Vault ONLY attach to Path, never directly to a closed-wall Room.
inline bool CanPlaceRoomOffNeighbor(const std::string& cardName, const std::string& boardRoomName) {
    const RoomFamily c = LookupRoomInfo(cardName).family;
    const RoomFamily n = LookupRoomInfo(boardRoomName).family;
    if (c == RoomFamily::Unknown || n == RoomFamily::Unknown) return false;
    switch (c) {
        case RoomFamily::Garrison:     return n == RoomFamily::Commander || n == RoomFamily::Armoury ||
                                              n == RoomFamily::Synthflesh || n == RoomFamily::Spymaster;
        case RoomFamily::Commander:    return n == RoomFamily::Garrison;
        case RoomFamily::Armoury:      return n == RoomFamily::Smithy || n == RoomFamily::AlchemyLab ||
                                              n == RoomFamily::Garrison;
        case RoomFamily::Smithy:       return n == RoomFamily::GolemWorks || n == RoomFamily::Armoury;
        case RoomFamily::Spymaster:    return n == RoomFamily::Garrison;
        case RoomFamily::Synthflesh:   return n == RoomFamily::FleshSurgeon || n == RoomFamily::Garrison;
        case RoomFamily::FleshSurgeon: return n == RoomFamily::Synthflesh;
        case RoomFamily::AlchemyLab:   return n == RoomFamily::Thaumaturge || n == RoomFamily::Armoury;
        case RoomFamily::Thaumaturge:  return n == RoomFamily::Sacrificial || n == RoomFamily::AlchemyLab ||
                                              n == RoomFamily::Corruption;
        case RoomFamily::Corruption:   return n == RoomFamily::Sacrificial || n == RoomFamily::Thaumaturge;
        case RoomFamily::Sacrificial:  return n == RoomFamily::Generator || n == RoomFamily::Corruption ||
                                              n == RoomFamily::Thaumaturge;
        default: return false;
    }
}

inline TargetMode GetMedallionTargetMode(const std::string& learnedName) {
    const std::string n = LowerAscii(learnedName);
    if (n.find("uromoti") != std::string::npos || n.find("bonusroom") != std::string::npos) return TargetMode::EmptyCell;
    if (n.find("quipolatl") != std::string::npos || n.find("juatalotli") != std::string::npos ||
        n.find("estazunti") != std::string::npos) return TargetMode::OccupiedCell;
    if (n.find("puhuarte") != std::string::npos || n.find("xipocado") != std::string::npos ||
        n.find("hayoxi") != std::string::npos) return TargetMode::Global;
    return TargetMode::None;
}

inline std::string MapMedallionTexToName(const std::string& texPath) {
    const std::string t = LowerAscii(texPath);
    if (t.find("medallion") == std::string::npos) return "";
    if (t.find("preventdeletion") != std::string::npos) return "Juatalotli";
    if (t.find("bonusroom") != std::string::npos)       return "Uromoti";
    if (t.find("levelup") != std::string::npos || t.find("upgrade") != std::string::npos) return "Quipolatl";
    if (t.find("reroll") != std::string::npos)          return "Puhuarte";
    if (t.find("chest") != std::string::npos || t.find("loot") != std::string::npos) return "Xipocado";
    if (t.find("crystal") != std::string::npos || t.find("token") != std::string::npos) return "Hayoxi";
    if (t.find("waystone") != std::string::npos || t.find("mod") != std::string::npos)  return "Estazunti";
    // Fallback: extract token between "Medallion" and ".dds"
    const size_t mp = texPath.find("Medallion");
    const size_t dp = (mp != std::string::npos) ? texPath.find(".dds", mp) : std::string::npos;
    if (mp != std::string::npos && dp != std::string::npos && dp > mp + 9) {
        return texPath.substr(mp + 9, dp - (mp + 9));
    }
    return "";
}

inline bool IsHighValueCurrencyRoom(const std::string& rawName) {
    return LookupRoomInfo(rawName).isHighValue;
}

inline std::string ExtractMedallionRoomPayload(const std::string& name) {
    const size_t lp = name.find('(');
    const size_t rp = name.find(')');
    if (lp != std::string::npos && rp != std::string::npos && rp > lp + 1) {
        return name.substr(lp + 1, rp - lp - 1);
    }
    return "";
}

inline std::string GetMedallionHint(const std::string& name) {
    const std::string payload = ExtractMedallionRoomPayload(name);
    if (!payload.empty()) return "+" + payload;
    const std::string n = LowerAscii(name);
    if (n.find("quipolatl") != std::string::npos) return "T2->T3 Curr";
    if (n.find("juatalotli") != std::string::npos) return "Lock T3";
    if (n.find("puhuarte") != std::string::npos)   return "Reroll Hand";
    if (n.find("uromoti") != std::string::npos)    return "Add Room";
    if (n.find("xipocado") != std::string::npos)   return "+Chests";
    if (n.find("estazunti") != std::string::npos)  return "+Room Mod";
    if (n.find("hayoxi") != std::string::npos)     return "+Crystals";
    return "";
}

struct GridCell {
    int         gx = 0;
    int         gy = 0;
    uintptr_t   addr = 0;
    bool        occupied = false;
    bool        hovered = false;
    bool        canPlace = false;    // Ground-truth +0x504 low byte (valid empty OR occupied target)
    uint8_t     roomTypeId = 0;      // Ground-truth +0x506 room type ID
    uint8_t     doorMask = 0;        // Ground-truth +0x507 low nibble (1=N, 2=E, 4=S, 8=W)
    bool        isLocked = false;    // Ground-truth +0x507 bit 0x20 (Juatalotli lock active!)
    bool        isFixedDoors = false; // Ground-truth +0x507 bit 0x40 (fixed-door tile; Path cannot expand closed walls)
    bool        isPathTile = false;  // Ground-truth +0x518 Path*.dds vs RoomGeneric.dds
    bool        hasRect = false;
    float       rx = 0.f, ry = 0.f, rw = 0.f, rh = 0.f;

    // Learned via hover tooltip or card placement (persisted in board_state.json)
    std::string roomName;
    int         roomTier = 0;

    // Graph analysis results
    bool        inEntranceComp = false;
    bool        isDisconnectedTarget = false;
    int         degree = 0;
    bool        isLeaf = false;       // degree-1 non-anchor leaf (eaten first by random destabilisation)
    bool        isBridge = false;     // cut-vertex (0.5 downgrades to Path instead of deleting if targeted)
    EmptyHint   hint = EmptyHint::None;
    int         bridgeDist = 0;       // total empty steps to reach disconnected target
    std::string hintTag;
};

struct HandCard {
    int         index = 0;
    uintptr_t   addr = 0;
    std::string name;
    bool        selected = false;
    bool        hovered = false;
    bool        hasRect = false;
    float       rx = 0.f, ry = 0.f, rw = 0.f, rh = 0.f;
    uint8_t     doorMask = 0; // Ground-truth Card +0x522 low nibble for Path cards (0x1=N,0x2=E,0x4=S,0x8=W)
    RoomRole    role = RoomRole::Unknown;
    std::string advice;
};

struct MedallionSlot {
    int         index = 0;
    uintptr_t   addr = 0;
    bool        hovered = false;
    bool        selected = false;
    bool        hasRect = false;
    float       rx = 0.f, ry = 0.f, rw = 0.f, rh = 0.f;
    std::string learnedName;
    std::string targetRoom; // e.g. "Golem", "Sealed Vault" for Uromoti room-adding medallions
};

struct BoardSnapshot {
    std::string                   utc;
    bool                          valid = false;
    int                           occupiedCount = 0;
    int                           connectedCount = 0;
    int                           spineCount = 0; // out of 9 (0..8 on y=4)
    bool                          atziriConnected = false;
    bool                          runTempleReady = false;
    std::array<std::array<bool, 9>, 9>        occ{};
    std::array<std::array<bool, 9>, 9>        leaf{};
    std::array<std::array<bool, 9>, 9>        bridge{};
    std::array<std::array<std::string, 9>, 9> names{};
    std::array<std::array<int, 9>, 9>         tiers{};
};

struct ConsoleBoard {
    bool                       open = false;
    uintptr_t                  consoleRoot = 0;
    std::array<std::array<GridCell, 9>, 9> cells{};
    GridCell                   atziriCell{}; // (9, 4)
    std::vector<HandCard>      cards;
    std::vector<MedallionSlot> medallions;
    std::string                actionText;   // "place a room" or "run temple"
    std::string                crystalsText; // e.g. "54/60"
    int                        medallionsCur = 0;
    int                        medallionsMax = 0;
    int                        occupiedCount = 0;
    int                        connectedCount = 0;
    int                        disconnectedCount = 0;
    int                        bridgeableTargetCount = 0; // non-edge (y=1..7) disconnected targets within <=2 steps
    int                        leafBufferCount = 0;
    int                        spineOccupied = 0; // 0..9 along y=4
    int                        firstSpineGapX = -1;
    bool                       spineComplete = false;
    bool                       isArchitectConsole = false; // true when Console is opened inside IncursionTemple
    bool                       hasCanPlaceData = false; // true when a card/medallion is selected and +0x504 was read
    bool                       hasDoorMasks = false;    // true when +0x507 4-way door bitmasks are populated
    int                        selectedCardIdx = -1;
    int                        selectedMedallionIdx = -1;
    int                        bestCardIdx = -1;
    int                        bestMedallionIdx = -1;
    std::string                bestMedallionTag;
    TargetMode                 activeTargetMode = TargetMode::None;
    int                        primaryTargetX = -1;
    int                        primaryTargetY = -1;
    std::string                primaryTargetTag;
    bool                       readyToRun = false; // true ONLY when cards.empty()
    bool                       hasPuhuarte = false;
    std::string                phaseBanner;
    std::string                lastTooltipDebug;
};

inline bool IsRoyalAccessCell(const GridCell& c) {
    return c.roomTypeId == 0x1bu || LookupRoomInfo(c.roomName).family == RoomFamily::RoyalAccess;
}

inline bool IsArchitectCell(const GridCell& c) {
    return c.roomTypeId == 0x14u || LookupRoomInfo(c.roomName).family == RoomFamily::Architect;
}

// Architect Console invariant (no fragile card-name whitelist):
// Inside IncursionTemple, only the Architect Reward Console has actionText=="place a room", non-empty cards, and 0 Path cards.
inline bool LooksLikeArchitectHand(const ConsoleBoard& b) {
    if (b.cards.empty()) return false;
    if (LowerAscii(b.actionText).find("place a room") == std::string::npos) return false;
    for (const auto& c : b.cards) {
        if (ClassifyRoomName(c.name) == RoomRole::Path) return false;
    }
    return true;
}

inline std::string FormatDoorMask(uint8_t m) {
    std::string s;
    if (m & 0x01u) s.push_back('N');
    if (m & 0x02u) s.push_back('E');
    if (m & 0x04u) s.push_back('S');
    if (m & 0x08u) s.push_back('W');
    return s.empty() ? "-" : s;
}

// Auto-learned +0x506 roomTypeId -> roomName table (persisted in room_id_map.json).
struct RoomIdMap {
    std::array<std::string, 256> names{};

    RoomIdMap() { SeedKnown(); }

    void SeedKnown() {
        // Verified directly from PoE 2 TempleConsoleRoot +0xb30 RoomIcons table & live anchors (0x01,0x0d,0x0e,0x0f,0x12,0x14,0x15,0x19,0x1b).
        auto seed = [&](uint8_t id, const char* name) { if (names[id].empty()) names[id] = name; };
        seed(0x01, "Path");
        seed(0x03, "Guardhouse");
        seed(0x04, "Commander's Chamber");
        seed(0x05, "Depot");
        seed(0x06, "Bronzeworks");
        seed(0x07, "Dynamo");
        seed(0x08, "Spymaster's Study");
        seed(0x09, "Viper Legion Barracks");
        seed(0x0a, "Prosthetic Research");
        seed(0x0b, "Surgeon's Ward");
        seed(0x0c, "Transcendent Barracks");
        seed(0x0d, "Chamber of Souls");
        seed(0x0e, "Thaumaturge's Laboratory");
        seed(0x0f, "Workshop");
        seed(0x10, "Crimson Hall");
        seed(0x11, "Sealed Vault");
        seed(0x12, "Altar of Sacrifice");
        seed(0x14, "Architect's Chamber");
        seed(0x15, "Entrance");
        seed(0x16, "Currency Vault");
        seed(0x17, "Gem Vault");
        seed(0x18, "Socketable Vault");
        seed(0x19, "Tablet Research Vault");
        seed(0x1a, "Unique Vault");
        seed(0x1b, "Royal Access Chamber");
        seed(0x1c, "Extraction Vault");
    }

    bool Learn(uint8_t id, const std::string& name) {
        if (id == 0 || name.empty()) return false;
        const std::string nl = LowerAscii(name);
        if (nl == "inventory" || nl == "entrance") return false;
        if (nl == "path" && id != 0x01) return false;
        if (names[id] == name) return false;
        names[id] = name;
        return true;
    }

    void Save(const std::filesystem::path& dataDir) const {
        std::error_code ec;
        std::filesystem::create_directories(dataDir, ec);
        std::ofstream out(dataDir / "room_id_map.json", std::ios::trunc);
        if (!out.is_open()) return;
        out << "{\n";
        bool first = true;
        for (int id = 1; id < 256; ++id) {
            if (names[id].empty()) continue;
            if (!first) out << ",\n";
            first = false;
            char hex[8];
            std::snprintf(hex, sizeof(hex), "0x%02x", id);
            out << "  \"" << hex << "\": \"" << EscapeJson(names[id]) << "\"";
        }
        out << "\n}\n";
    }

    void Load(const std::filesystem::path& dataDir) {
        SeedKnown();
        std::ifstream in(dataDir / "room_id_map.json");
        if (!in.is_open()) return;
        const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t pos = 0;
        while ((pos = content.find("\"0x", pos)) != std::string::npos) {
            unsigned id = 0;
            if (std::sscanf(content.c_str() + pos, "\"0x%x\"", &id) == 1 && id > 0 && id < 256) {
                const size_t colon = content.find(':', pos + 4);
                const size_t q1 = (colon != std::string::npos) ? content.find('"', colon + 1) : std::string::npos;
                if (q1 != std::string::npos) {
                    std::string val;
                    for (size_t i = q1 + 1; i < content.size() && content[i] != '"'; ++i) {
                        if (content[i] == '\\' && i + 1 < content.size()) ++i;
                        val.push_back(content[i]);
                    }
                    Learn(static_cast<uint8_t>(id), val);
                }
            }
            pos += 3;
        }
        SeedKnown();
    }
};

// Persistent learned labels for the 9x9 board + 6 medallion slots.
struct PersistentLabels {
    std::array<std::array<std::string, 9>, 9> roomNames{};
    std::array<std::array<int, 9>, 9>         roomTiers{};
    std::array<std::string, 8>                medallionNames{};

    void Save(const std::filesystem::path& dataDir) const {
        std::error_code ec;
        std::filesystem::create_directories(dataDir, ec);
        std::ofstream out(dataDir / "board_state.json", std::ios::trunc);
        if (!out.is_open()) return;
        out << "{\n  \"cells\": [\n";
        bool first = true;
        for (int x = 0; x < 9; ++x) {
            for (int y = 0; y < 9; ++y) {
                if (roomNames[x][y].empty() && roomTiers[x][y] == 0) continue;
                if (!first) out << ",\n";
                first = false;
                out << "    {\"x\": " << x << ", \"y\": " << y
                    << ", \"name\": \"" << EscapeJson(roomNames[x][y])
                    << "\", \"tier\": " << roomTiers[x][y] << "}";
            }
        }
        out << "\n  ],\n  \"medallions\": [";
        for (size_t i = 0; i < medallionNames.size(); ++i) {
            if (i > 0) out << ", ";
            out << "\"" << EscapeJson(medallionNames[i]) << "\"";
        }
        out << "]\n}\n";
    }

    void Load(const std::filesystem::path& dataDir) {
        std::ifstream in(dataDir / "board_state.json");
        if (!in.is_open()) return;
        const std::string c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        size_t pos = 0;
        while ((pos = c.find("{\"x\":", pos)) != std::string::npos) {
            const size_t end = c.find('}', pos);
            if (end == std::string::npos) break;
            const std::string sub = c.substr(pos, end - pos + 1);
            int x = -1, y = -1, tier = 0;
            if (std::sscanf(sub.c_str(), "{\"x\": %d, \"y\": %d", &x, &y) == 2 &&
                x >= 0 && x < 9 && y >= 0 && y < 9) {
                const size_t nk = sub.find("\"name\": \"");
                if (nk != std::string::npos) {
                    std::string val;
                    for (size_t i = nk + 9; i < sub.size() && sub[i] != '"'; ++i) {
                        if (sub[i] == '\\' && i + 1 < sub.size()) ++i;
                        val.push_back(sub[i]);
                    }
                    if (LowerAscii(val) != "inventory") {
                        roomNames[x][y] = val;
                    }
                }
                const size_t tk = sub.find("\"tier\":");
                if (tk != std::string::npos) {
                    tier = std::atoi(sub.c_str() + tk + 7);
                }
                if (!roomNames[x][y].empty()) roomTiers[x][y] = tier;
            }
            pos = end + 1;
        }
        roomNames[0][4] = "Entrance";
        roomTiers[0][4] = 0;

        // Parse persisted medallion names
        const size_t mk = c.find("\"medallions\"");
        if (mk != std::string::npos) {
            const size_t lb = c.find('[', mk);
            const size_t rb = (lb != std::string::npos) ? c.find(']', lb) : std::string::npos;
            if (lb != std::string::npos && rb != std::string::npos) {
                size_t p = lb + 1;
                size_t idx = 0;
                while (p < rb && idx < medallionNames.size()) {
                    const size_t q1 = c.find('"', p);
                    if (q1 == std::string::npos || q1 >= rb) break;
                    std::string val;
                    size_t i = q1 + 1;
                    for (; i < rb && c[i] != '"'; ++i) {
                        if (c[i] == '\\' && i + 1 < rb) ++i;
                        val.push_back(c[i]);
                    }
                    medallionNames[idx++] = val;
                    p = i + 1;
                }
            }
        }
    }
};

// Scans non-GameUiRoot branches of GetUiRoot() (plus PopupManager / full_description_fixture)
// while a cell or medallion is hovered (+0x3fc == 1) to learn Room Name, Tier, or Medallion Name.
inline bool TryExtractHoveredTooltip(const PluginSDK::UiService& ui,
                                     bool wantMedallion,
                                     std::string& outName,
                                     int& outTier,
                                     std::string& outRawSummary) {
    outName.clear();
    outTier = 0;
    outRawSummary.clear();

    const uintptr_t uiRoot   = ui.GetUiRoot();
    const uintptr_t gameRoot = ui.GetGameUiRoot();
    std::vector<uintptr_t> roots;
    if (uiRoot) {
        for (uintptr_t ch : ui.GetChildren(uiRoot)) {
            if (ch && ch != gameRoot && ui.IsVisible(ch)) roots.push_back(ch);
        }
    }
    if (gameRoot && ui.HasControlNames()) {
        for (uintptr_t ch : ui.GetChildren(gameRoot)) {
            if (!ch || !ui.IsVisible(ch)) continue;
            const std::string cn = ui.GetControlName(ch);
            if (cn == "full_description_fixture" || cn == "PopupManager") roots.push_back(ch);
        }
    }
    if (roots.empty()) return false;

    std::vector<std::string> texts;
    int visited = 0;
    auto walk = [&](auto&& self, uintptr_t n, int d) -> void {
        if (!n || d > 12 || visited >= 450 || !ui.IsVisible(n)) return;
        ++visited;
        std::string t = ui.GetText(n);
        if (!t.empty() && t.size() <= 120) {
            for (char& c : t) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
            texts.push_back(t);
        }
        for (uintptr_t c : ui.GetChildren(n)) self(self, c, d + 1);
    };
    for (uintptr_t r : roots) walk(walk, r, 0);
    if (texts.empty()) return false;

    for (size_t i = 0; i < texts.size() && i < 4; ++i) {
        if (i > 0) outRawSummary += " | ";
        outRawSummary += texts[i];
    }

    // Use single Canonical Room Registry to extract room names from hovered tooltips
    if (wantMedallion) {
        static const char* kMedallions[] = {
            "Juatalotli", "Xipocado", "Quipolatl", "Uromoti",
            "Puhuarte", "Estazunti", "Hayoxi", "Atziri"
        };
        std::string baseMed;
        std::string payloadRoom;
        for (const auto& t : texts) {
            const std::string tl = LowerAscii(t);
            if (baseMed.empty()) {
                for (const char* m : kMedallions) {
                    if (tl.find(LowerAscii(m)) != std::string::npos) {
                        baseMed = m;
                        break;
                    }
                }
                if (baseMed.empty() && tl.find("medallion") != std::string::npos && t.size() <= 48) {
                    baseMed = t;
                }
            }
            if (payloadRoom.empty() && t.size() <= 48) {
                const RoomInfo ri = LookupRoomInfo(t);
                if (ri.family != RoomFamily::Unknown && ri.family != RoomFamily::Atziri &&
                    ri.family != RoomFamily::Architect && ri.family != RoomFamily::Entrance &&
                    ri.family != RoomFamily::Path) {
                    payloadRoom = t;
                }
            }
        }
        if (!baseMed.empty()) {
            outName = payloadRoom.empty() ? baseMed : (baseMed + " (" + payloadRoom + ")");
            return true;
        }
        return false;
    }

    // Parse Tier 1/2/3 or Roman I/II/III if present in tooltip lines
    for (const auto& t : texts) {
        const std::string tl = LowerAscii(t);
        if (tl.find("tier 3") != std::string::npos || tl.find("tier iii") != std::string::npos) outTier = 3;
        else if (tl.find("tier 2") != std::string::npos || tl.find("tier ii") != std::string::npos) outTier = (std::max)(outTier, 2);
        else if (tl.find("tier 1") != std::string::npos || tl.find("tier i") != std::string::npos) outTier = (std::max)(outTier, 1);
    }

    for (const auto& t : texts) {
        if (t.size() > 48) continue;
        const RoomInfo ri = LookupRoomInfo(t);
        if (ri.family != RoomFamily::Unknown) {
            outName = (ri.family == RoomFamily::Path) ? "Path" : t;
            return true;
        }
    }
    return false;
}

// shortcut: 4-neighbor orthogonal grid adjacency approximates connected temple doors until per-tile
// door bitmasks are decoded; "run temple" button state confirms playable Atziri connectivity.
inline void AnalyzeBoard(ConsoleBoard& b) {
    b.occupiedCount = 0;
    b.connectedCount = 0;
    b.disconnectedCount = 0;
    b.bridgeableTargetCount = 0;
    b.leafBufferCount = 0;
    b.spineOccupied = 0;
    b.firstSpineGapX = -1;

    for (int x = 0; x < 9; ++x) {
        if (b.cells[x][4].occupied) {
            ++b.spineOccupied;
        } else if (b.firstSpineGapX < 0) {
            b.firstSpineGapX = x;
        }
        for (int y = 0; y < 9; ++y) {
            auto& c = b.cells[x][y];
            c.inEntranceComp = false;
            c.isDisconnectedTarget = false;
            c.degree = 0;
            c.isLeaf = false;
            c.isBridge = false;
            c.hint = EmptyHint::None;
            c.bridgeDist = 0;
            c.hintTag.clear();
            if (c.occupied) ++b.occupiedCount;
        }
    }

    static constexpr int kDx[4] = { 1, -1, 0, 0 };
    static constexpr int kDy[4] = { 0, 0, 1, -1 };
    // Door bitmasks for dir 0..3: E(x+1)=0x2/0x8, W(x-1)=0x8/0x2, S(y+1)=0x4/0x1, N(y-1)=0x1/0x4
    static constexpr uint8_t kOutBit[4] = { 0x02, 0x08, 0x04, 0x01 };
    static constexpr uint8_t kInBit[4]  = { 0x08, 0x02, 0x01, 0x04 };
    auto doorsLink = [&](int x, int y, int dir) -> bool {
        if (!b.hasDoorMasks) return true;
        const int nx = x + kDx[dir], ny = y + kDy[dir];
        return ((b.cells[x][y].doorMask & kOutBit[dir]) != 0) &&
               ((b.cells[nx][ny].doorMask & kInBit[dir]) != 0);
    };
    // PoE 2 attachment rules (proven 686/686 empty cells across 11 live Path-selected dumps):
    // 1. Path cards attach to an existing open door OR any expandable Path tile (+0x507 bit 0x40 == 0).
    //    Fixed-door Path tiles (0x40 == 1) and closed-wall non-Path Rooms NEVER let Path cards punch a door.
    // 2. Regular Room cards can attach to ANY side of ANY Path tile (even 0x40 fixed-door Paths!).
    auto canAttachPathFromNeighbor = [&](int ex, int ey, int nx, int ny, int dirFromEmpty) -> bool {
        (void)ex; (void)ey;
        if (!b.hasDoorMasks) return true;
        const uint8_t dm = b.cells[nx][ny].doorMask & 0x0Fu;
        if ((dm & kInBit[dirFromEmpty]) != 0) return true;
        if (b.cells[nx][ny].isPathTile && !b.cells[nx][ny].isFixedDoors) return true;
        return false;
    };
    auto canAttachRoomFromNeighbor = [&](int ex, int ey, int nx, int ny, int dirFromEmpty) -> bool {
        if (canAttachPathFromNeighbor(ex, ey, nx, ny, dirFromEmpty)) return true;
        return b.cells[nx][ny].isPathTile;
    };

    // 1. BFS from Entrance (0, 4) across occupied 9x9 cells (respecting +0x507 door bitmasks when present)
    std::queue<std::pair<int, int>> q;
    if (b.cells[0][4].occupied) {
        b.cells[0][4].inEntranceComp = true;
        q.push({ 0, 4 });
    }
    while (!q.empty()) {
        const auto [x, y] = q.front();
        q.pop();
        ++b.connectedCount;
        for (int dir = 0; dir < 4; ++dir) {
            const int nx = x + kDx[dir], ny = y + kDy[dir];
            if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 &&
                b.cells[nx][ny].occupied && !b.cells[nx][ny].inEntranceComp && doorsLink(x, y, dir)) {
                b.cells[nx][ny].inEntranceComp = true;
                q.push({ nx, ny });
            }
        }
    }

    const bool atziriDoorOpen = !b.hasDoorMasks || ((b.cells[8][4].doorMask & 0x02) != 0);
    b.atziriCell.inEntranceComp = b.cells[8][4].inEntranceComp && b.atziriCell.occupied && atziriDoorOpen;
    b.spineComplete = (b.spineOccupied == 9) && b.cells[8][4].inEntranceComp && atziriDoorOpen;

    // 2. Mark disconnected pre-spawned targets & compute degrees inside Entrance component
    std::vector<std::pair<int, int>> targets;
    int disposableLeafCount = 0;
    for (int x = 0; x < 9; ++x) {
        for (int y = 0; y < 9; ++y) {
            auto& c = b.cells[x][y];
            if (!c.occupied) continue;
            if (!c.inEntranceComp) {
                c.isDisconnectedTarget = true;
                ++b.disconnectedCount;
                targets.push_back({ x, y });
                continue;
            }
            int deg = 0;
            for (int dir = 0; dir < 4; ++dir) {
                const int nx = x + kDx[dir], ny = y + kDy[dir];
                if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 &&
                    b.cells[nx][ny].inEntranceComp && doorsLink(x, y, dir)) ++deg;
            }
            if (x == 8 && y == 4 && b.atziriCell.inEntranceComp) ++deg; // (8,4) connects to (9,4) Atziri
            c.degree = deg;
            if (deg == 1 && !(x == 0 && y == 4)) {
                c.isLeaf = true;
                ++b.leafBufferCount;
                if (y != 4 && !IsRoyalAccessCell(c)) ++disposableLeafCount;
            }
        }
    }

    // 3. Articulation / Cut-Vertex check on Entrance component (0.5 downgrade-to-Path candidates)
    for (int tx = 0; tx < 9; ++tx) {
        for (int ty = 0; ty < 9; ++ty) {
            if (!b.cells[tx][ty].inEntranceComp || (tx == 0 && ty == 4)) continue;
            int reached = 0;
            std::array<std::array<bool, 9>, 9> vis{};
            std::queue<std::pair<int, int>> bq;
            vis[0][4] = true;
            bq.push({ 0, 4 });
            while (!bq.empty()) {
                const auto [x, y] = bq.front();
                bq.pop();
                ++reached;
                for (int dir = 0; dir < 4; ++dir) {
                    const int nx = x + kDx[dir], ny = y + kDy[dir];
                    if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 &&
                        !(nx == tx && ny == ty) && b.cells[nx][ny].inEntranceComp &&
                        !vis[nx][ny] && doorsLink(x, y, dir)) {
                        vis[nx][ny] = true;
                        bq.push({ nx, ny });
                    }
                }
            }
            if (reached < b.connectedCount - 1) {
                b.cells[tx][ty].isBridge = true;
            }
        }
    }

    // 4. Group disconnected pre-spawned targets into clusters & mark ONLY optimal shortest-bridge entry cells
    std::array<std::array<int, 9>, 9> targetCluster{};
    for (auto& col : targetCluster) col.fill(-1);
    int numClusters = 0;
    for (const auto& [sx, sy] : targets) {
        if (targetCluster[sx][sy] >= 0) continue;
        const int cid = numClusters++;
        std::queue<std::pair<int, int>> cq;
        targetCluster[sx][sy] = cid;
        cq.push({ sx, sy });
        while (!cq.empty()) {
            const auto [x, y] = cq.front();
            cq.pop();
            for (int dir = 0; dir < 4; ++dir) {
                const int nx = x + kDx[dir], ny = y + kDy[dir];
                if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 &&
                    b.cells[nx][ny].isDisconnectedTarget && targetCluster[nx][ny] < 0) {
                    targetCluster[nx][ny] = cid;
                    cq.push({ nx, ny });
                }
            }
        }
    }

    std::array<std::array<int, 9>, 9> bestBridgeSteps{};
    std::array<std::array<bool, 9>, 9> bestBridgeIsRoyal{};
    for (auto& col : bestBridgeSteps) col.fill(999);
    int minRoyalBridgeSteps = 999;
    int minOtherBridgeSteps = 999;

    bool royalOnBoard = false;
    bool royalAlreadyConnected = false;
    bool architectConnected = false;
    for (int x = 0; x < 9; ++x) {
        for (int y = 0; y < 9; ++y) {
            if (!b.cells[x][y].occupied) continue;
            if (IsRoyalAccessCell(b.cells[x][y])) {
                royalOnBoard = true;
                if (b.cells[x][y].inEntranceComp) royalAlreadyConnected = true;
            }
            if (b.cells[x][y].inEntranceComp && IsArchitectCell(b.cells[x][y])) {
                architectConnected = true;
            }
        }
    }
    const bool preStockForArchitect = architectConnected && !royalOnBoard;

    for (int cid = 0; cid < numClusters; ++cid) {
        std::array<std::array<int, 9>, 9> dist{};
        for (auto& col : dist) col.fill(999);
        std::queue<std::pair<int, int>> tq;
        for (const auto& [tx, ty] : targets) {
            if (targetCluster[tx][ty] == cid) {
                dist[tx][ty] = 0;
                tq.push({ tx, ty });
            }
        }
        while (!tq.empty()) {
            const auto [x, y] = tq.front();
            tq.pop();
            for (int dir = 0; dir < 4; ++dir) {
                const int nx = x + kDx[dir], ny = y + kDy[dir];
                if (nx < 0 || nx >= 9 || ny < 0 || ny >= 9 || b.cells[nx][ny].inEntranceComp) continue;
                // Never route a bridge through unrelated occupied rooms (e.g. Architect's Chamber 0x14)!
                if (b.cells[nx][ny].occupied && targetCluster[nx][ny] != cid) continue;
                const int nd = dist[x][y] + (b.cells[nx][ny].occupied ? 0 : 1);
                if (nd < dist[nx][ny]) {
                    dist[nx][ny] = nd;
                    tq.push({ nx, ny });
                }
            }
        }
        int minFrontier = 999;
        for (int x = 0; x < 9; ++x) {
            for (int y = 0; y < 9; ++y) {
                if (b.cells[x][y].occupied || dist[x][y] >= 999) continue;
                bool touchesEntrance = false;
                for (int dir = 0; dir < 4; ++dir) {
                    const int nx = x + kDx[dir], ny = y + kDy[dir];
                    if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 && b.cells[nx][ny].inEntranceComp) {
                        // 1-step gaps can be bridged by a Room (any side of any Path); >=2-step bridges need a Path door!
                        const bool ok = (dist[x][y] == 1)
                            ? canAttachRoomFromNeighbor(x, y, nx, ny, dir)
                            : canAttachPathFromNeighbor(x, y, nx, ny, dir);
                        if (ok) touchesEntrance = true;
                    }
                }
                if (touchesEntrance && dist[x][y] < minFrontier) minFrontier = dist[x][y];
            }
        }
        // General progression-only bridge filter (no hardcoded vault ID whack-a-mole!):
        // On live boards (roomTypeId != 0), ONLY bridge Royal Access (0x1b) and Architect (0x14);
        // ignore all other disconnected vaults/biomes regardless of ID or row.
        bool clusterIsEdgeOnly = true;
        bool clusterHasRoyal = false;
        bool clusterHasArchitect = false;
        bool clusterHasRealIds = false;
        for (const auto& [tx, ty] : targets) {
            if (targetCluster[tx][ty] == cid) {
                const auto& tc = b.cells[tx][ty];
                if (ty >= 1 && ty <= 7) clusterIsEdgeOnly = false;
                if (tc.roomTypeId != 0) clusterHasRealIds = true;
                if (IsRoyalAccessCell(tc)) clusterHasRoyal = true;
                if (IsArchitectCell(tc)) clusterHasArchitect = true;
            }
        }
        if (clusterHasRealIds) {
            if (!clusterHasRoyal && !clusterHasArchitect) continue;
        } else if (!clusterHasRoyal && clusterIsEdgeOnly) {
            continue;
        }

        const int maxBridgeSteps = clusterHasRoyal
            ? 8
            : (clusterHasArchitect ? (royalAlreadyConnected ? 1 : (royalOnBoard ? 2 : 4)) : 2);
        if (minFrontier <= maxBridgeSteps) {
            ++b.bridgeableTargetCount;
            if (clusterHasRoyal) minRoyalBridgeSteps = (std::min)(minRoyalBridgeSteps, minFrontier);
            else minOtherBridgeSteps = (std::min)(minOtherBridgeSteps, minFrontier);
            for (int x = 0; x < 9; ++x) {
                for (int y = 0; y < 9; ++y) {
                    if (b.cells[x][y].occupied || dist[x][y] != minFrontier) continue;
                    bool touchesEntrance = false;
                    for (int dir = 0; dir < 4; ++dir) {
                        const int nx = x + kDx[dir], ny = y + kDy[dir];
                        if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 && b.cells[nx][ny].inEntranceComp) {
                            const bool ok = (minFrontier == 1)
                                ? canAttachRoomFromNeighbor(x, y, nx, ny, dir)
                                : canAttachPathFromNeighbor(x, y, nx, ny, dir);
                            if (ok) touchesEntrance = true;
                        }
                    }
                    if (touchesEntrance) {
                        if (clusterHasRoyal && !bestBridgeIsRoyal[x][y]) {
                            bestBridgeIsRoyal[x][y] = true;
                            bestBridgeSteps[x][y] = minFrontier;
                        } else if (clusterHasRoyal == bestBridgeIsRoyal[x][y]) {
                            bestBridgeSteps[x][y] = (std::min)(bestBridgeSteps[x][y], minFrontier);
                        }
                    }
                }
            }
        }
    }

    // Check medallions for Puhuarte (reroll), Juatalotli (lock), Hayoxi/Xipocado (free use), Quipolatl/Estazunti (slot burn)
    b.hasPuhuarte = false;
    int puhuarteIdx = -1;
    int juatalotliIdx = -1;
    int juatalotliCount = 0;
    int uromotiCount = 0;
    int hayoxiXipIdx = -1;
    int quipolatlIdx = -1;
    int estazuntiIdx = -1;
    for (int i = 0; i < static_cast<int>(b.medallions.size()); ++i) {
        auto& ms = b.medallions[i];
        if (ms.targetRoom.empty()) ms.targetRoom = ExtractMedallionRoomPayload(ms.learnedName);
        const std::string ml = LowerAscii(ms.learnedName);
        if (ml.find("puhuarte") != std::string::npos) {
            b.hasPuhuarte = true;
            if (puhuarteIdx < 0) puhuarteIdx = i;
        } else if (ml.find("juatalotli") != std::string::npos) {
            if (juatalotliIdx < 0) juatalotliIdx = i;
            ++juatalotliCount;
        } else if (ml.find("uromoti") != std::string::npos || !ms.targetRoom.empty()) {
            ++uromotiCount;
        } else if (ml.find("hayoxi") != std::string::npos || ml.find("xipocado") != std::string::npos) {
            if (hayoxiXipIdx < 0) hayoxiXipIdx = i;
        } else if (ml.find("quipolatl") != std::string::npos) {
            if (quipolatlIdx < 0) quipolatlIdx = i;
        } else if (ml.find("estazunti") != std::string::npos) {
            if (estazuntiIdx < 0) estazuntiIdx = i;
        }
    }
    int spineTipX = -1;
    for (int x = 8; x >= 1; --x) {
        if (b.cells[x][4].occupied && b.cells[x][4].inEntranceComp) { spineTipX = x; break; }
    }
    const bool spineTipLocked = (spineTipX >= 1 && b.cells[spineTipX][4].isLocked);
    bool hasUpgradeableOffSpineRoom = false;
    for (int x = 0; x < 9 && !hasUpgradeableOffSpineRoom; ++x) {
        for (int y = 0; y < 9; ++y) {
            const auto& c = b.cells[x][y];
            if (!c.occupied || !c.inEntranceComp || y == 4 || c.isPathTile || c.roomTier >= 3) continue;
            const auto fam = LookupRoomInfo(c.roomName).family;
            if (fam == RoomFamily::Path || fam == RoomFamily::Entrance || fam == RoomFamily::RoyalAccess ||
                fam == RoomFamily::Architect) continue;
            hasUpgradeableOffSpineRoom = true;
            break;
        }
    }

    // Classify all cards in hand first
    for (auto& card : b.cards) {
        card.role = ClassifyRoomName(card.name);
    }

    // Check if PoE 2's "run temple" button is currently active
    const bool canRunNow = LowerAscii(b.actionText).find("run temple") != std::string::npos;

    // Determine if focused card/medallion targets an OccupiedCell vs EmptyCell
    const bool focusIsOccupiedTarget =
        (b.selectedCardIdx >= 0 && b.selectedCardIdx < static_cast<int>(b.cards.size()) &&
         LookupRoomInfo(b.cards[b.selectedCardIdx].name).targetMode == TargetMode::OccupiedCell) ||
        (b.selectedMedallionIdx >= 0 && b.selectedMedallionIdx < static_cast<int>(b.medallions.size()) &&
         GetMedallionTargetMode(b.medallions[b.selectedMedallionIdx].learnedName) == TargetMode::OccupiedCell);
    const bool useEmptyCanPlace = b.hasCanPlaceData && !focusIsOccupiedTarget;

    // Count ALL orthogonally adjacent Entrance-connected tiles (regardless of current doorMask):
    // In PoE 2, placing a Path connects unconditionally to every adjacent connected Room (punching a door -> 2x2 loop!).
    auto countRawAdjEntrance = [&](int x, int y) -> int {
        int n = 0;
        for (int dir = 0; dir < 4; ++dir) {
            const int nx = x + kDx[dir], ny = y + kDy[dir];
            if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 && b.cells[nx][ny].inEntranceComp) ++n;
        }
        return n;
    };

    // Dynamo (Generator) cannot punch into closed FX (0x40) fixed-door Path walls (proven N=3 live dumps: 084456, 084504, 231436).
    auto canAttachRoomCardFromNeighbor = [&](const std::string& cardName, int ex, int ey, int nx, int ny, int dir) -> bool {
        if (!cardName.empty() && LookupRoomInfo(cardName).family == RoomFamily::Generator) {
            return canAttachPathFromNeighbor(ex, ey, nx, ny, dir);
        }
        return canAttachRoomFromNeighbor(ex, ey, nx, ny, dir);
    };

    // Helper: does card `cardName` upgrade any known room adjacent to a legal, non-loop empty cell?
    // Uses directed CanPlaceRoomOffNeighbor so Dynamo/Workshop never attach directly to closed-wall rooms!
    auto cardHasUpgradeSpot = [&](const std::string& cardName) -> bool {
        for (int x = 0; x < 9; ++x) {
            for (int y = 0; y < 9; ++y) {
                if (b.cells[x][y].occupied || y == 4) continue;
                if (useEmptyCanPlace && !b.cells[x][y].canPlace) continue;
                const int rawAdj = countRawAdjEntrance(x, y);
                if (y != 3 && y != 5 && rawAdj >= 2) continue; // never wedge a deep room-chain between two branches!
                int adjEnt = 0;
                bool upg = false;
                for (int dir = 0; dir < 4; ++dir) {
                    const int nx = x + kDx[dir], ny = y + kDy[dir];
                    if (nx < 0 || nx >= 9 || ny < 0 || ny >= 9 || !b.cells[nx][ny].inEntranceComp) continue;
                    const bool triggersUpg = TriggersAdjacencyUpgrade(cardName, b.cells[nx][ny].roomName);
                    const bool canPlaceOffNbr = !b.cells[nx][ny].isPathTile &&
                                                CanPlaceRoomOffNeighbor(cardName, b.cells[nx][ny].roomName);
                    const bool attached = canAttachRoomCardFromNeighbor(cardName, x, y, nx, ny, dir) ||
                                          (rawAdj == 1 && canPlaceOffNbr);
                    if (attached) {
                        ++adjEnt;
                        if (triggersUpg) upg = true;
                    }
                }
                if (adjEnt == 1 && upg) return true;
            }
        }
        return false;
    };

    // Count connections a Room card actually creates at (x,y): Path/open-door neighbors + directed room-to-room neighbors.
    auto countRoomAdjConnections = [&](int x, int y, const std::string& cardName) -> int {
        int n = 0;
        for (int dir = 0; dir < 4; ++dir) {
            const int nx = x + kDx[dir], ny = y + kDy[dir];
            if (nx < 0 || nx >= 9 || ny < 0 || ny >= 9 || !b.cells[nx][ny].inEntranceComp) continue;
            if (canAttachRoomCardFromNeighbor(cardName, x, y, nx, ny, dir) ||
                (!b.cells[nx][ny].isPathTile && !cardName.empty() &&
                 CanPlaceRoomOffNeighbor(cardName, b.cells[nx][ny].roomName))) {
                ++n;
            }
        }
        return n;
    };

    // Collect legally placeable 1-tile flank cells for Rooms (1 Path/open-door connection; Path cards still enforce rawAdjEnt==1!)
    // sorted by: end-of-path x=8 bait first (protect BOTH (8,3) & (8,5) on Atziri runs!), then spacious, then descending x!
    const bool hasEndOfPathBait  = b.cells[8][3].inEntranceComp || b.cells[8][5].inEntranceComp;
    const bool bothEndOfPathBait = b.cells[8][3].inEntranceComp && b.cells[8][5].inEntranceComp;
    const bool wantEndX8         = (royalAlreadyConnected || preStockForArchitect) ? !bothEndOfPathBait : !hasEndOfPathBait;
    std::vector<std::pair<int, int>> legalFlanks;
    for (int pass = 0; pass < 2; ++pass) {
        for (int x = 8; x >= 0; --x) {
            const bool isPathSpine = b.cells[x][4].isPathTile;
            if ((pass == 0 && !isPathSpine) || (pass == 1 && isPathSpine)) continue;
            for (int y : { 3, 5 }) {
                if (b.cells[x][y].occupied || !b.cells[x][4].inEntranceComp) continue;
                if (!canAttachRoomFromNeighbor(x, y, x, 4, (y == 3) ? 2 : 3)) continue;
                if (useEmptyCanPlace && !b.cells[x][y].canPlace) continue;
                if (countRoomAdjConnections(x, y, "") == 1) legalFlanks.push_back({ x, y });
            }
        }
    }
    auto isFlankCrowded = [&](int x, int y) -> bool {
        return (x > 0 && b.cells[x - 1][y].occupied) || (x < 8 && b.cells[x + 1][y].occupied);
    };
    // Before Royal Key exists, an edge block at (x,0) [or (x,8)] creates a 1-step-bridge Royal Key trap at (x,2) [or (x,6)].
    // Avoid pinching that pocket shut with y=3/5 bait when non-pocket columns exist (never delay x=8 tip shields!).
    auto pinchesRoyalPocket = [&](int x, int y) -> bool {
        if (royalOnBoard || x >= 8) return false;
        if (y == 3) {
            if (!b.cells[x][0].occupied || b.cells[x][1].occupied || b.cells[x][2].occupied) return false;
            if ((x > 0 && b.cells[x - 1][2].occupied) || (x < 8 && b.cells[x + 1][2].occupied)) return false;
            return true;
        }
        if (y == 5) {
            if (!b.cells[x][8].occupied || b.cells[x][7].occupied || b.cells[x][6].occupied) return false;
            if ((x > 0 && b.cells[x - 1][6].occupied) || (x < 8 && b.cells[x + 1][6].occupied)) return false;
            return true;
        }
        return false;
    };
    std::stable_sort(legalFlanks.begin(), legalFlanks.end(), [&](const auto& a, const auto& c) {
        const bool aEnd = (wantEndX8 && a.first == 8);
        const bool cEnd = (wantEndX8 && c.first == 8);
        if (aEnd != cEnd) return aEnd;
        const bool aCrowd = isFlankCrowded(a.first, a.second);
        const bool cCrowd = isFlankCrowded(c.first, c.second);
        if (aCrowd != cCrowd) return !aCrowd;
        const bool aPocket = pinchesRoyalPocket(a.first, a.second);
        const bool cPocket = pinchesRoyalPocket(c.first, c.second);
        if (aPocket != cPocket) return !aPocket;
        if (a.first != c.first) return a.first > c.first;
        return b.cells[a.first][4].isPathTile && !b.cells[c.first][4].isPathTile;
    });

    // Also collect ANY ground-truth canPlace non-spine cell (for cards that attach to deeper branches)
    std::vector<std::pair<int, int>> fallbackCanPlaceOffSpine;
    if (useEmptyCanPlace) {
        for (int x = 8; x >= 0; --x) {
            for (int y = 0; y < 9; ++y) {
                if (y == 4 || b.cells[x][y].occupied || !b.cells[x][y].canPlace) continue;
                if (countRawAdjEntrance(x, y) == 1) fallbackCanPlaceOffSpine.push_back({ x, y });
            }
        }
    }
    const bool hasHighXFlank = !legalFlanks.empty() && legalFlanks[0].first >= 7;
    const bool needEndOfPathBait = b.spineComplete && !spineTipLocked && wantEndX8 && hasHighXFlank;
    // Empirical collapse data (board_diffs.jsonl, N=17 Atziri waves): Atziri deletes 7-10 tiles (median 8) ->
    // require >=7 disposable non-Royal off-spine leaves on Atziri runs, >=3 on normal runs (0 needed once spine tip is locked!).
    const int minBaitLeaves = royalAlreadyConnected ? 7 : 3;
    const bool needMoreBait = !spineTipLocked && (disposableLeafCount < minBaitLeaves) && !legalFlanks.empty();
    // Pre-Architect bait buffer (N=9 Architect waves delete 2-6 tiles, median 4; unplaced hand cards have 0% carryover):
    // Spend FREE hand Fodder/RewardLeaf cards up to 6 leaves before fighting Architect (saving medallions for Atziri!).
    const bool needPreStockHandBait =
        b.spineComplete && !spineTipLocked && preStockForArchitect &&
        (disposableLeafCount < 6) && !legalFlanks.empty();

    // Special handling for Architect's Reward Console inside IncursionTemple (Maxroll y=0/8 edge-blocking)
    if (b.isArchitectConsole && !b.cards.empty()) {
        b.bestCardIdx = -1;
        b.bestMedallionIdx = -1;
        b.bestMedallionTag.clear();
        b.readyToRun = false;
        for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
            if (b.cards[i].role == RoomRole::RoyalAccess) { b.bestCardIdx = i; break; }
        }
        if (b.bestCardIdx < 0) b.bestCardIdx = 0;

        for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
            auto& card = b.cards[i];
            if (card.role == RoomRole::RoyalAccess) {
                card.advice = (b.selectedCardIdx < 0 && i == b.bestCardIdx) ? "PICK #1 -> Near y=4" : "Near y=4";
            } else {
                card.advice = (b.selectedCardIdx < 0 && i == b.bestCardIdx) ? "PICK #1 -> EDGE y=0/8" : "EDGE y=0/8";
            }
        }

        b.activeTargetMode = TargetMode::EmptyCell;
        b.primaryTargetX = -1;
        b.primaryTargetY = -1;
        b.primaryTargetTag.clear();

        // Never guess a board tile before a card is clicked (wait for PoE 2's ground-truth +0x504!)
        if (b.selectedCardIdx < 0 || b.selectedCardIdx >= static_cast<int>(b.cards.size())) {
            const auto& bc = b.cards[b.bestCardIdx];
            b.phaseBanner = "ARCHITECT -> Click " + bc.name + " to see valid tiles";
            return;
        }

        const auto& fc = b.cards[b.selectedCardIdx];
        if (fc.role == RoomRole::RoyalAccess) {
            // Exact BFS empty-cell distance from open Entrance doors (no magic y-distance weights!)
            std::array<std::array<int, 9>, 9> bfsDist{};
            for (auto& col : bfsDist) col.fill(999);
            std::queue<std::pair<int, int>> rq;
            for (int x = 0; x < 9; ++x) {
                for (int y = 0; y < 9; ++y) {
                    if (b.cells[x][y].occupied) continue;
                    for (int dir = 0; dir < 4; ++dir) {
                        const int nx = x + kDx[dir], ny = y + kDy[dir];
                        if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 &&
                            b.cells[nx][ny].inEntranceComp && canAttachRoomFromNeighbor(x, y, nx, ny, dir)) {
                            bfsDist[x][y] = 1;
                            rq.push({ x, y });
                            break;
                        }
                    }
                }
            }
            while (!rq.empty()) {
                const auto [x, y] = rq.front();
                rq.pop();
                for (int dir = 0; dir < 4; ++dir) {
                    const int nx = x + kDx[dir], ny = y + kDy[dir];
                    if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 && !b.cells[nx][ny].occupied &&
                        bfsDist[x][y] + 1 < bfsDist[nx][ny]) {
                        bfsDist[nx][ny] = bfsDist[x][y] + 1;
                        rq.push({ nx, ny });
                    }
                }
            }

            int bestSteps = 999, bestAtzDx = 999;
            for (int x = 0; x < 9; ++x) {
                for (int y = 0; y < 9; ++y) {
                    const auto& c = b.cells[x][y];
                    if (c.occupied || y == 4 || (b.hasCanPlaceData && !c.canPlace)) continue;
                    const int steps = bfsDist[x][y];
                    const int atzDx = std::abs(x - 8);
                    if (steps < bestSteps || (steps == bestSteps && atzDx < bestAtzDx)) {
                        bestSteps = steps;
                        bestAtzDx = atzDx;
                        b.primaryTargetX = x;
                        b.primaryTargetY = y;
                        b.primaryTargetTag = "ROYAL #1";
                    }
                }
            }
        } else {
            // Maxroll edge-blocking: best = y=0/8 (EDGE BLOCK #1), acceptable = y=1/7 (OUTER BLOCK), skip y=2..6!
            int bestScore = -10000;
            for (int x = 0; x < 9; ++x) {
                for (int y = 0; y < 9; ++y) {
                    const auto& c = b.cells[x][y];
                    if (c.occupied || (b.hasCanPlaceData && !c.canPlace)) continue;
                    const bool isEdge  = (y == 0 || y == 8);
                    const bool isOuter = (y == 1 || y == 7);
                    if (!isEdge && !isOuter) continue; // skip y=2..6 (too close to spine/flanks)
                    const int score = (isEdge ? 1000 : 200) - std::abs(x - 4);
                    if (score > bestScore) {
                        bestScore = score;
                        b.primaryTargetX = x;
                        b.primaryTargetY = y;
                        b.primaryTargetTag = isEdge ? "EDGE BLOCK #1" : "OUTER BLOCK";
                    }
                }
            }
        }

        if (b.primaryTargetX >= 0) {
            b.phaseBanner = "ARCHITECT -> " + fc.name + " -> " + b.primaryTargetTag +
                            " (" + std::to_string(b.primaryTargetX) + "," + std::to_string(b.primaryTargetY) + ")";
        } else if (fc.role != RoomRole::RoyalAccess) {
            b.phaseBanner = "ARCHITECT -> SKIP " + fc.name + " (Only y=2..6 left, too close to spine)";
        } else {
            b.phaseBanner = "ARCHITECT -> Place " + fc.name + " on highlighted tile";
        }
        return;
    }

    // Ground-truth Path card door-mask helpers (Card +0x522 low nibble: 1=N, 2=E, 4=S, 8=W)
    auto popcount4 = [](uint8_t m) -> int {
        int c = 0;
        for (int bit = 0; bit < 4; ++bit) if (m & (1u << bit)) ++c;
        return c;
    };
    auto cardDoorsFitCell = [&](uint8_t cardMask, int ex, int ey) -> bool {
        if (cardMask == 0) return true; // legacy/synthetic test card without +0x522 doorMask
        // PoE 2 rejects Paths without an East door (0x02) at (8,4) because Atziri's Chamber is immediately East!
        if (ex == 8 && ey == 4 && (cardMask & 0x02u) == 0) return false;
        for (int dir = 0; dir < 4; ++dir) {
            if ((cardMask & kOutBit[dir]) == 0) continue;
            const int nx = ex + kDx[dir], ny = ey + kDy[dir];
            if (nx >= 0 && nx < 9 && ny >= 0 && ny < 9 &&
                b.cells[nx][ny].inEntranceComp && canAttachPathFromNeighbor(ex, ey, nx, ny, dir)) {
                return true;
            }
        }
        return false;
    };

    // Medallion slot economy (Atziri Rush) — computed before card selection so Smart Lock-First skips redundant bait!
    // 1. Burn-on-sight free value: Hayoxi (+crystals) / Xipocado (+chests)
    // 2. At >= 5/6 slots: burn deadweight Quipolatl (0 risk) -> Estazunti (non-Atziri only) BEFORE burning Juatalotli/Uromoti!
    // 3. Juatalotli: spend on unlocked spine tip before low-bait Atziri (even last lock, since Atziri breaks (8,4) 47%!) or at 6/6.
    const bool medNearCap = (b.medallionsMax > 0 && b.medallionsCur >= b.medallionsMax - 1);
    const bool medAtCap   = (b.medallionsMax > 0 && b.medallionsCur >= b.medallionsMax);
    const int  burnSlotIdx = medNearCap
        ? ((quipolatlIdx >= 0 && hasUpgradeableOffSpineRoom)
               ? quipolatlIdx
               : ((estazuntiIdx >= 0 && !royalAlreadyConnected && hasUpgradeableOffSpineRoom) ? estazuntiIdx : -1))
        : -1;
    const bool hasBurnableJunk = (burnSlotIdx >= 0);
    const bool wantSpineLock = (juatalotliIdx >= 0 && spineTipX >= 1 && !spineTipLocked) &&
                               ((juatalotliCount >= 1 && royalAlreadyConnected && needMoreBait) ||
                                (medAtCap && !hasBurnableJunk));

    int handBaitCount = 0;
    for (const auto& card : b.cards) {
        if (card.role == RoomRole::Fodder ||
            (card.role == RoomRole::RewardLeaf && LookupRoomInfo(card.name).family != RoomFamily::ForestBiome)) {
            ++handBaitCount;
        } else if (card.role == RoomRole::Path) {
            for (const auto& [fx, fy] : legalFlanks) {
                if (countRawAdjEntrance(fx, fy) == 1 && cardDoorsFitCell(card.doorMask, fx, fy)) { ++handBaitCount; break; }
            }
        }
    }
    const int maxAddableLeaves = (std::min)(handBaitCount, static_cast<int>(legalFlanks.size()));
    const bool canReachBaitWithHand = (disposableLeafCount + maxAddableLeaves) >= minBaitLeaves;
    // Smart Lock-First: if hand cards can't hit 5 leaves and surplus Juatalotli will fire anyway, lock (8,4) FIRST and skip bait!
    const bool lockFirstInsteadOfBait =
        b.spineComplete && canRunNow && wantSpineLock && royalAlreadyConnected && !canReachBaitWithHand;

    // Pick #1 recommended card — Invariant 2 & 3:
    // - Always cover end-of-path bait (8,3)/(8,5) when spine is 9/9
    // - Never auto-skip high-value currency rooms (Sacrificial, Corruption, Alchemy, Thaumaturge, Vaults, Royal Access)
    // - Never force AvoidSpine junk or extra Fodder clutter when canRunNow is active
    b.bestCardIdx = -1;
    b.bestMedallionIdx = -1;
    b.bestMedallionTag.clear();
    bool hasSpineFittingPath = false;
    if (!b.cards.empty()) {
        auto findRole = [&](RoomRole r) -> int {
            for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                if (b.cards[i].role == r) return i;
            }
            return -1;
        };
        auto findHighValueCard = [&]() -> int {
            for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                if (IsHighValueCurrencyRoom(b.cards[i].name)) return i;
            }
            return -1;
        };
        auto findUpgradeCard = [&]() -> int {
            for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                if (b.cards[i].role != RoomRole::Path && b.cards[i].role != RoomRole::AvoidSpine &&
                    cardHasUpgradeSpot(b.cards[i].name)) return i;
            }
            return -1;
        };
        auto findNonForestRewardLeaf = [&]() -> int {
            for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                if (b.cards[i].role == RoomRole::RewardLeaf &&
                    LookupRoomInfo(b.cards[i].name).family != RoomFamily::ForestBiome) return i;
            }
            return -1;
        };
        auto findBestPathForSpine = [&]() -> int {
            int bestIdx = -1, bestScore = -10000;
            if (b.firstSpineGapX < 0) return -1;
            for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                const auto& c = b.cards[i];
                if (c.role != RoomRole::Path) continue;
                if (!cardDoorsFitCell(c.doorMask, b.firstSpineGapX, 4)) continue;
                int score = 0;
                if (c.doorMask != 0) {
                    if (c.doorMask == 0x0Au) score += 100;             // straight EW: ideal spine, zero N/S side doors
                    if ((c.doorMask & 0x02u) != 0) score += 60;        // has East door to keep advancing toward Atziri
                    score -= 10 * popcount4(c.doorMask);               // fewer extra side doors beats 4-way NESW
                }
                if (score > bestScore) { bestScore = score; bestIdx = i; }
            }
            return bestIdx;
        };
        auto findBestPathForBridge = [&](bool royalOnly) -> int {
            int bestIdx = -1, bestScore = -10000;
            for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                const auto& c = b.cards[i];
                if (c.role != RoomRole::Path) continue;
                int cardBest = -10000;
                for (int x = 0; x < 9; ++x) {
                    for (int y = 0; y < 9; ++y) {
                        if (b.cells[x][y].occupied || bestBridgeSteps[x][y] >= 999) continue;
                        if (royalOnly && !bestBridgeIsRoyal[x][y]) continue;
                        if (!cardDoorsFitCell(c.doorMask, x, y)) continue;
                        int score = 200 - bestBridgeSteps[x][y] * 20;
                        if (c.doorMask != 0) {
                            const bool continuesDir = (y < 4 && (c.doorMask & 0x01u)) || (y > 4 && (c.doorMask & 0x04u));
                            if (continuesDir) score += 50;             // keeps moving vertically toward target
                            score -= 15 * popcount4(c.doorMask);       // prefer 2-door NS/bend over 4-way NESW
                        }
                        if (score > cardBest) cardBest = score;
                    }
                }
                if (cardBest > bestScore) { bestScore = cardBest; bestIdx = i; }
            }
            return bestIdx;
        };
        auto findBestPathForBait = [&](bool endX8Only = false) -> int {
            int bestIdx = -1, bestScore = -10000;
            for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                const auto& c = b.cards[i];
                if (c.role != RoomRole::Path) continue;
                int cardBest = -10000;
                for (const auto& [fx, fy] : legalFlanks) {
                    if (endX8Only && fx != 8) continue;
                    if (countRawAdjEntrance(fx, fy) != 1 || !cardDoorsFitCell(c.doorMask, fx, fy)) continue;
                    int score = fx * 5;
                    if (c.doorMask != 0) {
                        score -= 20 * popcount4(c.doorMask);           // fewest doors (avoid NESW 4-way bait!)
                        if (fx < 8 && (c.doorMask & 0x02u)) score -= 25; // inward East side door risks loop
                        if (fx > 0 && (c.doorMask & 0x08u)) score -= 25; // inward West side door risks loop
                    }
                    if (score > cardBest) cardBest = score;
                }
                if (cardBest > bestScore) { bestScore = cardBest; bestIdx = i; }
            }
            return bestIdx;
        };
        if (!b.spineComplete) {
            b.bestCardIdx = findBestPathForSpine();
            hasSpineFittingPath = (b.bestCardIdx >= 0);
            if (b.bestCardIdx < 0 && hasHighXFlank) b.bestCardIdx = findRole(RoomRole::RoyalAccess);
            if (b.bestCardIdx < 0) b.bestCardIdx = findUpgradeCard();
            if (b.bestCardIdx < 0 && !legalFlanks.empty()) b.bestCardIdx = findHighValueCard();
            if (b.bestCardIdx < 0 && needMoreBait) {
                b.bestCardIdx = findRole(RoomRole::Fodder);
                if (b.bestCardIdx < 0) b.bestCardIdx = findNonForestRewardLeaf();
                if (b.bestCardIdx < 0) b.bestCardIdx = findBestPathForBait();
            }
            if (b.bestCardIdx < 0 && !canRunNow) {
                b.bestCardIdx = findRole(RoomRole::Fodder);
                if (b.bestCardIdx < 0) b.bestCardIdx = findNonForestRewardLeaf();
                if (b.bestCardIdx < 0) b.bestCardIdx = findBestPathForBait();
                if (b.bestCardIdx < 0) b.bestCardIdx = findRole(RoomRole::AvoidSpine);
            }
        } else {
            if (b.bridgeableTargetCount > 0) {
                const bool hasRoyalBr = (minRoyalBridgeSteps < 999);
                const int winBridgeMinSteps = hasRoyalBr ? minRoyalBridgeSteps : minOtherBridgeSteps;
                if (winBridgeMinSteps == 1) {
                    // 1-step bridge: prefer Room over Path so we don't drop a 4-way Path & poison neighbors with 2x2 loops!
                    b.bestCardIdx = findRole(RoomRole::Fodder);
                    if (b.bestCardIdx < 0) b.bestCardIdx = findNonForestRewardLeaf();
                    if (b.bestCardIdx < 0) b.bestCardIdx = findBestPathForBridge(hasRoyalBr);
                    if (b.bestCardIdx < 0) b.bestCardIdx = findRole(RoomRole::AvoidSpine);
                } else {
                    b.bestCardIdx = findBestPathForBridge(hasRoyalBr);
                }
            }
            if (b.bestCardIdx < 0 && hasHighXFlank) b.bestCardIdx = findRole(RoomRole::RoyalAccess);
            if (b.bestCardIdx < 0 && !lockFirstInsteadOfBait) b.bestCardIdx = findUpgradeCard();
            if (b.bestCardIdx < 0 && !legalFlanks.empty()) b.bestCardIdx = findHighValueCard();
            if (b.bestCardIdx < 0 && !lockFirstInsteadOfBait && (needEndOfPathBait || needMoreBait)) {
                b.bestCardIdx = findRole(RoomRole::Fodder);
                if (b.bestCardIdx < 0) b.bestCardIdx = findNonForestRewardLeaf();
                if (b.bestCardIdx < 0) b.bestCardIdx = findBestPathForBait(!needMoreBait);
            }
            if (b.bestCardIdx < 0 && needPreStockHandBait) {
                b.bestCardIdx = findRole(RoomRole::Fodder);
                if (b.bestCardIdx < 0) b.bestCardIdx = findNonForestRewardLeaf();
            }
            if (b.bestCardIdx < 0 && !canRunNow) {
                b.bestCardIdx = findNonForestRewardLeaf();
                if (b.bestCardIdx < 0) b.bestCardIdx = findRole(RoomRole::Fodder);
                if (b.bestCardIdx < 0) b.bestCardIdx = findBestPathForBait();
                if (b.bestCardIdx < 0) b.bestCardIdx = findRole(RoomRole::Path);
                if (b.bestCardIdx < 0) b.bestCardIdx = findRole(RoomRole::AvoidSpine);
            }
        }
    }

    if (b.selectedCardIdx < 0 && b.selectedMedallionIdx < 0 && b.bestCardIdx < 0) {
        // 1. Free-value global medallions (Hayoxi / Xipocado)
        if (hayoxiXipIdx >= 0) {
            b.bestMedallionIdx = hayoxiXipIdx;
            b.bestMedallionTag = "USE NOW";
        }
        // 2. Burn deadweight Quipolatl / Estazunti at >= 5/6 to free medallion slots BEFORE touching Uromoti/Juatalotli!
        if (b.bestMedallionIdx < 0 && burnSlotIdx >= 0) {
            b.bestMedallionIdx = burnSlotIdx;
            b.bestMedallionTag = "BURN SLOT";
        }
        // 3. Juatalotli spine-tip lock BEFORE Uromoti: deterministic (8,4) protection beats +1 probabilistic leaf!
        if (b.bestMedallionIdx < 0 && wantSpineLock) {
            b.bestMedallionIdx = juatalotliIdx;
            b.bestMedallionTag = "LOCK #1";
        }
        // 4. Room-adding medallion (Uromoti, including unhovered!): proactive bait before Atziri when (8,4) unlocked
        if (b.bestMedallionIdx < 0) {
            for (int i = 0; i < static_cast<int>(b.medallions.size()); ++i) {
                const auto& ms = b.medallions[i];
                const bool isUromoti = (LowerAscii(ms.learnedName).find("uromoti") != std::string::npos) ||
                                       !ms.targetRoom.empty();
                if (!isUromoti) continue;
                const bool useful = needEndOfPathBait ||
                                    (royalAlreadyConnected && needMoreBait && !spineTipLocked) ||
                                    (medNearCap && uromotiCount >= 2 && !hasBurnableJunk) ||
                                    (medAtCap && !hasBurnableJunk) ||
                                    (!canRunNow && !ms.targetRoom.empty() &&
                                     (IsHighValueCurrencyRoom(ms.targetRoom) || cardHasUpgradeSpot(ms.targetRoom)));
                if (useful && !legalFlanks.empty()) {
                    b.bestMedallionIdx = i;
                    b.bestMedallionTag = "USE #1";
                    break;
                }
            }
        }
        // 5. Puhuarte reroll ONLY when hand is actually blocking a goal (never waste Puhuarte when already ready to run!)
        const bool needReroll = !b.spineComplete || b.bridgeableTargetCount > 0 ||
                                needEndOfPathBait || needMoreBait || !canRunNow ||
                                (medAtCap && !hasBurnableJunk);
        if (b.bestMedallionIdx < 0 && puhuarteIdx >= 0 && !b.cards.empty() && needReroll) {
            b.bestMedallionIdx = puhuarteIdx;
            b.bestMedallionTag = "REROLL #1";
        }
    } else if (b.selectedCardIdx < 0 && b.selectedMedallionIdx < 0 &&
               !b.spineComplete && puhuarteIdx >= 0 && !b.cards.empty() && !hasSpineFittingPath) {
        // Spine < 9 and 0 spine-fitting Path in hand -> highlight Puhuarte reroll as an explicit option
        b.bestMedallionIdx = puhuarteIdx;
        b.bestMedallionTag = "REROLL #1";
    } else if (b.selectedCardIdx < 0 && b.selectedMedallionIdx < 0) {
        // Side-badge on medallion bar without overriding card strip: Hayoxi/Xip -> BURN SLOT (Quipolatl/Estazunti) -> LOCK #1
        if (hayoxiXipIdx >= 0) {
            b.bestMedallionIdx = hayoxiXipIdx;
            b.bestMedallionTag = "USE NOW";
        } else if (burnSlotIdx >= 0) {
            b.bestMedallionIdx = burnSlotIdx;
            b.bestMedallionTag = "BURN SLOT";
        } else if (wantSpineLock) {
            b.bestMedallionIdx = juatalotliIdx;
            b.bestMedallionTag = "LOCK #1";
        }
    }

    // Last-resort off-spine bait: after Uromoti/Puhuarte medallions, use AvoidSpine (Commander/Dynamo) off y=4
    // when bait buffer is still below target so Atziri's 5-7 tile collapse wave never chews into the y=4 spine!
    if (b.selectedCardIdx < 0 && b.selectedMedallionIdx < 0 &&
        b.bestCardIdx < 0 && b.bestMedallionIdx < 0 &&
        (needEndOfPathBait || needMoreBait) && !legalFlanks.empty()) {
        for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
            if (b.cards[i].role == RoomRole::AvoidSpine) {
                b.bestCardIdx = i;
                break;
            }
        }
    }

    // State 0: ready to run when hand is empty OR (canRunNow && no positive-EV card/medallion left to recommend)
    b.readyToRun = (b.cards.empty() && b.bestMedallionIdx < 0 && b.selectedMedallionIdx < 0) ||
                   (canRunNow && b.bestCardIdx < 0 && b.selectedCardIdx < 0 &&
                    b.bestMedallionIdx < 0 && b.selectedMedallionIdx < 0);

    // Active card or medallion for board upgrade & target computation
    const int focusCardIdx = (b.selectedCardIdx >= 0 && b.selectedCardIdx < static_cast<int>(b.cards.size()))
                                 ? b.selectedCardIdx
                                 : b.bestCardIdx;
    const int focusMedIdx = (b.selectedMedallionIdx >= 0 && b.selectedMedallionIdx < static_cast<int>(b.medallions.size()))
                                ? b.selectedMedallionIdx
                                : ((b.selectedCardIdx < 0 && b.bestCardIdx < 0 && b.bestMedallionIdx >= 0 &&
                                    (b.bestMedallionTag == "USE #1" || b.bestMedallionTag == "LOCK #1" ||
                                     b.bestMedallionTag == "BURN SLOT"))
                                       ? b.bestMedallionIdx
                                       : -1);
    std::vector<std::string> activeCardNames;
    RoomRole focusRole = RoomRole::Unknown;
    uint8_t focusPathDoorMask = 0;
    b.activeTargetMode = TargetMode::None;
    std::string focusMedName;
    if (focusMedIdx >= 0 && focusMedIdx < static_cast<int>(b.medallions.size())) {
        focusMedName = b.medallions[focusMedIdx].learnedName;
        b.activeTargetMode = GetMedallionTargetMode(focusMedName);
        const std::string& tr = b.medallions[focusMedIdx].targetRoom;
        if (!tr.empty()) {
            activeCardNames.push_back(tr);
            focusRole = ClassifyRoomName(tr);
        } else {
            focusRole = RoomRole::RewardLeaf;
        }
    } else if (focusCardIdx >= 0 && focusCardIdx < static_cast<int>(b.cards.size())) {
        const auto ri = LookupRoomInfo(b.cards[focusCardIdx].name);
        activeCardNames.push_back(b.cards[focusCardIdx].name);
        focusRole = ri.role;
        if (focusRole == RoomRole::Path) focusPathDoorMask = b.cards[focusCardIdx].doorMask;
        b.activeTargetMode = ri.targetMode;
    } else {
        for (const auto& card : b.cards) activeCardNames.push_back(card.name);
        b.activeTargetMode = TargetMode::EmptyCell;
    }

    // 5. Classify empty frontier cells touching the Entrance component
    const bool isPathFocus = (focusRole == RoomRole::Path);
    int bestBridgeX = -1, bestBridgeY = -1, bestBridgeDist = 999, bestBridgeAtzDist = 999;
    bool bestBridgeIsRoyalWin = false;
    int bestUpgX = -1, bestUpgY = -1;
    bool bestUpgShieldsTip = false;
    for (int x = 0; x < 9; ++x) {
        for (int y = 0; y < 9; ++y) {
            auto& c = b.cells[x][y];
            if (c.occupied) continue;
            // Invariant 1: Ground-truth placement gate — never highlight an empty tile PoE 2 rejects!
            if (useEmptyCanPlace && !c.canPlace) continue;
            // Ground-truth Path door-mask gate (works pre-click too!)
            if (focusPathDoorMask != 0 && !useEmptyCanPlace && !cardDoorsFitCell(focusPathDoorMask, x, y)) continue;

            const std::string& focusNameStep5 = (!activeCardNames.empty()) ? activeCardNames[0] : std::string{};
            const int rawAdjEnt = countRawAdjEntrance(x, y);
            int adjEntrance = 0;
            bool upgradesAdj = false;
            bool attachesVertX8 = false;
            for (int dir = 0; dir < 4; ++dir) {
                const int nx = x + kDx[dir], ny = y + kDy[dir];
                if (nx < 0 || nx >= 9 || ny < 0 || ny >= 9 || !b.cells[nx][ny].inEntranceComp) continue;
                bool triggersUpg = false;
                bool canPlaceOffNbr = false;
                if (!isPathFocus) {
                    for (const auto& cn : activeCardNames) {
                        if (TriggersAdjacencyUpgrade(cn, b.cells[nx][ny].roomName)) triggersUpg = true;
                        if (CanPlaceRoomOffNeighbor(cn, b.cells[nx][ny].roomName)) canPlaceOffNbr = true;
                    }
                }
                const bool roomSynergyAttach = !isPathFocus && !b.cells[nx][ny].isPathTile && canPlaceOffNbr;
                const bool roomChainAttach = roomSynergyAttach ||
                                             (!isPathFocus && !b.cells[nx][ny].isPathTile && rawAdjEnt == 1 &&
                                              useEmptyCanPlace && c.canPlace);
                const bool attached = isPathFocus ? canAttachPathFromNeighbor(x, y, nx, ny, dir)
                                                  : (canAttachRoomCardFromNeighbor(focusNameStep5, x, y, nx, ny, dir) || roomChainAttach);
                if (attached) {
                    ++adjEntrance;
                    if (triggersUpg || roomChainAttach) upgradesAdj = true;
                    if (x == 8 && nx == 8) attachesVertX8 = true;
                }
            }
            if (adjEntrance == 0) {
                if (y == 4 && !b.spineComplete && !b.hasCanPlaceData) {
                    c.hint = (x == b.firstSpineGapX) ? EmptyHint::SpineNext : EmptyHint::SpineLater;
                    c.hintTag = (x == b.firstSpineGapX) ? "SPINE #1" : "SPINE";
                }
                continue;
            }

            const int bridgeSteps = bestBridgeSteps[x][y];
            const bool isRoyalBridge = bestBridgeIsRoyal[x][y];
            // Step 4 already enforced per-cluster maxBridgeSteps (8 for Royal, 4 for Architect if 0 Royal, 2 otherwise)
            const bool allowBridge = b.spineComplete && (bridgeSteps < 999);
            // Never wedge a deep room-chain tile (y != 3 && y != 5) between two separate connected branches!
            const bool isLoopRisk = (isPathFocus || (y != 3 && y != 5)) ? (rawAdjEnt >= 2) : (adjEntrance >= 2);

            if (y == 4) {
                c.hint = (x == b.firstSpineGapX) ? EmptyHint::SpineNext : EmptyHint::SpineLater;
                c.hintTag = (x == b.firstSpineGapX) ? "SPINE #1" : "SPINE";
            } else if (allowBridge && (adjEntrance == 1 || bridgeSteps == 1)) {
                c.hint = EmptyHint::BridgeStep;
                c.bridgeDist = bridgeSteps;
                c.hintTag = (isRoyalBridge ? "ROYAL BRIDGE " : "BRIDGE ") + std::to_string(bridgeSteps);
                const int atzD = std::abs(x - 8) + std::abs(y - 4);
                const bool winsRoyal = (isRoyalBridge && !bestBridgeIsRoyalWin);
                const bool sameTierBetter = (isRoyalBridge == bestBridgeIsRoyalWin) &&
                    (bridgeSteps < bestBridgeDist || (bridgeSteps == bestBridgeDist && atzD < bestBridgeAtzDist));
                if (winsRoyal || sameTierBetter) {
                    bestBridgeIsRoyalWin = isRoyalBridge;
                    bestBridgeDist = bridgeSteps;
                    bestBridgeAtzDist = atzD;
                    bestBridgeX = x;
                    bestBridgeY = y;
                }
            } else if (isLoopRisk) {
                c.hint = EmptyHint::LoopTrap;
                c.hintTag = "LOOP!";
            } else if (upgradesAdj) {
                c.hint = EmptyHint::UpgradeAdj;
                c.hintTag = "UPGRADE";
                const bool betterUpg = (bestUpgX < 0) ||
                    (attachesVertX8 && !bestUpgShieldsTip) ||
                    (attachesVertX8 == bestUpgShieldsTip && x > bestUpgX);
                if (betterUpg) {
                    bestUpgX = x;
                    bestUpgY = y;
                    bestUpgShieldsTip = attachesVertX8;
                }
            } else if ((y == 3 || y == 5) && b.cells[x][4].inEntranceComp) {
                c.hint = EmptyHint::FlankBuffer;
                c.hintTag = "BAIT";
            }
        }
    }

    // Compute single #1 click-here target for the focused card
    b.primaryTargetX = -1;
    b.primaryTargetY = -1;
    b.primaryTargetTag.clear();
    int bestBaitX = -1, bestBaitY = -1;
    const std::string& focusCardName = (!activeCardNames.empty()) ? activeCardNames[0] : std::string{};
    for (const auto& [fx, fy] : legalFlanks) {
        if (isPathFocus) {
            if (countRawAdjEntrance(fx, fy) != 1) continue;
            if (focusPathDoorMask != 0 && !useEmptyCanPlace && !cardDoorsFitCell(focusPathDoorMask, fx, fy)) continue;
        } else if (!focusCardName.empty() && countRoomAdjConnections(fx, fy, focusCardName) != 1) {
            continue;
        }
        bestBaitX = fx; bestBaitY = fy; break;
    }
    if (bestBaitX < 0 && !fallbackCanPlaceOffSpine.empty()) {
        bestBaitX = fallbackCanPlaceOffSpine[0].first;
        bestBaitY = fallbackCanPlaceOffSpine[0].second;
    }

    if (!b.readyToRun && b.activeTargetMode == TargetMode::OccupiedCell) {
        // Safe guard #1: only enforce +0x504 on occupied cells if at least 1 occupied cell has canPlace==true
        bool anyOccCanPlace = false;
        if (b.hasCanPlaceData) {
            for (int x = 0; x < 9 && !anyOccCanPlace; ++x)
                for (int y = 0; y < 9; ++y)
                    if (b.cells[x][y].occupied && b.cells[x][y].canPlace) { anyOccCanPlace = true; break; }
        }
        const bool gateOcc = b.hasCanPlaceData && anyOccCanPlace;

        if (focusRole == RoomRole::ActionSacrifice) {
            int bestScore = -10000;
            for (int x = 0; x < 9; ++x) {
                for (int y = 0; y < 9; ++y) {
                    const auto& c = b.cells[x][y];
                    if (!c.occupied || (gateOcc && !c.canPlace)) continue;
                    // Hard bans: Entrance, y=4 spine, bridges, Royal Access, Architect, Sacrificial itself
                    if ((x == 0 && y == 4) || y == 4 || c.isBridge) continue;
                    const RoomInfo ri = LookupRoomInfo(c.roomName);
                    if (ri.family == RoomFamily::RoyalAccess || ri.family == RoomFamily::Architect ||
                        ri.family == RoomFamily::Sacrificial || ri.family == RoomFamily::Path || c.isPathTile) continue;

                    int score = 0;
                    if (c.isLeaf) score += 100;
                    if (ri.role == RoomRole::AvoidSpine) score += 40;
                    else if (ri.role == RoomRole::Fodder) score += 30;
                    if (c.roomTier <= 1) score += 20;
                    else if (c.roomTier == 2) score -= 30;
                    else if (c.roomTier >= 3) score -= 80;
                    if (ri.isHighValue) score -= 60;
                    score -= x; // preserve x=8 end-of-path bait leaves when lower-x junk leaves exist
                    if (score > bestScore) {
                        bestScore = score;
                        b.primaryTargetX = x;
                        b.primaryTargetY = y;
                        b.primaryTargetTag = "SACRIFICE #1";
                    }
                }
            }
        } else {
            // Occupied-targeting medallions: Quipolatl (Upgrade), Juatalotli (Lock), Estazunti (Mod)
            const std::string ml = LowerAscii(focusMedName);
            const bool isUpg  = ml.find("quipolatl") != std::string::npos;
            const bool isLock = ml.find("juatalotli") != std::string::npos;
            int bestScore = -10000;
            for (int x = 0; x < 9; ++x) {
                for (int y = 0; y < 9; ++y) {
                    const auto& c = b.cells[x][y];
                    if (!c.occupied || (x == 0 && y == 4) || (gateOcc && !c.canPlace)) continue;
                    if (isLock && c.isLocked) continue; // never double-lock an already-locked tile (+0x507 & 0x20)!
                    const RoomInfo ri = LookupRoomInfo(c.roomName);
                    if (ri.family == RoomFamily::Entrance) continue;
                    if (!isLock && (c.isPathTile || ri.family == RoomFamily::Path)) continue;
                    int score = x;
                    if (isUpg) {
                        if (c.roomTier >= 3) continue;
                        if (ri.isHighValue && c.roomTier == 2) score += 120;
                        else if (ri.isHighValue) score += 80;
                        else if (ri.family == RoomFamily::Spymaster) score += 60;
                    } else if (isLock) {
                        // Atziri Rush: rightmost unlocked connected spine tile ((8,4) or spine tip) stops chain collapse!
                        if (y == 4 && c.inEntranceComp && x == spineTipX) score += 1000;
                        else if (y == 4 && c.inEntranceComp) score += 500 + x * 10;
                        else if (ri.isHighValue && c.roomTier >= 3) score += 120;
                        else if (ri.family == RoomFamily::RoyalAccess) score += 100;
                        else if (ri.isHighValue) score += 60;
                    } else {
                        if (ri.isHighValue) score += 80;
                    }
                    if (score > bestScore) {
                        bestScore = score;
                        b.primaryTargetX = x;
                        b.primaryTargetY = y;
                        b.primaryTargetTag = isUpg ? "UPGRADE #1" : (isLock ? "LOCK #1" : "MOD #1");
                    }
                }
            }
        }
    } else if (!b.readyToRun) {
        const bool isForestFocus = !activeCardNames.empty() &&
            LookupRoomInfo(activeCardNames[0]).family == RoomFamily::ForestBiome;
        const bool canOneStepRoomBridge = (bestBridgeX >= 0 && bestBridgeDist == 1 && !isForestFocus);
        const char* bridgeTag = bestBridgeIsRoyalWin ? "ROYAL BRIDGE #1" : "BRIDGE #1";
        switch (focusRole) {
            case RoomRole::Path: {
                int pathCardCount = 0;
                bool otherPathFitsGoal = false;
                for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
                    if (b.cards[i].role != RoomRole::Path) continue;
                    ++pathCardCount;
                    if (i == b.selectedCardIdx) continue;
                    if (!b.spineComplete && b.firstSpineGapX >= 0) {
                        if (cardDoorsFitCell(b.cards[i].doorMask, b.firstSpineGapX, 4)) otherPathFitsGoal = true;
                    } else if (b.spineComplete && b.bridgeableTargetCount > 0) {
                        for (int x = 0; x < 9 && !otherPathFitsGoal; ++x)
                            for (int y = 0; y < 9; ++y)
                                if (!b.cells[x][y].occupied && bestBridgeSteps[x][y] < 999 &&
                                    cardDoorsFitCell(b.cards[i].doorMask, x, y)) {
                                    otherPathFitsGoal = true; break;
                                }
                    }
                }
                const bool spineGapFits = (!b.spineComplete && b.firstSpineGapX >= 0) &&
                    (b.hasCanPlaceData ? b.cells[b.firstSpineGapX][4].canPlace
                                       : cardDoorsFitCell(focusPathDoorMask, b.firstSpineGapX, 4));
                const bool allowBaitInstead = !otherPathFitsGoal && (needEndOfPathBait || needMoreBait) && (bestBaitX >= 0);
                const bool wrongPathShape = (b.selectedCardIdx >= 0) && (b.hasCanPlaceData || focusPathDoorMask != 0) &&
                    ((!b.spineComplete && b.firstSpineGapX >= 0 && !spineGapFits) ||
                     (b.spineComplete && b.bridgeableTargetCount > 0 && bestBridgeX < 0)) &&
                    !allowBaitInstead;
                if (!b.spineComplete && b.firstSpineGapX >= 0 && spineGapFits) {
                    b.primaryTargetX = b.firstSpineGapX;
                    b.primaryTargetY = 4;
                    b.primaryTargetTag = "SPINE #1";
                } else if (bestBridgeX >= 0) {
                    b.primaryTargetX = bestBridgeX;
                    b.primaryTargetY = bestBridgeY;
                    b.primaryTargetTag = bridgeTag;
                } else if (wrongPathShape) {
                    b.primaryTargetTag = (pathCardCount >= 2) ? "WRONG SHAPE MULTI" : "WRONG SHAPE";
                } else if (bestBaitX >= 0) {
                    b.primaryTargetX = bestBaitX;
                    b.primaryTargetY = bestBaitY;
                    b.primaryTargetTag = "BAIT #1";
                }
                break;
            }
            case RoomRole::RoyalAccess:
                if (bestBaitX >= 0) {
                    b.primaryTargetX = bestBaitX;
                    b.primaryTargetY = bestBaitY;
                    b.primaryTargetTag = "ROYAL #1";
                }
                break;
            case RoomRole::Fodder: {
                const bool upgBeatsBait = (bestUpgX >= 0) &&
                    !(wantEndX8 && bestBaitX == 8 && !bestUpgShieldsTip) &&
                    !(needMoreBait && bestBaitX >= 0 && bestUpgY != 3 && bestUpgY != 5 && !bestUpgShieldsTip);
                if (canOneStepRoomBridge) {
                    b.primaryTargetX = bestBridgeX;
                    b.primaryTargetY = bestBridgeY;
                    b.primaryTargetTag = bridgeTag;
                } else if (upgBeatsBait) {
                    b.primaryTargetX = bestUpgX;
                    b.primaryTargetY = bestUpgY;
                    b.primaryTargetTag = "UPGRADE #1";
                } else if (bestBaitX >= 0) {
                    b.primaryTargetX = bestBaitX;
                    b.primaryTargetY = bestBaitY;
                    b.primaryTargetTag = "BAIT #1";
                }
                break;
            }
            case RoomRole::RewardLeaf: {
                const bool upgBeatsBait = (bestUpgX >= 0) &&
                    !(wantEndX8 && bestBaitX == 8 && !bestUpgShieldsTip) &&
                    !(needMoreBait && bestBaitX >= 0 && bestUpgY != 3 && bestUpgY != 5 && !bestUpgShieldsTip);
                if (canOneStepRoomBridge) {
                    b.primaryTargetX = bestBridgeX;
                    b.primaryTargetY = bestBridgeY;
                    b.primaryTargetTag = bridgeTag;
                } else if (upgBeatsBait) {
                    b.primaryTargetX = bestUpgX;
                    b.primaryTargetY = bestUpgY;
                    b.primaryTargetTag = "UPGRADE #1";
                } else if (bestBaitX >= 0) {
                    b.primaryTargetX = bestBaitX;
                    b.primaryTargetY = bestBaitY;
                    b.primaryTargetTag = "LEAF #1";
                }
                break;
            }
            case RoomRole::AvoidSpine:
                if (canOneStepRoomBridge) {
                    b.primaryTargetX = bestBridgeX;
                    b.primaryTargetY = bestBridgeY;
                    b.primaryTargetTag = bridgeTag;
                } else if (bestUpgX >= 0) {
                    b.primaryTargetX = bestUpgX;
                    b.primaryTargetY = bestUpgY;
                    b.primaryTargetTag = "UPGRADE #1";
                } else if ((!canRunNow || needEndOfPathBait || needMoreBait) && bestBaitX >= 0) {
                    b.primaryTargetX = bestBaitX;
                    b.primaryTargetY = bestBaitY;
                    b.primaryTargetTag = "BAIT #1";
                }
                break;
            default:
                if (canOneStepRoomBridge) {
                    b.primaryTargetX = bestBridgeX;
                    b.primaryTargetY = bestBridgeY;
                    b.primaryTargetTag = bridgeTag;
                } else if (bestBaitX >= 0) {
                    b.primaryTargetX = bestBaitX;
                    b.primaryTargetY = bestBaitY;
                    b.primaryTargetTag = "BAIT #1";
                }
                break;
        }
    }

    // 6. Populate short per-card Atziri Rush advice
    for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
        auto& card = b.cards[i];
        const bool isPick = (b.selectedCardIdx < 0 && i == b.bestCardIdx);
        switch (card.role) {
            case RoomRole::Path: {
                const std::string dmTag = (card.doorMask != 0) ? (" [" + FormatDoorMask(card.doorMask) + "]") : "";
                if (!b.spineComplete && b.firstSpineGapX >= 0) {
                    if (card.doorMask != 0 && !cardDoorsFitCell(card.doorMask, b.firstSpineGapX, 4)) {
                        card.advice = "NO FIT" + dmTag;
                    } else {
                        card.advice = (isPick ? ("PICK #1 -> (" + std::to_string(b.firstSpineGapX) + ",4)") : "SPINE y=4") + dmTag;
                    }
                } else if (b.bridgeableTargetCount > 0) {
                    bool fitsAnyBr = (card.doorMask == 0);
                    for (int x = 0; x < 9 && !fitsAnyBr; ++x)
                        for (int y = 0; y < 9; ++y)
                            if (!b.cells[x][y].occupied && bestBridgeSteps[x][y] < 999 && cardDoorsFitCell(card.doorMask, x, y)) {
                                fitsAnyBr = true; break;
                            }
                    if (!fitsAnyBr) {
                        if (isPick && b.primaryTargetX >= 0) card.advice = "PICK #1 -> BAIT" + dmTag;
                        else if (i == b.selectedCardIdx && b.primaryTargetTag == "BAIT #1") card.advice = "BAIT" + dmTag;
                        else card.advice = "NO FIT" + dmTag;
                    } else if (bestBridgeX >= 0) {
                        card.advice = (bestBridgeIsRoyalWin
                            ? (isPick ? "PICK #1 -> ROYAL BRIDGE" : "ROYAL BRIDGE")
                            : (isPick ? "PICK #1 -> BRIDGE" : "BRIDGE")) + dmTag;
                    } else {
                        card.advice = (isPick ? "PICK #1 -> BRIDGE" : "BRIDGE") + dmTag;
                    }
                } else {
                    card.advice = (isPick ? "PICK #1 -> BAIT" : "Connector") + dmTag;
                }
                break;
            }
            case RoomRole::RoyalAccess:
                card.advice = isPick ? "PICK #1 -> High-x flank" : "Flank off y=4";
                break;
            case RoomRole::Fodder:
                card.advice = isPick ? "PICK #1 -> BAIT / Upg" : "BAIT / Upg";
                break;
            case RoomRole::AvoidSpine:
                if (needEndOfPathBait || needMoreBait || (b.bridgeableTargetCount > 0 && bestBridgeDist == 1)) {
                    card.advice = isPick ? "PICK #1 -> OFF-SPINE BAIT" : "OFF-SPINE BAIT";
                } else {
                    card.advice = canRunNow ? "SKIP (Junk)" : "AVOID y=4!";
                }
                break;
            case RoomRole::ActionSacrifice:
                card.advice = "Destroy 1 leaf";
                break;
            case RoomRole::RewardLeaf:
                if (LookupRoomInfo(card.name).family == RoomFamily::ForestBiome) {
                    card.advice = "Hold for Atziri";
                } else {
                    card.advice = isPick ? "PICK #1 -> Leaf / Upg" : "Leaf off y=4";
                }
                break;
            default:
                card.advice = isPick ? "PICK #1" : "Flank";
                break;
        }
    }

    // 7. Build 1-line actionable phase header
    if (b.readyToRun) {
        if (!b.cards.empty()) {
            b.phaseBanner = b.hasPuhuarte && !b.spineComplete
                ? ("SPINE " + std::to_string(b.spineOccupied) + "/9 — Use Puhuarte reroll or Skip & RUN TEMPLE")
                : ("SPINE " + std::to_string(b.spineOccupied) + "/9 — READY: Skip remaining & RUN TEMPLE");
        } else {
            b.phaseBanner = b.spineComplete
                ? "SPINE 9/9 — READY TO RUN TEMPLE"
                : ("SPINE " + std::to_string(b.spineOccupied) + "/9 — READY TO RUN TEMPLE");
        }
    } else if (b.selectedCardIdx >= 0 && b.selectedCardIdx < static_cast<int>(b.cards.size())) {
        const auto& sc = b.cards[b.selectedCardIdx];
        if (b.primaryTargetX >= 0) {
            const char* verb = (sc.role == RoomRole::ActionSacrifice) ? "SACRIFICE " : "PLACE ";
            b.phaseBanner = std::string(verb) + sc.name + " -> " + b.primaryTargetTag +
                            " (" + std::to_string(b.primaryTargetX) + "," + std::to_string(b.primaryTargetY) + ")";
        } else if (sc.role == RoomRole::ActionSacrifice) {
            b.phaseBanner = "SKIP Sacrifice Room (Only Spine/Valuable) — Click another card or RUN TEMPLE";
        } else if (sc.role == RoomRole::AvoidSpine && canRunNow) {
            b.phaseBanner = "SKIP " + sc.name + " (Junk) — Click RUN TEMPLE";
        } else if (b.primaryTargetTag == "WRONG SHAPE MULTI") {
            b.phaseBanner = "WRONG PATH SHAPE -> Try another Path card in hand";
        } else if (b.primaryTargetTag == "WRONG SHAPE") {
            b.phaseBanner = "WRONG PATH SHAPE -> Skip Path (use another room or RUN TEMPLE)";
        } else if (b.hasCanPlaceData) {
            b.phaseBanner = "NO GOOD SPOT for " + sc.name + " — Pick another card or RUN TEMPLE";
        } else {
            b.phaseBanner = "PLACE " + sc.name + " off-spine (avoid y=4)";
        }
    } else if (b.selectedMedallionIdx >= 0 && b.selectedMedallionIdx < static_cast<int>(b.medallions.size())) {
        const auto& sm = b.medallions[b.selectedMedallionIdx];
        const std::string label = sm.targetRoom.empty() ? sm.learnedName : sm.targetRoom;
        if (b.primaryTargetX >= 0) {
            b.phaseBanner = "PLACE Medallion " + label + " -> " + b.primaryTargetTag +
                            " (" + std::to_string(b.primaryTargetX) + "," + std::to_string(b.primaryTargetY) + ")";
        } else {
            b.phaseBanner = "USE Medallion " + label + " on highlighted tile";
        }
    } else if (b.bestMedallionIdx >= 0 && b.bestMedallionIdx < static_cast<int>(b.medallions.size()) && b.bestCardIdx < 0) {
        const auto& bm = b.medallions[b.bestMedallionIdx];
        if (b.bestMedallionTag == "REROLL #1") {
            b.phaseBanner = canRunNow
                ? ("SPINE " + std::to_string(b.spineOccupied) + "/9 -> REROLL (Puhuarte) or RUN TEMPLE")
                : ("SPINE " + std::to_string(b.spineOccupied) + "/9 -> Click Puhuarte to REROLL hand");
        } else if (b.bestMedallionTag == "USE NOW") {
            b.phaseBanner = "USE Medallion " + bm.learnedName + " (free value, frees slot)";
        } else if (b.bestMedallionTag == "BURN SLOT" && b.primaryTargetX >= 0) {
            b.phaseBanner = "BURN " + bm.learnedName + " (free slot) -> (" +
                            std::to_string(b.primaryTargetX) + "," + std::to_string(b.primaryTargetY) + ")";
        } else if (b.bestMedallionTag == "LOCK #1" && b.primaryTargetX >= 0) {
            b.phaseBanner = "LOCK Spine (" + std::to_string(b.primaryTargetX) + "," +
                            std::to_string(b.primaryTargetY) + ") with Juatalotli before RUN TEMPLE";
        } else if (b.primaryTargetX >= 0) {
            b.phaseBanner = "USE Medallion " + bm.learnedName + " -> (" +
                            std::to_string(b.primaryTargetX) + "," + std::to_string(b.primaryTargetY) + ")";
        } else {
            b.phaseBanner = "USE Medallion " + bm.learnedName;
        }
    } else if (b.bestCardIdx >= 0 && b.bestCardIdx < static_cast<int>(b.cards.size())) {
        const auto& bc = b.cards[b.bestCardIdx];
        if (!b.spineComplete && bc.role != RoomRole::Path) {
            b.phaseBanner = b.hasPuhuarte
                ? ("SPINE " + std::to_string(b.spineOccupied) + "/9 — No Path: Pick " + bc.name + " bait or Puhuarte reroll")
                : ("SPINE " + std::to_string(b.spineOccupied) + "/9 — No Path: Pick " + bc.name + " for flank bait");
        } else if (b.primaryTargetX >= 0) {
            b.phaseBanner = "SPINE " + std::to_string(b.spineOccupied) + "/9 -> Pick " + bc.name +
                            ", click (" + std::to_string(b.primaryTargetX) + "," + std::to_string(b.primaryTargetY) + ")";
        } else {
            b.phaseBanner = "SPINE " + std::to_string(b.spineOccupied) + "/9 -> Pick " + bc.name;
        }
    }
}

inline BoardSnapshot MakeSnapshot(const ConsoleBoard& b, const std::string& utcIso) {
    BoardSnapshot s;
    s.utc = utcIso;
    s.valid = b.open && b.occupiedCount >= 1;
    s.occupiedCount = b.occupiedCount;
    s.connectedCount = b.connectedCount;
    s.spineCount = b.spineOccupied;
    s.atziriConnected = b.spineComplete;
    s.runTempleReady = LowerAscii(b.actionText).find("run temple") != std::string::npos;
    for (int x = 0; x < 9; ++x) {
        for (int y = 0; y < 9; ++y) {
            const auto& c = b.cells[x][y];
            s.occ[x][y]    = c.occupied;
            s.leaf[x][y]   = c.isLeaf;
            s.bridge[x][y] = c.isBridge;
            s.names[x][y]  = c.roomName;
            s.tiers[x][y]  = c.roomTier;
        }
    }
    return s;
}

inline void SavePreRunSnapshot(const std::filesystem::path& dataDir, const BoardSnapshot& s) {
    if (!s.valid) return;
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    std::ofstream out(dataDir / "last_pre_run_board.json", std::ios::trunc);
    if (!out.is_open()) return;
    out << "{\n  \"utc\": \"" << EscapeJson(s.utc) << "\",\n"
        << "  \"occupiedCount\": " << s.occupiedCount << ",\n"
        << "  \"connectedCount\": " << s.connectedCount << ",\n"
        << "  \"spineCount\": " << s.spineCount << ",\n"
        << "  \"occupiedCells\": [";
    bool first = true;
    for (int x = 0; x < 9; ++x) {
        for (int y = 0; y < 9; ++y) {
            if (!s.occ[x][y]) continue;
            if (!first) out << ", ";
            first = false;
            out << "{\"x\":" << x << ",\"y\":" << y
                << ",\"leaf\":" << (s.leaf[x][y] ? 1 : 0)
                << ",\"bridge\":" << (s.bridge[x][y] ? 1 : 0)
                << ",\"tier\":" << s.tiers[x][y]
                << ",\"name\":\"" << EscapeJson(s.names[x][y]) << "\"}";
        }
    }
    out << "]\n}\n";
}

inline BoardSnapshot LoadPreRunSnapshot(const std::filesystem::path& dataDir) {
    BoardSnapshot s;
    std::ifstream in(dataDir / "last_pre_run_board.json");
    if (!in.is_open()) return s;
    const std::string c((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    auto readStr = [&](const char* key) -> std::string {
        const size_t k = c.find(std::string("\"") + key + "\": \"");
        if (k == std::string::npos) return "";
        std::string val;
        for (size_t i = k + std::strlen(key) + 5; i < c.size() && c[i] != '"'; ++i) {
            if (c[i] == '\\' && i + 1 < c.size()) ++i;
            val.push_back(c[i]);
        }
        return val;
    };
    auto readInt = [&](const char* key) -> int {
        const size_t k = c.find(std::string("\"") + key + "\":");
        if (k == std::string::npos) return 0;
        return std::atoi(c.c_str() + k + std::strlen(key) + 3);
    };

    s.utc = readStr("utc");
    s.occupiedCount = readInt("occupiedCount");
    s.connectedCount = readInt("connectedCount");
    s.spineCount = readInt("spineCount");

    size_t pos = 0;
    int parsedCells = 0;
    while ((pos = c.find("{\"x\":", pos)) != std::string::npos) {
        const size_t end = c.find('}', pos);
        if (end == std::string::npos) break;
        const std::string sub = c.substr(pos, end - pos + 1);
        int x = -1, y = -1, leaf = 0, br = 0, tier = 0;
        if (std::sscanf(sub.c_str(), "{\"x\":%d,\"y\":%d,\"leaf\":%d,\"bridge\":%d,\"tier\":%d",
                        &x, &y, &leaf, &br, &tier) >= 2 &&
            x >= 0 && x < 9 && y >= 0 && y < 9) {
            s.occ[x][y] = true;
            s.leaf[x][y] = (leaf != 0);
            s.bridge[x][y] = (br != 0);
            s.tiers[x][y] = tier;
            const size_t nk = sub.find("\"name\":\"");
            if (nk != std::string::npos) {
                std::string val;
                for (size_t i = nk + 8; i < sub.size() && sub[i] != '"'; ++i) {
                    if (sub[i] == '\\' && i + 1 < sub.size()) ++i;
                    val.push_back(sub[i]);
                }
                s.names[x][y] = val;
            }
            ++parsedCells;
        }
        pos = end + 1;
    }
    if (parsedCells > 0) {
        s.occupiedCount = parsedCells;
        s.valid = true;
    }
    return s;
}

// Appends empirical collapse/destabilisation diff between pre-run and post-run 9x9 boards.
inline int AppendCollapseDiffJsonl(const std::filesystem::path& dataDir,
                                   const BoardSnapshot& before,
                                   const BoardSnapshot& after,
                                   int lastTempleLevel,
                                   const std::string& lastTempleAreaId) {
    if (!before.valid || !after.valid) return 0;
    int deletedCount = 0;
    int survivedCount = 0;
    int addedCount = 0;

    std::ostringstream deletedJson, survivedJson, addedJson;
    for (int x = 0; x < 9; ++x) {
        for (int y = 0; y < 9; ++y) {
            if (before.occ[x][y] && !after.occ[x][y]) {
                if (deletedCount++ > 0) deletedJson << ",";
                deletedJson << "{\"x\":" << x << ",\"y\":" << y
                            << ",\"wasSpine\":" << (y == 4 ? "true" : "false")
                            << ",\"wasLeaf\":" << (before.leaf[x][y] ? "true" : "false")
                            << ",\"wasBridge\":" << (before.bridge[x][y] ? "true" : "false")
                            << ",\"name\":\"" << EscapeJson(before.names[x][y]) << "\""
                            << ",\"tier\":" << before.tiers[x][y] << "}";
            } else if (before.occ[x][y] && after.occ[x][y]) {
                if (survivedCount++ > 0) survivedJson << ",";
                survivedJson << "[" << x << "," << y << "]";
            } else if (!before.occ[x][y] && after.occ[x][y]) {
                if (addedCount++ > 0) addedJson << ",";
                addedJson << "[" << x << "," << y << "]";
            }
        }
    }
    if (deletedCount == 0 && addedCount == 0) return 0;

    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    std::ofstream out(dataDir / "board_diffs.jsonl", std::ios::app);
    if (!out.is_open()) return 0;

    out << "{\"utc\":\"" << EscapeJson(after.utc)
        << "\",\"preUtc\":\"" << EscapeJson(before.utc)
        << "\",\"templeAreaId\":\"" << EscapeJson(lastTempleAreaId)
        << "\",\"templeLevel\":" << lastTempleLevel
        << ",\"nBefore\":" << before.occupiedCount
        << ",\"nAfter\":" << after.occupiedCount
        << ",\"nDeleted\":" << deletedCount
        << ",\"nSurvived\":" << survivedCount
        << ",\"nSpawned\":" << addedCount
        << ",\"spineBefore\":" << before.spineCount
        << ",\"spineAfter\":" << after.spineCount
        << ",\"deleted\":[" << deletedJson.str() << "]"
        << ",\"survived\":[" << survivedJson.str() << "]"
        << ",\"spawned\":[" << addedJson.str() << "]}\n";
    return deletedCount;
}

inline const char* TargetModeToStr(TargetMode m) {
    switch (m) {
        case TargetMode::EmptyCell:    return "EmptyCell";
        case TargetMode::OccupiedCell: return "OccupiedCell";
        case TargetMode::Global:       return "Global";
        default:                       return "None";
    }
}

inline const char* RoomRoleToStr(RoomRole r) {
    switch (r) {
        case RoomRole::Path:            return "Path";
        case RoomRole::Fodder:          return "Fodder";
        case RoomRole::AvoidSpine:      return "AvoidSpine";
        case RoomRole::RewardLeaf:      return "RewardLeaf";
        case RoomRole::RoyalAccess:     return "RoyalAccess";
        case RoomRole::ActionSacrifice: return "ActionSacrifice";
        default:                        return "Unknown";
    }
}

// Compact ~35-line human-readable snapshot of board state + exact Advisor decision.
inline std::string FormatAdvisorSnapshotText(const ConsoleBoard& b, const std::string& utcIso) {
    std::ostringstream out;
    out << "=== VaalTemple Advisor Snapshot (v0.6.2) | " << utcIso << " ===\n";
    out << "Mode: " << (b.isArchitectConsole ? "ARCHITECT" : "HUB")
        << " | Action: \"" << b.actionText << "\""
        << " | Crystals: " << b.crystalsText
        << " | Meds: " << b.medallionsCur << "/" << b.medallionsMax << "\n";
    out << "Spine: " << b.spineOccupied << "/9 (complete=" << (b.spineComplete ? 1 : 0)
        << ", gap=" << b.firstSpineGapX << ")"
        << " | Occ: " << b.occupiedCount
        << " | Conn: " << b.connectedCount
        << " | Disc: " << b.disconnectedCount
        << " | Leaves: " << b.leafBufferCount
        << " | Bridgeable: " << b.bridgeableTargetCount << "\n";
    out << "Banner: " << b.phaseBanner << "\n";
    out << "Decision: readyToRun=" << (b.readyToRun ? 1 : 0)
        << " | bestCard=" << b.bestCardIdx;
    if (b.bestCardIdx >= 0 && b.bestCardIdx < static_cast<int>(b.cards.size())) {
        out << " (\"" << b.cards[b.bestCardIdx].name << "\")";
    }
    out << " | selCard=" << b.selectedCardIdx
        << " | bestMed=" << b.bestMedallionIdx;
    if (!b.bestMedallionTag.empty()) out << " [" << b.bestMedallionTag << "]";
    out << " | selMed=" << b.selectedMedallionIdx << "\n";
    out << "Primary: ";
    if (b.primaryTargetX >= 0) {
        out << "(" << b.primaryTargetX << "," << b.primaryTargetY << ") [" << b.primaryTargetTag << "]";
    } else {
        out << "none";
    }
    out << " | mode=" << TargetModeToStr(b.activeTargetMode)
        << " | canPlaceData=" << (b.hasCanPlaceData ? 1 : 0)
        << " | doorMasks=" << (b.hasDoorMasks ? 1 : 0) << "\n\n";

    out << "Board (x=0..8 L->R, y=0..8 T->B; #=Primary, *=canPlace, K=Royal, P=Path, R=Room, E=Ent, .=Empty):\n";
    out << "    0 1 2 3 4 5 6 7 8\n";
    for (int y = 0; y < 9; ++y) {
        out << "y" << y << ":";
        for (int x = 0; x < 9; ++x) {
            const auto& c = b.cells[x][y];
            char ch = '.';
            if (x == b.primaryTargetX && y == b.primaryTargetY) ch = '#';
            else if (x == 0 && y == 4) ch = 'E';
            else if (c.occupied) {
                if (IsRoyalAccessCell(c)) ch = 'K';
                else if (c.isPathTile || c.roomTypeId == 0x01u) ch = 'P';
                else ch = 'R';
            } else if (c.canPlace) {
                ch = '*';
            }
            out << ' ' << ch;
        }
        if (y == 4) out << "  [Atziri: conn=" << (b.atziriCell.inEntranceComp ? 1 : 0) << "]";
        out << "\n";
    }

    out << "\nCards (" << b.cards.size() << "):\n";
    for (int i = 0; i < static_cast<int>(b.cards.size()); ++i) {
        const auto& c = b.cards[i];
        out << "  [" << i << "] " << c.name;
        if (c.doorMask != 0) out << " [" << FormatDoorMask(c.doorMask) << "]";
        out << " (" << RoomRoleToStr(c.role) << ") -> " << c.advice;
        if (c.selected) out << "  [SELECTED]";
        if (i == b.bestCardIdx) out << "  <-- BEST";
        out << "\n";
    }
    if (!b.medallions.empty()) {
        out << "Medallions (" << b.medallions.size() << "):\n";
        for (int i = 0; i < static_cast<int>(b.medallions.size()); ++i) {
            const auto& m = b.medallions[i];
            out << "  [" << i << "] " << (m.learnedName.empty() ? "(unknown)" : m.learnedName);
            if (!m.targetRoom.empty()) out << " (target=\"" << m.targetRoom << "\")";
            if (m.selected) out << " [SELECTED]";
            if (i == b.bestMedallionIdx) out << " <-- " << b.bestMedallionTag;
            out << "\n";
        }
    }
    out << "Occupied (" << b.occupiedCount << "):\n";
    for (int y = 0; y < 9; ++y) {
        for (int x = 0; x < 9; ++x) {
            const auto& c = b.cells[x][y];
            if (!c.occupied) continue;
            char idBuf[8];
            std::snprintf(idBuf, sizeof(idBuf), "0x%02x", static_cast<unsigned>(c.roomTypeId));
            out << "  (" << x << "," << y << ") id=" << idBuf
                << " d=" << FormatDoorMask(c.doorMask)
                << " cp=" << (c.canPlace ? 1 : 0)
                << " conn=" << (c.inEntranceComp ? 1 : 0);
            if (c.isLeaf) out << " LEAF";
            if (c.isBridge) out << " BR";
            if (c.isLocked) out << " LOCKED";
            if (c.isFixedDoors) out << " FX";
            if (c.isDisconnectedTarget) out << " DISC";
            if (!c.roomName.empty()) {
                out << " \"" << c.roomName << "\"";
                if (c.roomTier > 0) out << " T" << c.roomTier;
            }
            out << "\n";
        }
    }
    return out.str();
}

// Replayable JSON snapshot of ConsoleBoard inputs for `self_check.exe --replay <file.json>`.
inline bool SaveAdvisorSnapshotJson(const std::filesystem::path& path, const ConsoleBoard& b, const std::string& utcIso) {
    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) return false;
    out << "{\n";
    out << "  \"utc\": \"" << EscapeJson(utcIso) << "\",\n";
    out << "  \"isArchitectConsole\": " << (b.isArchitectConsole ? "true" : "false") << ",\n";
    out << "  \"hasCanPlaceData\": " << (b.hasCanPlaceData ? "true" : "false") << ",\n";
    out << "  \"hasDoorMasks\": " << (b.hasDoorMasks ? "true" : "false") << ",\n";
    out << "  \"selectedCardIdx\": " << b.selectedCardIdx << ",\n";
    out << "  \"selectedMedallionIdx\": " << b.selectedMedallionIdx << ",\n";
    out << "  \"medallionsCur\": " << b.medallionsCur << ",\n";
    out << "  \"medallionsMax\": " << b.medallionsMax << ",\n";
    out << "  \"atziriOccupied\": " << (b.atziriCell.occupied ? "true" : "false") << ",\n";
    out << "  \"actionText\": \"" << EscapeJson(b.actionText) << "\",\n";
    out << "  \"crystalsText\": \"" << EscapeJson(b.crystalsText) << "\",\n";

    out << "  \"cards\": [\n";
    for (size_t i = 0; i < b.cards.size(); ++i) {
        const auto& c = b.cards[i];
        out << "    {\"index\":" << i
            << ",\"name\":\"" << EscapeJson(c.name) << "\""
            << ",\"dm\":" << static_cast<int>(c.doorMask)
            << ",\"selected\":" << (c.selected ? "true" : "false") << "}"
            << (i + 1 < b.cards.size() ? "," : "") << "\n";
    }
    out << "  ],\n";

    out << "  \"medallions\": [\n";
    for (size_t i = 0; i < b.medallions.size(); ++i) {
        const auto& m = b.medallions[i];
        out << "    {\"index\":" << i
            << ",\"name\":\"" << EscapeJson(m.learnedName) << "\""
            << ",\"target\":\"" << EscapeJson(m.targetRoom) << "\""
            << ",\"selected\":" << (m.selected ? "true" : "false") << "}"
            << (i + 1 < b.medallions.size() ? "," : "") << "\n";
    }
    out << "  ],\n";

    out << "  \"cells\": [\n";
    bool firstCell = true;
    for (int y = 0; y < 9; ++y) {
        for (int x = 0; x < 9; ++x) {
            const auto& c = b.cells[x][y];
            if (!c.occupied && !c.canPlace && c.roomTypeId == 0 && c.doorMask == 0 && c.roomName.empty()) continue;
            if (!firstCell) out << ",\n";
            firstCell = false;
            out << "    {\"x\":" << x << ",\"y\":" << y
                << ",\"occ\":" << (c.occupied ? 1 : 0)
                << ",\"cp\":" << (c.canPlace ? 1 : 0)
                << ",\"id\":" << static_cast<int>(c.roomTypeId)
                << ",\"dm\":" << static_cast<int>(c.doorMask)
                << ",\"lk\":" << (c.isLocked ? 1 : 0)
                << ",\"fx\":" << (c.isFixedDoors ? 1 : 0)
                << ",\"path\":" << (c.isPathTile ? 1 : 0)
                << ",\"tier\":" << c.roomTier
                << ",\"name\":\"" << EscapeJson(c.roomName) << "\"}";
        }
    }
    out << "\n  ]\n}\n";
    return true;
}

inline bool LoadAdvisorSnapshotJson(const std::filesystem::path& path, ConsoleBoard& out) {
    std::ifstream in(path);
    if (!in.is_open()) return false;
    const std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    out = ConsoleBoard{};
    out.open = true;

    auto readBool = [&](const std::string& src, const char* key, bool fb) -> bool {
        const size_t p = src.find(std::string("\"") + key + "\"");
        if (p == std::string::npos) return fb;
        const size_t col = src.find(':', p);
        if (col == std::string::npos) return fb;
        const size_t t = src.find("true", col);
        const size_t f = src.find("false", col);
        if (t != std::string::npos && (f == std::string::npos || t < f)) return true;
        if (f != std::string::npos) return false;
        return fb;
    };
    auto readInt = [&](const std::string& src, const char* key, int fb) -> int {
        const size_t p = src.find(std::string("\"") + key + "\"");
        if (p == std::string::npos) return fb;
        const size_t col = src.find(':', p);
        if (col == std::string::npos) return fb;
        return std::atoi(src.c_str() + col + 1);
    };
    auto readStr = [&](const std::string& src, const char* key) -> std::string {
        const size_t p = src.find(std::string("\"") + key + "\"");
        if (p == std::string::npos) return "";
        const size_t col = src.find(':', p);
        const size_t q1 = (col != std::string::npos) ? src.find('"', col + 1) : std::string::npos;
        if (q1 == std::string::npos) return "";
        std::string val;
        for (size_t i = q1 + 1; i < src.size() && src[i] != '"'; ++i) {
            if (src[i] == '\\' && i + 1 < src.size()) ++i;
            val.push_back(src[i]);
        }
        return val;
    };

    out.isArchitectConsole   = readBool(content, "isArchitectConsole", false);
    out.hasCanPlaceData      = readBool(content, "hasCanPlaceData", false);
    out.hasDoorMasks         = readBool(content, "hasDoorMasks", false);
    out.selectedCardIdx      = readInt(content, "selectedCardIdx", -1);
    out.selectedMedallionIdx = readInt(content, "selectedMedallionIdx", -1);
    out.medallionsCur        = readInt(content, "medallionsCur", 0);
    out.medallionsMax        = readInt(content, "medallionsMax", 0);
    out.atziriCell.occupied  = readBool(content, "atziriOccupied", true);
    out.actionText           = readStr(content, "actionText");
    out.crystalsText         = readStr(content, "crystalsText");

    auto parseArrayObjects = [&](const char* arrayKey, auto&& fn) {
        const size_t ap = content.find(std::string("\"") + arrayKey + "\"");
        if (ap == std::string::npos) return;
        const size_t lb = content.find('[', ap);
        const size_t rb = (lb != std::string::npos) ? content.find(']', lb) : std::string::npos;
        if (lb == std::string::npos || rb == std::string::npos) return;
        size_t pos = lb;
        while ((pos = content.find('{', pos)) != std::string::npos && pos < rb) {
            const size_t end = content.find('}', pos);
            if (end == std::string::npos || end > rb) break;
            fn(content.substr(pos, end - pos + 1));
            pos = end + 1;
        }
    };

    parseArrayObjects("cards", [&](const std::string& obj) {
        HandCard hc;
        hc.index = static_cast<int>(out.cards.size());
        hc.name = readStr(obj, "name");
        hc.doorMask = static_cast<uint8_t>(readInt(obj, "dm", 0) & 0x0F);
        hc.selected = readBool(obj, "selected", false);
        out.cards.push_back(std::move(hc));
    });
    parseArrayObjects("medallions", [&](const std::string& obj) {
        MedallionSlot ms;
        ms.index = static_cast<int>(out.medallions.size());
        ms.learnedName = readStr(obj, "name");
        ms.targetRoom = readStr(obj, "target");
        ms.selected = readBool(obj, "selected", false);
        out.medallions.push_back(std::move(ms));
    });
    parseArrayObjects("cells", [&](const std::string& obj) {
        const int x = readInt(obj, "x", -1);
        const int y = readInt(obj, "y", -1);
        if (x < 0 || x >= 9 || y < 0 || y >= 9) return;
        auto& c = out.cells[x][y];
        c.gx = x; c.gy = y;
        c.occupied   = readInt(obj, "occ", 0) != 0;
        c.canPlace   = readInt(obj, "cp", 0) != 0;
        c.roomTypeId = static_cast<uint8_t>(readInt(obj, "id", 0) & 0xFF);
        c.doorMask   = static_cast<uint8_t>(readInt(obj, "dm", 0) & 0x0F);
        c.isLocked     = readInt(obj, "lk", 0) != 0;
        c.isFixedDoors = readInt(obj, "fx", 0) != 0;
        c.isPathTile   = readInt(obj, "path", 0) != 0;
        c.roomTier     = readInt(obj, "tier", 0);
        c.roomName     = readStr(obj, "name");
        if (c.roomName.empty() && c.roomTypeId != 0) {
            static const RoomIdMap kDefaultRoomIds{};
            if (!kDefaultRoomIds.names[c.roomTypeId].empty()) c.roomName = kDefaultRoomIds.names[c.roomTypeId];
        }
    });
    return true;
}

inline void SaveAdvisorSnapshotFiles(const std::filesystem::path& dataDir, const std::string& stamp,
                                     const std::string& utcIso, const ConsoleBoard& b) {
    std::error_code ec;
    std::filesystem::create_directories(dataDir, ec);
    const std::string txt = FormatAdvisorSnapshotText(b, utcIso);
    for (const auto& p : { dataDir / "latest_snapshot.txt", dataDir / ("snapshot_" + stamp + ".txt") }) {
        std::ofstream out(p, std::ios::trunc);
        if (out.is_open()) out << txt;
    }
    SaveAdvisorSnapshotJson(dataDir / "latest_snapshot.json", b, utcIso);
    SaveAdvisorSnapshotJson(dataDir / ("snapshot_" + stamp + ".json"), b, utcIso);
}

// Draws an isometric diamond inscribed inside the cell's 103x89 screen rect (100% click-through).
inline void DrawIsoCellDiamond(ImDrawList* dl, float rx, float ry, float rw, float rh,
                               ImU32 fillCol, ImU32 borderCol, float thickness = 2.0f,
                               float scale = 0.88f, const char* label = nullptr, ImU32 textCol = 0) {
    const float cx = rx + rw * 0.5f;
    const float cy = ry + rh * 0.5f;
    const float hw = rw * 0.5f * scale;
    const float hh = rh * 0.5f * scale;

    const ImVec2 top(cx, cy - hh);
    const ImVec2 right(cx + hw, cy);
    const ImVec2 bot(cx, cy + hh);
    const ImVec2 left(cx - hw, cy);

    if ((fillCol >> 24) != 0) {
        dl->AddQuadFilled(top, right, bot, left, fillCol);
    }
    if ((borderCol >> 24) != 0) {
        dl->AddQuad(top, right, bot, left, borderCol, thickness);
    }
    if (label && label[0] != '\0') {
        const ImVec2 tsz = ImGui::CalcTextSize(label);
        const ImVec2 tp(cx - tsz.x * 0.5f, cy - tsz.y * 0.5f);
        dl->AddRectFilled(ImVec2(tp.x - 3.f, tp.y - 1.f),
                          ImVec2(tp.x + tsz.x + 3.f, tp.y + tsz.y + 1.f),
                          IM_COL32(10, 12, 16, 205), 3.0f);
        dl->AddText(tp, textCol ? textCol : borderCol, label);
    }
}

} // namespace VaalTemple
