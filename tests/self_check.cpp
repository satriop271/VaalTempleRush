// Self-check for VaalTemple v0.2.1: AnalyzeBoard, symmetric upgrades, State 0 guard,
// dynamic descending-x bait, spine<9 bridge suppression, and persistence round-trip.
#include "../src/VaalTempleAdvisor.h"
#include <cassert>
#include <cstring>
#include <filesystem>
#include <iostream>

int main(int argc, char** argv) {
    if (argc >= 3 && std::strcmp(argv[1], "--replay") == 0) {
        VaalTemple::ConsoleBoard b{};
        if (!VaalTemple::LoadAdvisorSnapshotJson(argv[2], b)) {
            std::cerr << "REPLAY_ERROR: could not load " << argv[2] << "\n";
            return 2;
        }
        VaalTemple::AnalyzeBoard(b);
        std::cout << VaalTemple::FormatAdvisorSnapshotText(b, "REPLAY");
        return 0;
    }
    // 1. Live Round-2 board fixture (spine 9/9, actionText="run temple" with cards still in hand!)
    {
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.actionText = "run temple";
        b.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) b.cells[x][4].occupied = true;
        b.cells[1][5].occupied = true;
        b.cells[2][3].occupied = true;
        b.cells[3][7].occupied = true;
        b.cells[4][7].occupied = true;
        b.cells[6][2].occupied = true; // 1-step target via (6,3)
        b.cells[8][0].occupied = true; // 4-step target via (8,3)
        b.cards = { {0, 0, "Guardhouse"}, {1, 0, "Path"}, {2, 0, "Sealed Vault"} };

        VaalTemple::AnalyzeBoard(b);

        assert(!b.readyToRun); // MUST stay false while cards remain, even when actionText=="run temple"
        assert(b.occupiedCount == 15);
        assert(b.spineOccupied == 9 && b.spineComplete);
        assert(b.connectedCount == 11 && b.disconnectedCount == 4);
        assert(b.leafBufferCount == 2);
        assert(b.cells[1][5].isLeaf && b.cells[2][3].isLeaf);
        assert(b.cells[4][4].isBridge);
        assert(b.cells[1][3].hint == VaalTemple::EmptyHint::LoopTrap);
        assert(b.cells[2][5].hint == VaalTemple::EmptyHint::LoopTrap);
        assert(b.cells[6][3].hint == VaalTemple::EmptyHint::BridgeStep && b.cells[6][3].bridgeDist == 1);
        assert(b.cells[8][3].hint != VaalTemple::EmptyHint::BridgeStep); // (8,0) is y=0 edge room -> ignored per Maxroll!
        assert(b.bridgeableTargetCount == 2); // (6,2) + {(3,7),(4,7)} are interior <=2 steps; (8,0) ignored
        assert(b.bestCardIdx == 0); // v0.4.1: 1-step bridge (6,2) prefers Room (Guardhouse) over Path to avoid 4-way loops!
        assert(b.primaryTargetX == 6 && b.primaryTargetY == 3); // single #1 bridge target
        // When only 2-step bridge {(3,7),(4,7)} remains, Path MUST be picked #1!
        b.cells[6][2].occupied = false;
        VaalTemple::AnalyzeBoard(b);
        assert(b.bestCardIdx == 1); // Path recommended for 2-step bridge
        b.cells[6][2].occupied = true;
        VaalTemple::AnalyzeBoard(b);

        // Ground-truth canPlace gate: if Path is selected and ONLY (6,5) has canPlace=true (cannot bridge (6,3)),
        // never suggest (6,3); with <3 leaves and no other Path card, falls back cleanly to BAIT #1 (6,5)!
        b.selectedCardIdx = 1;
        b.hasCanPlaceData = true;
        b.cells[6][5].canPlace = true;
        VaalTemple::AnalyzeBoard(b);
        assert(b.cells[6][3].hint == VaalTemple::EmptyHint::None);
        assert(b.primaryTargetX == 6 && b.primaryTargetY == 5 && b.primaryTargetTag == "BAIT #1");
        b.hasCanPlaceData = false;
        b.cells[6][5].canPlace = false;

        // Select Guardhouse -> universal 1-step room-bridge connects (6,2) via (6,3) first!
        b.selectedCardIdx = 0;
        VaalTemple::AnalyzeBoard(b);
        assert(b.primaryTargetX == 6 && b.primaryTargetY == 3);
        assert(b.primaryTargetTag == "BRIDGE #1");
        // Without a 1-step target -> dynamic descending-x bait picks (8,3)
        b.cells[6][2].occupied = false;
        VaalTemple::AnalyzeBoard(b);
        assert(b.primaryTargetX == 8 && b.primaryTargetY == 3);
        assert(b.primaryTargetTag == "BAIT #1");
        b.cells[6][2].occupied = true;

        // Auto medallion texture mapping
        assert(VaalTemple::MapMedallionTexToName(".../MedallionPreventDeletionOfRoom.dds|0,0,8c,8c|0") == "Juatalotli");
        assert(VaalTemple::MapMedallionTexToName(".../MedallionBonusRoom.dds|0,0,8c,8c|0") == "Uromoti");
        assert(VaalTemple::MapMedallionTexToName(".../MedallionLevelUpRoom.dds|0,0,8c,8c|0") == "Quipolatl");

        // Empty hand -> State 0 READY TO RUN
        b.cards.clear();
        b.selectedCardIdx = -1;
        VaalTemple::AnalyzeBoard(b);
        assert(b.readyToRun);
    }

    // 2. Spine < 9 suppresses BRIDGE (Maxroll #2) and tests no-Path fallback + Puhuarte hint
    {
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.actionText = "place a room";
        for (int x = 0; x <= 4; ++x) b.cells[x][4].occupied = true;
        b.cells[2][2].occupied = true; // 1-step disconnected target from (2,4) via (2,3)
        b.cards = { {0, 0, "Depot"}, {1, 0, "Vault of Reverence"} };
        b.medallions = { {0, 0, false, false, false, 0, 0, 0, 0, "Puhuarte", ""} };

        VaalTemple::AnalyzeBoard(b);
        assert(!b.spineComplete && b.firstSpineGapX == 5);
        assert(b.cells[2][3].hint != VaalTemple::EmptyHint::BridgeStep); // suppressed while spine < 9
        assert(b.bestCardIdx == 1); // Vault of Reverence (high-value currency) beats Depot (Fodder)
        assert(b.bestMedallionIdx == 0 && b.bestMedallionTag == "REROLL #1"); // Puhuarte highlighted when 0 Path
        assert(b.primaryTargetX == 4 && b.primaryTargetY == 3); // highest-x legal flank on partial spine
        assert(b.hasPuhuarte && b.phaseBanner.find("Puhuarte") != std::string::npos);
    }

    // 2b. Exact 210509 user scenario: 8/9 spine, >=3 leaves, run temple active, only AvoidSpine left -> SKIP!
    {
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.actionText = "run temple";
        for (int x = 0; x < 8; ++x) b.cells[x][4].occupied = true;
        b.cells[1][3].occupied = true;
        b.cells[3][5].occupied = true;
        b.cells[5][3].occupied = true;
        b.cells[7][3].occupied = true;
        b.cards = { {0, 0, "Dynamo"}, {1, 0, "Commander's Chamber"} };

        VaalTemple::AnalyzeBoard(b);
        assert(b.readyToRun);
        assert(b.bestCardIdx == -1);
        assert(b.primaryTargetX == -1);
        assert(b.cards[0].advice == "SKIP (Junk)");
        assert(b.phaseBanner.find("Skip remaining") != std::string::npos);
        assert(VaalTemple::GetMedallionHint("Uromoti (Golem)") == "+Golem");
    }

    // 2c. Exact 211818 scenario: 9/9 spine, 5 leaves at x=1/5/7, (8,3)&(8,5) EMPTY, (8,0) edge ignored
    //     Hand has Altar of Sacrifice + Workshop -> MUST place end-of-path bait/currency at (8,3), NOT skip!
    {
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.actionText = "run temple";
        for (int x = 0; x < 9; ++x) b.cells[x][4].occupied = true;
        b.cells[1][3].occupied = true;
        b.cells[1][5].occupied = true; b.cells[1][6].occupied = true;
        b.cells[5][3].occupied = true; b.cells[5][5].occupied = true;
        b.cells[7][5].occupied = true; b.cells[7][6].occupied = true;
        b.cells[8][0].occupied = true; // y=0 edge room -> ignored
        b.cards = { {0, 0, "Spymaster's Study"}, {1, 0, "Surgeon's Ward"}, {2, 0, "Altar of Sacrifice"}, {3, 0, "Path"}, {4, 0, "Workshop"} };

        VaalTemple::AnalyzeBoard(b);
        assert(!b.readyToRun);
        assert(b.bestCardIdx == 0); // Spymaster's Study (high-value Lock Medallion source!)
        assert(b.primaryTargetX == 8 && b.primaryTargetY == 3); // end-of-path bait beside Atziri

        // Room-adding medallion Uromoti (Sealed Vault) treated like card when hand is only Dynamo
        b.cards = { {0, 0, "Dynamo"} };
        b.medallions = { {0, 0, false, false, false, 0, 0, 0, 0, "Uromoti (Sealed Vault)", "Sealed Vault"} };
        VaalTemple::AnalyzeBoard(b);
        assert(!b.readyToRun);
        assert(b.bestMedallionIdx == 0 && b.bestMedallionTag == "USE #1");
        assert(b.primaryTargetX == 8 && b.primaryTargetY == 3);

        // Puhuarte reroll highlighted when hand is only Dynamo and no room medallion
        b.medallions = { {0, 0, false, false, false, 0, 0, 0, 0, "Puhuarte", ""} };
        VaalTemple::AnalyzeBoard(b);
        assert(!b.readyToRun);
        assert(b.bestMedallionIdx == 0 && b.bestMedallionTag == "REROLL #1");
    }

    // 3. Canonical Room Registry: symmetric upgrades, conversions, T1-T3 names, and Sacrifice Room OccupiedCell targeting
    assert(VaalTemple::TriggersAdjacencyUpgrade("Spymaster's Study", "Hall of War"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Hall of War", "Spymaster's Study"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Workshop", "Bronzeworks"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Workshop", "Dynamo"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Bronzeworks", "Dynamo"));
    assert(!VaalTemple::TriggersAdjacencyUpgrade("Bronzeworks", "Thaumaturge's Laboratory"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Depot", "Chamber of Souls"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Depot", "Guardhouse"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Prosthetic Research", "Surgeon's Ward"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Prosthetic Research", "Guardhouse"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Crimson Hall", "Altar of Sacrifice"));
    assert(VaalTemple::TriggersAdjacencyUpgrade("Locus of Corruption", "Apex of Ascension"));
    assert(VaalTemple::IsHighValueCurrencyRoom("Chamber of Souls"));
    assert(VaalTemple::IsHighValueCurrencyRoom("Crimson Hall"));
    assert(VaalTemple::IsHighValueCurrencyRoom("Altar of Sacrifice"));
    assert(!VaalTemple::IsHighValueCurrencyRoom("Sacrifice Room"));
    assert(VaalTemple::LookupRoomInfo("Sacrifice Room").role == VaalTemple::RoomRole::ActionSacrifice);
    assert(VaalTemple::LookupRoomInfo("Sacrifice Room").targetMode == VaalTemple::TargetMode::OccupiedCell);

    // 3b. Sacrifice Room selects lowest-value non-spine leaf, NEVER y=4 spine or Altar of Sacrifice
    {
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.actionText = "run temple";
        for (int x = 0; x < 9; ++x) {
            b.cells[x][4].occupied = true;
            b.cells[x][4].isPathTile = (x > 0);
            b.cells[x][4].roomName = (x == 0) ? "Entrance" : "Path";
        }
        b.cells[1][3].occupied = true; b.cells[1][3].roomName = "Guardhouse"; b.cells[1][3].roomTier = 1;
        b.cells[8][3].occupied = true; b.cells[8][3].roomName = "Altar of Sacrifice"; b.cells[8][3].roomTier = 1;
        b.cards = { {0, 0, "Sacrifice Room"} };
        b.selectedCardIdx = 0;
        b.hasCanPlaceData = true; // 0 occupied cells have canPlace -> safe fallback still picks (1,3)!

        VaalTemple::AnalyzeBoard(b);
        assert(b.activeTargetMode == VaalTemple::TargetMode::OccupiedCell);
        assert(b.primaryTargetX == 1 && b.primaryTargetY == 3);
        assert(b.primaryTargetTag == "SACRIFICE #1");
    }

    // 3c. +0x507 4-way Door Bitmask BFS: (8,4) needs East door (0x02) to reach Atziri (9,4)!
    {
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.hasDoorMasks = true;
        b.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) {
            b.cells[x][4].occupied = true;
            b.cells[x][4].doorMask = (x == 0) ? 0x0F : 0x0A; // E+W straight spine
        }
        b.cells[8][4].doorMask = 0x0B; // N+E+W -> connects to Atziri!
        b.cells[8][3].occupied = true; b.cells[8][3].doorMask = 0x04; // S door -> connects to (8,4)
        VaalTemple::AnalyzeBoard(b);
        assert(b.atziriCell.inEntranceComp && b.spineComplete);
        assert(b.cells[8][3].inEntranceComp && b.cells[8][3].isLeaf);

        // Remove East door from (8,4) -> Atziri MUST become disconnected!
        b.cells[8][4].doorMask = 0x09; // N+W only (NO East door!)
        VaalTemple::AnalyzeBoard(b);
        assert(!b.atziriCell.inEntranceComp && !b.spineComplete);
    }

    // 3d. Architect Console Edge-Block Mode + MedallionRandomWaystoneModifier mapping
    {
        assert(VaalTemple::MapMedallionTexToName(".../MedallionRandomWaystoneModifier.dds|0,0,8c,8c|0") == "Estazunti");
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.isArchitectConsole = true;
        for (int x = 0; x < 9; ++x) b.cells[x][4].occupied = true;
        b.cards = { {0, 0, "Kishara's Vault"}, {1, 0, "Royal Access Chamber"}, {2, 0, "Tablet Research Vault"} };
        // Before clicking any card -> NEVER guess a board tile!
        VaalTemple::AnalyzeBoard(b);
        assert(b.bestCardIdx == 1); // Royal Access Chamber picked #1 on card strip
        assert(b.primaryTargetX == -1);

        // Select Royal Access Chamber -> fewest steps off y=4 spine beats corner (8,8)!
        b.selectedCardIdx = 1;
        b.hasCanPlaceData = true;
        b.cells[8][8].canPlace = true; // 4 steps off y=4
        b.cells[5][0].canPlace = true; // 4 steps off y=4
        b.cells[4][2].canPlace = true; // 2 steps off y=4 -> MUST WIN!
        VaalTemple::AnalyzeBoard(b);
        assert(b.primaryTargetX == 4 && b.primaryTargetY == 2);
        assert(b.primaryTargetTag == "ROYAL #1");
        b.hasCanPlaceData = false;
        b.cells[8][8].canPlace = b.cells[5][0].canPlace = b.cells[4][2].canPlace = false;

        // Selecting Kishara's Vault -> recommends y=0 or y=8 EDGE BLOCK #1
        b.selectedCardIdx = 0;
        VaalTemple::AnalyzeBoard(b);
        assert(b.primaryTargetY == 0 || b.primaryTargetY == 8);
        assert(b.primaryTargetTag == "EDGE BLOCK #1");

        // If ONLY interior y=3 tile has canPlace=true for Vault -> SKIP (too close to spine)!
        b.hasCanPlaceData = true;
        b.cells[6][3].canPlace = true;
        VaalTemple::AnalyzeBoard(b);
        assert(b.primaryTargetX == -1);
        assert(b.phaseBanner.find("SKIP") != std::string::npos);

        // If y=1 tile has canPlace=true -> OUTER BLOCK
        b.cells[6][1].canPlace = true;
        VaalTemple::AnalyzeBoard(b);
        assert(b.primaryTargetX == 6 && b.primaryTargetY == 1);
        assert(b.primaryTargetTag == "OUTER BLOCK");

        // v0.4.5 General Architect Console detection (actionText=="place a room", non-empty, 0 Path -> no name whitelist!)
        b.actionText = "place a room";
        b.cards.push_back({3, 0, "Terraforming Research: Desert"});
        assert(VaalTemple::LooksLikeArchitectHand(b));
        b.actionText = "run temple";
        assert(!VaalTemple::LooksLikeArchitectHand(b));
        b.actionText = "place a room";
        b.cards.push_back({4, 0, "Path"});
        assert(!VaalTemple::LooksLikeArchitectHand(b));
        b.cards.clear();
        assert(!VaalTemple::LooksLikeArchitectHand(b));
    }

    // 3e. v0.3.5 Royal Access Chamber (+0x506 == 0x1b) at y=8 edge MUST be bridged (exempt from y=0/8 ignore & <=2 cap)!
    {
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.actionText = "run temple";
        b.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) {
            b.cells[x][4].occupied = true;
            b.cells[x][4].isPathTile = (x > 0);
            b.cells[x][4].roomTypeId = (x == 0) ? 0x15 : 0x01;
        }
        b.cells[8][0].occupied = true; b.cells[8][0].roomTypeId = 0x16; // edge vault -> MUST stay ignored
        b.cells[8][8].occupied = true; b.cells[8][8].roomTypeId = 0x1b; // Royal Access at (8,8) -> MUST bridge!
        b.cards = { {0, 0, "Path"}, {1, 0, "Guardhouse"} };

        VaalTemple::AnalyzeBoard(b);
        assert(!b.readyToRun);
        assert(b.bridgeableTargetCount == 1);
        assert(b.bestCardIdx == 0); // Path selected to bridge Royal Access
        assert(b.primaryTargetX == 8 && b.primaryTargetY == 5);
        assert(b.primaryTargetTag == "ROYAL BRIDGE #1");
        assert(b.cells[8][5].hint == VaalTemple::EmptyHint::BridgeStep && b.cells[8][5].bridgeDist == 3);
        assert(b.cells[8][3].hint != VaalTemple::EmptyHint::BridgeStep); // (8,0) vault still ignored!

        // Snapshot JSON save/load + ASCII format round-trip
        const auto tmpJson = std::filesystem::temp_directory_path() / "vtr_snapshot_roundtrip.json";
        assert(VaalTemple::SaveAdvisorSnapshotJson(tmpJson, b, "2026-12-22T22:15:00Z"));
        VaalTemple::ConsoleBoard replayed{};
        assert(VaalTemple::LoadAdvisorSnapshotJson(tmpJson, replayed));
        VaalTemple::AnalyzeBoard(replayed);
        assert(replayed.primaryTargetX == 8 && replayed.primaryTargetY == 5);
        assert(replayed.primaryTargetTag == "ROYAL BRIDGE #1");
        const std::string txt = VaalTemple::FormatAdvisorSnapshotText(replayed, "REPLAY");
        assert(txt.find("ROYAL BRIDGE #1") != std::string::npos);
        assert(txt.find("K") != std::string::npos);
        std::error_code ec;
        std::filesystem::remove(tmpJson, ec);

        // RoomIdMap seed + learn + persistence round-trip
        const auto tmpMapDir = std::filesystem::temp_directory_path() / "vtr_room_id_map_test";
        VaalTemple::RoomIdMap rm{};
        assert(rm.names[0x1b] == "Royal Access Chamber");
        assert(rm.names[0x0d] == "Chamber of Souls");
        assert(rm.names[0x0e] == "Thaumaturge's Laboratory");
        assert(rm.names[0x0f] == "Workshop");
        assert(VaalTemple::TriggersAdjacencyUpgrade("Altar of Sacrifice", rm.names[0x0e]));
        assert(rm.Learn(0x0d, "Core Machinarium"));
        assert(!rm.Learn(0x0d, "Inventory"));
        rm.Save(tmpMapDir);
        VaalTemple::RoomIdMap rmLoaded{};
        rmLoaded.Load(tmpMapDir);
        assert(rmLoaded.names[0x1b] == "Royal Access Chamber");
        assert(rmLoaded.names[0x0d] == "Core Machinarium");
        std::filesystem::remove_all(tmpMapDir, ec);
    }

    // 3f. v0.4.2 Ground-truth Card +0x522 Path doorMask: pre-click spine matching, EW > NESW, and minimal-door Path bait!
    {
        // Case 1: Spine gap at (5,4) with NE (0x03, no W door) vs NESW (0x0F) vs EW (0x0A) -> MUST pick EW [2]!
        VaalTemple::ConsoleBoard b{};
        b.open = true;
        b.hasDoorMasks = true;
        b.actionText = "place a room";
        for (int x = 0; x <= 4; ++x) {
            b.cells[x][4].occupied = true;
            b.cells[x][4].isPathTile = (x > 0);
            b.cells[x][4].doorMask = (x == 0) ? 0x0F : 0x0A;
            b.cells[x][4].isFixedDoors = (x >= 1 && x <= 4); // PoE 2 +0x507 bit 0x40 on starter spine!
        }
        VaalTemple::HandCard pNE{}; pNE.index = 0; pNE.name = "Path"; pNE.doorMask = 0x03; // NE (cannot attach East of (4,4)!)
        VaalTemple::HandCard p4W{}; p4W.index = 1; p4W.name = "Path"; p4W.doorMask = 0x0F; // NESW 4-way
        VaalTemple::HandCard pEW{}; pEW.index = 2; pEW.name = "Path"; pEW.doorMask = 0x0A; // EW straight (best!)
        b.cards = { pNE, p4W, pEW };
        VaalTemple::AnalyzeBoard(b);
        assert(b.bestCardIdx == 2); // EW beats NESW and ignores NE!
        assert(b.cards[0].advice.find("NO FIT") != std::string::npos);
        assert(b.primaryTargetX == 5 && b.primaryTargetY == 4);

        // Case 2: Path-as-bait fallback (spine 9/9, 0 leaves, only Paths in hand): ES (0x06, 2 doors, no W) beats NESW (0x0F) at (8,3)!
        VaalTemple::ConsoleBoard b2{};
        b2.open = true;
        b2.hasDoorMasks = true;
        b2.actionText = "run temple";
        b2.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) {
            b2.cells[x][4].occupied = true;
            b2.cells[x][4].isPathTile = (x > 0);
            b2.cells[x][4].doorMask = 0x0F;
        }
        VaalTemple::HandCard b4W{}; b4W.index = 0; b4W.name = "Path"; b4W.doorMask = 0x0F; // NESW
        VaalTemple::HandCard bES{}; bES.index = 1; bES.name = "Path"; bES.doorMask = 0x06; // ES (outward corner at (8,3)!)
        b2.cards = { b4W, bES };
        VaalTemple::AnalyzeBoard(b2);
        assert(!b2.readyToRun);
        assert(b2.bestCardIdx == 1); // ES (2 doors, outward) strictly beats 4-way NESW for bait!
        assert(b2.primaryTargetX == 8 && b2.primaryTargetY == 3);
        assert(b2.primaryTargetTag == "BAIT #1");

        // Case 2b (v0.5.2): Placing a Path next to a closed-wall Room (7,3) d=S MUST be blocked as LOOP! (never suggest (8,3))!
        b2.cells[7][3].occupied = true; b2.cells[7][3].doorMask = 0x04; // d=S room at (7,3)
        VaalTemple::AnalyzeBoard(b2);
        assert(!(b2.primaryTargetX == 8 && b2.primaryTargetY == 3)); // (8,3) would punch a door into (7,3) -> 2x2 loop!
        assert(b2.cells[8][3].hint == VaalTemple::EmptyHint::LoopTrap);

        // Case 2c (v0.5.3): Ground-truth +0x507 bit 0x40 fixed-door vs expandable 2-way Path (140554/140555 pre vs post click!)
        VaalTemple::ConsoleBoard b2c{};
        b2c.open = true;
        b2c.hasDoorMasks = true;
        b2c.actionText = "run temple";
        b2c.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) {
            b2c.cells[x][4].occupied = true;
            b2c.cells[x][4].isPathTile = (x > 0);
            b2c.cells[x][4].doorMask = (x == 0 || x == 5 || x == 8) ? 0x0F : (x == 4 || x == 7) ? 0x0B : 0x0A;
            b2c.cells[x][4].isFixedDoors = (x >= 1 && x <= 4); // (1,4)..(4,4) fixed 0x40; (6,4) expandable 0x0A!
        }
        b2c.cells[8][3].occupied = true; b2c.cells[8][3].isPathTile = true; b2c.cells[8][3].doorMask = 0x0F;
        b2c.cells[8][5].occupied = true; b2c.cells[8][5].doorMask = 0x01; // (8,5) room makes (7,5) a LoopTrap
        VaalTemple::HandCard pNE2{}; pNE2.index = 0; pNE2.name = "Path"; pNE2.doorMask = 0x03; // NE
        b2c.cards = { pNE2 };
        // Pre-click (hasCanPlaceData=false): MUST pick (6,5) (NOT (5,5)!) and reject (1,5)..(4,5)!
        VaalTemple::AnalyzeBoard(b2c);
        assert(b2c.primaryTargetX == 6 && b2c.primaryTargetY == 5);
        // Post-click (hasCanPlaceData=true with PoE 2 cp=1 on (0,5),(5,5),(6,5),(7,5)): MUST stay (6,5)!
        b2c.selectedCardIdx = 0;
        b2c.hasCanPlaceData = true;
        b2c.cells[0][5].canPlace = b2c.cells[5][5].canPlace = b2c.cells[6][5].canPlace = b2c.cells[7][5].canPlace = true;
        VaalTemple::AnalyzeBoard(b2c);
        assert(b2c.primaryTargetX == 6 && b2c.primaryTargetY == 5);

        // Case 3 (v0.5.0): Juatalotli auto-suggests LOCK #1 on rightmost unlocked spine tile (8,4), never double-locks!
        VaalTemple::ConsoleBoard b3{};
        b3.open = true;
        b3.hasDoorMasks = true;
        b3.actionText = "run temple";
        b3.atziriCell.occupied = true;
        b3.medallionsCur = 6; b3.medallionsMax = 6;
        for (int x = 0; x < 9; ++x) {
            b3.cells[x][4].occupied = true;
            b3.cells[x][4].isPathTile = (x > 0);
            b3.cells[x][4].doorMask = 0x0F;
        }
        b3.medallions = { {0, 0, false, false, false, 0, 0, 0, 0, "Juatalotli", ""} };
        VaalTemple::AnalyzeBoard(b3);
        assert(!b3.readyToRun);
        assert(b3.bestMedallionIdx == 0 && b3.bestMedallionTag == "LOCK #1");
        assert(b3.primaryTargetX == 8 && b3.primaryTargetY == 4);
        assert(b3.primaryTargetTag == "LOCK #1");
        // Once (8,4) has isLocked=true (+0x507 & 0x20) -> MUST NOT suggest double-locking!
        b3.cells[8][4].isLocked = true;
        VaalTemple::AnalyzeBoard(b3);
        assert(b3.readyToRun && b3.bestMedallionIdx == -1);

        // Case 4 (v0.5.4 / v0.6.0): Unhovered Uromoti triggers on low-bait Atziri (unlocked), Juatalotli (>=1) beats Uromoti!
        VaalTemple::ConsoleBoard b4{};
        b4.open = true;
        b4.hasDoorMasks = true;
        b4.actionText = "run temple";
        b4.atziriCell.occupied = true;
        b4.medallionsCur = 4; b4.medallionsMax = 6;
        for (int x = 0; x < 9; ++x) {
            b4.cells[x][4].occupied = true;
            b4.cells[x][4].isPathTile = (x > 0);
            b4.cells[x][4].doorMask = 0x0F;
        }
        // Royal Access connected at (0,3) + both (8,3) and (8,5) present (2 leaves < 7 Atziri buffer)
        b4.cells[0][3].occupied = true; b4.cells[0][3].roomTypeId = 0x1b; b4.cells[0][3].doorMask = 0x04;
        b4.cells[8][3].occupied = true; b4.cells[8][3].doorMask = 0x04;
        b4.cells[8][5].occupied = true; b4.cells[8][5].doorMask = 0x01;
        b4.medallions = {
            {0, 0, false, false, false, 0, 0, 0, 0, "Uromoti", ""}     // unhovered Uromoti with 0 locks!
        };
        VaalTemple::AnalyzeBoard(b4);
        assert(!b4.readyToRun && b4.bestMedallionIdx == 0 && b4.bestMedallionTag == "USE #1");
        // Add 1x Juatalotli (v0.6.0 spends even last lock on low-bait Atziri) -> LOCK #1 MUST beat Uromoti!
        b4.medallions.push_back({1, 0, false, false, false, 0, 0, 0, 0, "Juatalotli", ""});
        VaalTemple::AnalyzeBoard(b4);
        assert(b4.bestMedallionIdx == 1 && b4.bestMedallionTag == "LOCK #1");
        // Lock (8,4) -> now spineTipLocked=true -> don't burn Uromoti, readyToRun=true!
        b4.cells[8][4].isLocked = true;
        VaalTemple::AnalyzeBoard(b4);
        assert(b4.readyToRun && b4.bestMedallionIdx == -1);

        // Case 5 (v0.5.4): Legal room-to-room tip chain off closed-wall (8,5) Chamber of Souls -> Depot at (8,6)!
        VaalTemple::ConsoleBoard b5{};
        b5.open = true;
        b5.hasDoorMasks = true;
        b5.actionText = "run temple";
        b5.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) {
            b5.cells[x][4].occupied = true;
            b5.cells[x][4].isPathTile = (x > 0);
            b5.cells[x][4].doorMask = 0x0F;
        }
        b5.cells[8][5].occupied = true; b5.cells[8][5].doorMask = 0x01; b5.cells[8][5].roomName = "Chamber of Souls";
        b5.cards = { {0, 0, "Depot"} };
        // Pre-click (known roomName): Depot MUST pick (8,6) UPGRADE #1 off (8,5) Chamber of Souls!
        VaalTemple::AnalyzeBoard(b5);
        assert(b5.primaryTargetX == 8 && b5.primaryTargetY == 6 && b5.primaryTargetTag == "UPGRADE #1");
        // Post-click with unnamed (8,5) but cp=1 on (8,6): MUST STILL pick (8,6) UPGRADE #1!
        b5.cells[8][5].roomName.clear();
        b5.selectedCardIdx = 0;
        b5.hasCanPlaceData = true;
        b5.cells[8][6].canPlace = true;
        b5.cells[6][5].canPlace = true;
        VaalTemple::AnalyzeBoard(b5);
        assert(b5.primaryTargetX == 8 && b5.primaryTargetY == 6 && b5.primaryTargetTag == "UPGRADE #1");

        // Case 6 (v0.5.5): Smart Lock-First skips redundant bait when hand can't hit 5 leaves, and locked spine skips bait!
        VaalTemple::ConsoleBoard b6{};
        b6.open = true;
        b6.hasDoorMasks = true;
        b6.actionText = "run temple";
        b6.atziriCell.occupied = true;
        b6.medallionsCur = 3; b6.medallionsMax = 6;
        for (int x = 0; x < 9; ++x) {
            b6.cells[x][4].occupied = true;
            b6.cells[x][4].isPathTile = (x > 0);
            b6.cells[x][4].doorMask = 0x0F;
        }
        b6.cells[0][3].occupied = true; b6.cells[0][3].roomTypeId = 0x1b; b6.cells[0][3].doorMask = 0x04; // Royal connected
        b6.cells[8][3].occupied = true; b6.cells[8][3].doorMask = 0x04; // leaf 1
        b6.cells[8][5].occupied = true; b6.cells[8][5].doorMask = 0x01; // leaf 2 (2 < 5)
        b6.medallions = {
            {0, 0, false, false, false, 0, 0, 0, 0, "Juatalotli", ""},
            {1, 0, false, false, false, 0, 0, 0, 0, "Juatalotli", ""}
        };
        // 2 leaves + 2 fodder in hand = 4 < 5 -> MUST recommend LOCK #1 immediately (skip bait)!
        b6.cards = { {0, 0, "Guardhouse"}, {1, 0, "Bronzeworks"} };
        VaalTemple::AnalyzeBoard(b6);
        assert(b6.bestCardIdx == -1 && b6.bestMedallionIdx == 0 && b6.bestMedallionTag == "LOCK #1");
        assert(b6.primaryTargetX == 8 && b6.primaryTargetY == 4);
        // Once (8,4) is locked -> MUST skip remaining bait and be readyToRun immediately!
        b6.cells[8][4].isLocked = true;
        VaalTemple::AnalyzeBoard(b6);
        assert(b6.readyToRun && b6.bestCardIdx == -1 && b6.bestMedallionIdx == -1);
        // Unlock (8,4) and add enough fodder cards (2 + 5 = 7 >= 7 Atziri buffer) -> MUST place free bait and SAVE Juatalotli!
        b6.cells[8][4].isLocked = false;
        b6.cards.push_back({2, 0, "Depot"});
        b6.cards.push_back({3, 0, "Workshop"});
        b6.cards.push_back({4, 0, "Guardhouse"});
        VaalTemple::AnalyzeBoard(b6);
        assert(b6.bestCardIdx >= 0 && !b6.readyToRun);

        // Case 7 (v0.5.7): Don't waste Puhuarte when ready to run; burn surplus Uromoti at 5/6 instead!
        VaalTemple::ConsoleBoard b7{};
        b7.open = true;
        b7.hasDoorMasks = true;
        b7.actionText = "run temple";
        b7.atziriCell.occupied = true;
        b7.medallionsCur = 5; b7.medallionsMax = 6;
        for (int x = 0; x < 9; ++x) {
            b7.cells[x][4].occupied = true;
            b7.cells[x][4].isPathTile = (x > 0);
            b7.cells[x][4].doorMask = 0x0F;
        }
        // 3 leaves (non-Atziri goal met!) + 2 leftover Paths in hand
        b7.cells[8][5].occupied = true; b7.cells[8][5].doorMask = 0x01;
        b7.cells[6][5].occupied = true; b7.cells[6][5].doorMask = 0x01;
        b7.cells[4][5].occupied = true; b7.cells[4][5].doorMask = 0x01;
        VaalTemple::HandCard lp1{}; lp1.index = 0; lp1.name = "Path"; lp1.doorMask = 0x06;
        VaalTemple::HandCard lp2{}; lp2.index = 1; lp2.name = "Path"; lp2.doorMask = 0x09;
        b7.cards = { lp1, lp2 };
        b7.medallions = {
            {0, 0, false, false, false, 0, 0, 0, 0, "Uromoti", ""},
            {1, 0, false, false, false, 0, 0, 0, 0, "Uromoti", ""},
            {2, 0, false, false, false, 0, 0, 0, 0, "Puhuarte", ""}
        };
        // At 5/6 with >=2 Uromoti -> MUST pick Uromoti (USE #1) to free slot, NOT Puhuarte!
        VaalTemple::AnalyzeBoard(b7);
        assert(b7.bestMedallionIdx == 0 && b7.bestMedallionTag == "USE #1");
        // At 3/6 with goals met -> MUST be readyToRun (NEVER waste Puhuarte)!
        b7.medallionsCur = 3;
        VaalTemple::AnalyzeBoard(b7);
        assert(b7.readyToRun && b7.bestMedallionIdx == -1);

        // Case 8 (v0.5.8): Spine gap (8,4) requires East door (0x02) into Atziri -> reject Path [NSW] (0x0d), highlight Puhuarte!
        VaalTemple::ConsoleBoard b8{};
        b8.open = true;
        b8.hasDoorMasks = true;
        b8.actionText = "run temple";
        b8.atziriCell.occupied = true;
        for (int x = 0; x <= 7; ++x) {
            b8.cells[x][4].occupied = true;
            b8.cells[x][4].isPathTile = (x > 0);
            b8.cells[x][4].doorMask = (x == 0) ? 0x0F : 0x0B;
        }
        VaalTemple::HandCard pNSW{}; pNSW.index = 0; pNSW.name = "Path"; pNSW.doorMask = 0x0D; // NSW (no East door!)
        b8.cards = { pNSW };
        b8.medallions = { {0, 0, false, false, false, 0, 0, 0, 0, "Puhuarte", ""} };
        VaalTemple::AnalyzeBoard(b8);
        assert(!(b8.primaryTargetX == 8 && b8.primaryTargetY == 4)); // MUST NOT recommend (8,4) for NSW!
        assert(b8.bestMedallionIdx == 0 && b8.bestMedallionTag == "REROLL #1");
        // Adding Path [EW] (0x0A, has E + W) -> MUST pick Path [EW] at (8,4)!
        VaalTemple::HandCard pEW8{}; pEW8.index = 1; pEW8.name = "Path"; pEW8.doorMask = 0x0A;
        b8.cards.push_back(pEW8);
        VaalTemple::AnalyzeBoard(b8);
        assert(b8.bestCardIdx == 1 && b8.primaryTargetX == 8 && b8.primaryTargetY == 4);

        // Case 9 (v0.5.9): Room-vs-Path loop split at (8,5) next to (7,5) Workshop (191117)!
        // - Path [NESW] at (8,5) MUST stay blocked (2x2 loop with Workshop), so Uromoti recommends (8,5)!
        // - Non-synergy Room (Guardhouse) allowed at (8,5); synergy Room (Bronzeworks -> Workshop) blocked as LOOP!
        VaalTemple::ConsoleBoard b9{};
        b9.open = true;
        b9.hasDoorMasks = true;
        b9.actionText = "run temple";
        b9.atziriCell.occupied = true;
        b9.medallionsCur = 4; b9.medallionsMax = 6;
        for (int x = 0; x < 9; ++x) {
            b9.cells[x][4].occupied = true;
            b9.cells[x][4].isPathTile = (x > 0);
            b9.cells[x][4].doorMask = 0x0F;
        }
        b9.cells[3][3].occupied = true; b9.cells[3][3].doorMask = 0x05; // bridge to Royal
        b9.cells[3][2].occupied = true; b9.cells[3][2].roomTypeId = 0x1b; b9.cells[3][2].doorMask = 0x04; // Royal connected
        b9.cells[8][3].occupied = true; b9.cells[8][3].doorMask = 0x04; b9.cells[8][3].roomName = "Crimson Hall";
        b9.cells[7][5].occupied = true; b9.cells[7][5].doorMask = 0x01; b9.cells[7][5].roomName = "Workshop";
        // Enough leaves (>=7) so only needEndOfPathBait ((8,5)) matters
        for (int x : {1, 2, 5, 6}) { b9.cells[x][3].occupied = true; b9.cells[x][3].doorMask = 0x04; }
        for (int x : {1, 2, 5}) { b9.cells[x][5].occupied = true; b9.cells[x][5].doorMask = 0x01; }
        VaalTemple::HandCard p4w9{}; p4w9.index = 0; p4w9.name = "Path"; p4w9.doorMask = 0x0F;
        b9.cards = { p4w9 };
        b9.medallions = { {0, 0, false, false, false, 0, 0, 0, 0, "Uromoti", ""} };
        VaalTemple::AnalyzeBoard(b9);
        assert(b9.bestCardIdx == -1); // Path [NESW] must NOT be picked for (8,5)!
        assert(b9.bestMedallionIdx == 0 && b9.bestMedallionTag == "USE #1");
        assert(b9.primaryTargetX == 8 && b9.primaryTargetY == 5); // Uromoti double-shields (8,4) at (8,5)!
        // Synergy Room Bronzeworks next to (7,5) Workshop -> (8,5) MUST be LoopTrap!
        b9.cards = { {0, 0, "Bronzeworks"} };
        b9.selectedCardIdx = 0;
        VaalTemple::AnalyzeBoard(b9);
        assert(b9.cells[8][5].hint == VaalTemple::EmptyHint::LoopTrap);
        assert(!(b9.primaryTargetX == 8 && b9.primaryTargetY == 5));
        // Non-synergy Room Guardhouse next to (7,5) Workshop -> (8,5) MUST be BAIT #1!
        b9.cards = { {0, 0, "Guardhouse"} };
        VaalTemple::AnalyzeBoard(b9);
        assert(b9.primaryTargetX == 8 && b9.primaryTargetY == 5);

        // Case 10 (v0.6.0): Directed CanPlaceRoomOffNeighbor + Dynamo FX/Path-only placement (231434/231436)!
        assert(!VaalTemple::CanPlaceRoomOffNeighbor("Dynamo", "Altar of Sacrifice"));
        assert(VaalTemple::CanPlaceRoomOffNeighbor("Altar of Sacrifice", "Dynamo"));
        assert(!VaalTemple::CanPlaceRoomOffNeighbor("Workshop", "Bronzeworks"));
        assert(VaalTemple::CanPlaceRoomOffNeighbor("Bronzeworks", "Workshop"));
        VaalTemple::ConsoleBoard b10{};
        b10.open = true;
        b10.hasDoorMasks = true;
        b10.actionText = "run temple";
        b10.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) {
            b10.cells[x][4].occupied = true;
            b10.cells[x][4].isPathTile = (x > 0);
            b10.cells[x][4].doorMask = (x >= 1 && x <= 5) ? 0x0A : 0x0F;
            b10.cells[x][4].isFixedDoors = (x >= 1 && x <= 5);
        }
        b10.cells[6][3].occupied = true; b10.cells[6][3].doorMask = 0x04; b10.cells[6][3].roomName = "Altar of Sacrifice";
        b10.cells[8][3].occupied = true; b10.cells[8][3].doorMask = 0x04; b10.cells[8][3].roomName = "Sealed Vault";
        b10.cells[7][5].occupied = true; b10.cells[7][5].doorMask = 0x01; b10.cells[7][5].roomName = "Guardhouse";
        b10.cards = { {0, 0, "Dynamo"} };
        VaalTemple::AnalyzeBoard(b10);
        assert(b10.readyToRun && b10.bestCardIdx == -1); // Dynamo MUST NOT suggest (6,2) off Altar of Sacrifice!
        // When Dynamo is selected -> MUST NOT target (6,2) or closed FX walls (1,3)..(5,3)!
        b10.selectedCardIdx = 0;
        VaalTemple::AnalyzeBoard(b10);
        assert(!(b10.primaryTargetX == 6 && b10.primaryTargetY == 2));
        assert(b10.cells[6][2].hint == VaalTemple::EmptyHint::None);
        assert(b10.cells[2][3].hint == VaalTemple::EmptyHint::None);

        // Case 11 (v0.6.1): Pre-Architect free hand bait (<=6 leaves) + Royal Key y=2/6 pocket preservation!
        VaalTemple::ConsoleBoard b11{};
        b11.open = true;
        b11.hasDoorMasks = true;
        b11.actionText = "run temple";
        b11.atziriCell.occupied = true;
        b11.medallionsCur = 3; b11.medallionsMax = 6;
        for (int x = 0; x < 9; ++x) {
            b11.cells[x][4].occupied = true;
            b11.cells[x][4].isPathTile = (x > 0);
            b11.cells[x][4].doorMask = 0x0F;
        }
        // Architect connected via (7,5)->(7,6), 3 existing leaves ((8,3), (1,3), (7,6) Architect)
        b11.cells[7][5].occupied = true; b11.cells[7][5].doorMask = 0x05; b11.cells[7][5].roomName = "Guardhouse";
        b11.cells[7][6].occupied = true; b11.cells[7][6].roomTypeId = 0x14; b11.cells[7][6].doorMask = 0x01; b11.cells[7][6].roomName = "Architect's Chamber";
        b11.cells[8][3].occupied = true; b11.cells[8][3].doorMask = 0x04; b11.cells[8][3].roomName = "Sealed Vault";
        b11.cells[1][3].occupied = true; b11.cells[1][3].doorMask = 0x04; b11.cells[1][3].roomName = "Sealed Vault";
        // Edge block at (5,0) creates a Royal Key trap at (5,2); (4,0) is empty -> (4,3) must beat (5,3)!
        b11.cells[5][0].occupied = true; b11.cells[5][0].roomTypeId = 0x16; b11.cells[5][0].roomName = "Kishara's Vault";
        b11.medallions = { {0, 0, false, false, false, 0, 0, 0, 0, "Uromoti", ""} };
        b11.cards = { {0, 0, "Dynamo"}, {1, 0, "Guardhouse"} };
        // 1st free fodder card: MUST double-shield (8,4) at (8,5)!
        VaalTemple::AnalyzeBoard(b11);
        assert(!b11.readyToRun && b11.bestCardIdx == 1);
        assert(b11.primaryTargetX == 8 && b11.primaryTargetY == 5);
        // Place (8,5) and block (6,3)/(6,5)/(5,5) so comparison is (5,3) [pinches (5,2) pocket!] vs (4,3) [no pocket!]:
        b11.cells[8][5].occupied = true; b11.cells[8][5].doorMask = 0x01; b11.cells[8][5].roomName = "Guardhouse";
        b11.cells[6][3].occupied = true; b11.cells[6][3].doorMask = 0x04; b11.cells[6][3].roomName = "Sealed Vault";
        // Wait: (6,3) makes (5,3) crowded too; instead leave (6,3) empty and put an edge block at (6,0) AND (5,0) so (4,3) wins over (6,3) & (5,3)!
        b11.cells[6][3].occupied = false; b11.cells[6][3].doorMask = 0; b11.cells[6][3].roomName.clear();
        b11.cells[6][0].occupied = true; b11.cells[6][0].roomTypeId = 0x16;
        b11.cells[6][8].occupied = true; b11.cells[6][8].roomTypeId = 0x16;
        b11.cells[5][8].occupied = true; b11.cells[5][8].roomTypeId = 0x16;
        VaalTemple::AnalyzeBoard(b11);
        assert(!b11.readyToRun && b11.bestCardIdx == 1);
        assert(b11.primaryTargetX == 4); // Skips x=6 and x=5 to keep (6,2)/(6,6)/(5,2)/(5,6) Royal pockets open!
        // When only Dynamo + Uromoti remain at 4 leaves before Architect -> MUST NOT burn Uromoti or Dynamo!
        b11.cards = { {0, 0, "Dynamo"} };
        VaalTemple::AnalyzeBoard(b11);
        assert(b11.readyToRun && b11.bestCardIdx == -1 && b11.bestMedallionIdx == -1);

        // Case 12 (v0.6.2): Never wedge a deep room-chain (8,2) between two branches (7,2)+(8,3) [095718]!
        VaalTemple::ConsoleBoard b12{};
        b12.open = true;
        b12.hasDoorMasks = true;
        b12.actionText = "run temple";
        b12.atziriCell.occupied = true;
        for (int x = 0; x < 9; ++x) {
            b12.cells[x][4].occupied = true;
            b12.cells[x][4].isPathTile = (x > 0);
            b12.cells[x][4].doorMask = 0x0F;
        }
        // x=6 branch snaking right: (6,3)->(6,2)->(7,2) Prosthetic Research; x=8 has (8,3) Thaumaturge + (8,5) Workshop
        b12.cells[6][3].occupied = true; b12.cells[6][3].doorMask = 0x05; b12.cells[6][3].roomName = "Prosthetic Research";
        b12.cells[6][2].occupied = true; b12.cells[6][2].doorMask = 0x06; b12.cells[6][2].roomName = "Surgeon's Ward";
        b12.cells[7][2].occupied = true; b12.cells[7][2].doorMask = 0x08; b12.cells[7][2].roomName = "Prosthetic Research";
        b12.cells[8][3].occupied = true; b12.cells[8][3].doorMask = 0x04; b12.cells[8][3].roomName = "Thaumaturge's Laboratory";
        b12.cells[8][5].occupied = true; b12.cells[8][5].doorMask = 0x01; b12.cells[8][5].roomName = "Workshop";
        b12.cells[6][5].occupied = true; b12.cells[6][5].doorMask = 0x05; b12.cells[6][5].roomName = "Bronzeworks";
        b12.cells[6][6].occupied = true; b12.cells[6][6].roomTypeId = 0x1b; b12.cells[6][6].doorMask = 0x01; b12.cells[6][6].roomName = "Royal Access Chamber";
        b12.cards = { {0, 0, "Guardhouse"} };
        VaalTemple::AnalyzeBoard(b12);
        // (8,2) has rawAdjEnt==2 ((7,2)+(8,3)) -> MUST be LoopTrap, and Guardhouse MUST add a fresh flank leaf (y=3 or y=5)!
        assert(b12.cells[8][2].hint == VaalTemple::EmptyHint::LoopTrap);
        assert(!(b12.primaryTargetX == 8 && b12.primaryTargetY == 2));
        assert(b12.primaryTargetY == 3 || b12.primaryTargetY == 5);
    }

    // 4. Persistence round-trip: Inventory poison cleaned, medallions reloaded, preRunSnapshot reloaded
    {
        const auto tmpDir = std::filesystem::temp_directory_path() / "vtr_self_check_v021";
        VaalTemple::PersistentLabels pl{};
        pl.roomNames[0][4] = "Inventory";
        pl.roomNames[2][4] = "Inventory";
        pl.roomNames[3][4] = "Chamber of Souls";
        pl.roomTiers[3][4] = 2;
        pl.medallionNames[0] = "Quipolatl";
        pl.medallionNames[1] = "Juatalotli";
        pl.Save(tmpDir);

        VaalTemple::PersistentLabels loaded{};
        loaded.Load(tmpDir);
        assert(loaded.roomNames[0][4] == "Entrance");
        assert(loaded.roomNames[2][4].empty());
        assert(loaded.roomNames[3][4] == "Chamber of Souls" && loaded.roomTiers[3][4] == 2);
        assert(loaded.medallionNames[0] == "Quipolatl" && loaded.medallionNames[1] == "Juatalotli");

        VaalTemple::BoardSnapshot snap{};
        snap.valid = true;
        snap.utc = "2026-12-22T20:00:00Z";
        snap.occupiedCount = 2;
        snap.spineCount = 2;
        snap.occ[0][4] = true; snap.names[0][4] = "Entrance";
        snap.occ[1][4] = true; snap.names[1][4] = "Path";
        VaalTemple::SavePreRunSnapshot(tmpDir, snap);
        const auto loadedSnap = VaalTemple::LoadPreRunSnapshot(tmpDir);
        assert(loadedSnap.valid && loadedSnap.occupiedCount == 2);
        assert(loadedSnap.occ[0][4] && loadedSnap.occ[1][4] && loadedSnap.names[1][4] == "Path");
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
    }

    std::cout << "SELF_CHECK_OK: v0.6.2 all assertions passed (deep-wedge-loop-guard, pre-architect-bait, royal-pocket-guard, directed-placement, atziri-7leaf, lock-all-atziri, room-vs-path-loop, atziri-east-door, puhuarte-gate, surplus-uromoti, auto-room-id)\n";
    return 0;
}
