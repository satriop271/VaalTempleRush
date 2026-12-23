# VaalTempleRush — Agent & Contributor Guide

Standalone PoeFixer (Exile-UI) C++20 plugin for **Path of Exile 2 (`0.5.x`) Vaal Temple Atziri Rush**.
Provides a live isometric 9×9 overlay, step-by-step card/medallion advisor, collapse telemetry (`board_diffs.jsonl`), and 1-hotkey (`Ctrl+Shift+T`) replayable snapshots.

---

## 1. Repository Layout

| Path | Responsibility |
| :--- | :--- |
| `src/VaalTempleAdvisor.h` | **Pure logic** (no memory reading, no ImGui): room registry, directed placement rules, graph/BFS/bridge/loop analysis, card & medallion decision engine, snapshot JSON/TXT serializer. |
| `src/VaalTempleRush.cpp` | **PoeFixer plugin shell**: reads PoE 2 UI memory, draws ImGui overlay & medallion guide, logs collapse diffs (`board_diffs.jsonl`) & telemetry (`telemetry.jsonl`), handles `Ctrl+Shift+T` hotkey dumps. |
| `tests/self_check.cpp` | **Offline unit test suite & snapshot replayer** (`self_check.exe` and `self_check.exe --replay <snapshot.json>`). |
| `build_and_install.ps1` | Local `Release\|x64` MSBuild script + copy to PoeFixer `Plugins/VaalTempleRush/`. |
| `.github/workflows/build.yml` | CI build, `self_check.exe` gate, POSIX-path `VaalTempleRush.zip` packager, and tag-triggered GitHub Release. |

**Rule of thumb:** Keep all strategy/graph/decision logic inside `src/VaalTempleAdvisor.h` so every rule can be unit-tested and replayed offline without launching PoE 2.

---

## 2. Verified PoE 2 (`0.5.x`) Memory Layout

Do **not** guess or replace these empirically proven offsets without re-verifying via `Ctrl+Shift+T` probe dumps:

- **9×9 Grid Cells (`GridChild5->ch[0..80]`, index = `x * 9 + y`, `x=0..8` L→R, `y=0..8` T→B):**
  - `+0x3fc` bit `0`: `hovered`
  - `+0x430` (`uint64_t`): `0` = occupied, `!= 0` = empty (Entrance `(0,4)` is always occupied)
  - `+0x504` (`uint32_t`, read in one 32-bit read):
    - Byte `[0]` (`+0x504`): `canPlace` / `canTarget` (`0x01`) — live ground-truth placement highlight
    - Byte `[2]` (`+0x506`): `roomTypeId` (`0x01`=Path, `0x03..0x12`=buildable rooms, `0x14`=Architect, `0x15`=Entrance, `0x16..0x1c`=Vaults, `0x1b`=Royal Access)
    - Byte `[3]` (`+0x507`):
      - `& 0x0F`: **4-bit `doorMask`** (`0x01`=N top-left, `0x02`=E top-right toward Atziri, `0x04`=S bottom-right, `0x08`=W bottom-left toward Entrance)
      - `& 0x20`: **`isLocked`** (`Juatalotli` lock active)
      - `& 0x40`: **`isFixedDoors`** (`FX` — prior-run fixed-door Path; `Path` & `Dynamo` cannot expand its closed walls)
  - `+0x518 → [+0x8]`: texture string (`Path*.dds` vs `RoomGeneric.dds`)
- **Hand Cards (`Room Cards` container → `ch[2]` → `ch[i]`):**
  - `+0x520` (`uint32_t`): byte `[1]` (`+0x521`) = `roomTypeId` (auto-learned into `room_id_map.json`); byte `[2] & 0x0F` (`+0x522`) = exact 4-bit `NESW` door mask for `Path` cards (readable pre-click).
- **Medallions:**
  - `+0x528 → [+0x8]`: `.dds` icon (`MedallionPreventDeletionOfRoom`=Juatalotli, `MedallionBonusRoom`=Uromoti, `MedallionLevelUpRoom`=Quipolatl, `MedallionRandomWaystoneModifier`=Estazunti, etc.).
- **Room Icon Table (`TempleConsoleRoot + 0xb30`):** 81-entry lookup table mapping all room families (`RoomIdMap::SeedKnown()`).

---

## 3. Proven PoE 2 Mechanics & Strategy Invariants

Never break these invariants when modifying `VaalTempleAdvisor.h`:

1. **Path vs. Room Attachment:**
   - **Paths** attach to an open door OR any non-`FX` (`0x40 == 0`) `Path` tile. Paths NEVER punch into `FX` (`0x40 == 1`) closed walls or closed-wall non-Path rooms.
   - **Atziri Gateway `(8,4)`:** PoE 2 rejects `Path` cards without an East door (`0x02`) at `(8,4)`.
   - **Regular Rooms** attach to ANY side of ANY `Path` tile (even `FX == 1`), **except `Dynamo` (`Generator`)**, which cannot punch into closed `FX` walls or non-Path rooms.
   - **Directed Room-to-Room Placement (`CanPlaceRoomOffNeighbor`) != Symmetric Upgrades (`TriggersAdjacencyUpgrade`):** E.g., `Dynamo` and `Workshop` only place off `Path`, never directly off a closed-wall Room; `Altar of Sacrifice` can place off `Dynamo`, `Thaumaturge`, or `Crimson Hall`.
2. **2×2 Loop Prevention:**
   - **Paths** unconditionally punch doors into all adjacent connected tiles → require `countRawAdjEntrance(x, y) == 1`.
   - **Rooms** only connect to adjacent `Path`/open-door tiles plus neighbors where `CanPlaceRoomOffNeighbor` is true → require `countRoomAdjConnections(x, y, cardName) == 1`.
3. **Atziri Collapse Survival (Empirical `N=39` waves, `N=17` Atziri waves):**
   - Atziri destabilization deletes **7–10 tiles (median 8)** iteratively from degree-1 leaves inward.
   - **Spine tip `(8,4)` defense:** Stacking depth-2+ room chains **off `x=8`** (`(8,5)→(8,6)→(8,7)` or `(8,3)→(8,2)`) strictly dominates wide depth-1 leaves (2–15× safer by exact Markov DP). Stacking chains at **`x < 8` hurts** `(8,4)` by shrinking the simultaneous leaf pool.
   - Target `>= 7` disposable off-spine leaves on Atziri runs, pre-stock free hand `Fodder`/`RewardLeaf` cards up to `>= 6` leaves on Architect-connected runs (leaving `y=2 / y=6` Royal Key pockets under `y=0 / y=8` edge blocks open and saving medallions for Atziri), and `>= 3` on normal runs.
4. **Lock & Medallion Economy:**
   - **Smart Lock-First:** Once `(8,4)` is locked (`isLocked`), skip generic bait. On Atziri runs with `Juatalotli`, if hand cards cannot reach 7 leaves, lock `(8,4)` first instead of placing redundant bait.
   - **Burn-on-sight:** `Hayoxi` / `Xipocado` → at `>= 5/6` burn `Quipolatl` (0 risk) → `Estazunti` (non-Atziri only) → surplus `Uromoti` (`>= 2`) before wasting `Puhuarte`.
   - **Gated `Puhuarte`:** Only recommend reroll when hand actually blocks an unmet goal (incomplete spine, unbridgeable target, missing bait, or `!canRunNow`).
5. **Architect Console Detection:** `LooksLikeArchitectHand` checks `actionText == "place a room"`, non-empty hand, and `0` `Path` cards (no hardcoded card-name whitelists).

---

## 4. Guidelines for Improving This Plugin (For AI Agents & Collaborators)

1. **Evidence-First Diagnosis (No Guessing):**
   - Always inspect `snapshot_*.json` / `snapshot_*.txt`, `console_probe_hotkey_dump_*.txt`, and `board_diffs.jsonl` before proposing a fix.
   - Report exact sample size `N` and compare passing vs. failing cases across the full dataset—never patch from 1 cherry-picked bad run.
2. **Never Overfit:**
   - Replace magic numbers and special cases with true PoE 2 memory flags or graph invariants (e.g., `+0x507` bits `0x20`/`0x40`, exact BFS distance, `Card +0x522` door masks).
   - Never hardcode specific vault IDs for bridging or card-name whitelists for console mode detection.
3. **Keep Pre-Click and Post-Click Consistent:**
   - If pre-click (`hasCanPlaceData == false`) suggests tile `A` and post-click (`hasCanPlaceData == true`) jumps to tile `B`, treat it as a bug in pre-click legality/knowledge—reproduce with `self_check.exe --replay <pre.json>` and `<post.json>`.
4. **Minimal Diffs + Mandatory Tests:**
   - Keep changes small, readable, and scoped to the root cause.
   - Every logic change in `src/VaalTempleAdvisor.h` **must** add a regression assertion in `tests/self_check.cpp` and pass `self_check.exe` before opening a PR or building a release.
5. **PoeFixer Packaging Rule (Windows):**
   - **Never** package `.zip` releases with PowerShell `Compress-Archive` (Windows `\` separators break PoeFixer's plugin manager). Always write POSIX `/` paths via Python `zipfile` + `Path.as_posix()`.

---

## 5. Build, Test & Release Commands

### Run Offline Unit Tests & Replay a Live Snapshot (MSVC x64)
```powershell
cmd /c '"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul && cl /nologo /EHsc /std:c++20 /I"src" /I"vendor\POEFixer" /I"vendor\POEFixer\imgui" "tests\self_check.cpp" /Fe:"x64\Release\self_check.exe" && "x64\Release\self_check.exe"'

# Replay any captured snapshot offline:
.\x64\Release\self_check.exe --replay "path\to\snapshot_YYYYMMDD_HHMMSS.json"
```

### Build & Install Locally
```powershell
powershell -ExecutionPolicy Bypass -File .\build_and_install.ps1 -TargetRoot "E:\1\Exile-UI-main"
```

### Cut a GitHub Release
Bump the version string in `src/VaalTempleAdvisor.h`, `src/VaalTempleRush.cpp`, and `tests/self_check.cpp`, push to `main`, and tag:
```powershell
git tag v0.6.x
git push origin v0.6.x
```
GitHub Actions builds `Release|x64`, runs `self_check.exe`, packages `VaalTempleRush.zip` with POSIX paths, and attaches it to the GitHub Release.
