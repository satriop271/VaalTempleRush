# VaalTempleRush (POEFixer SDK v6 Plugin)

Live isometric 9×9 **Vaal Temple Atziri Rush** advisor, medallion guide, and collapse telemetry plugin for Path of Exile 2 (`0.5.x`).

## Install & Auto-Update in POEFixer

1. Open **POEFixer → Plugins → Add / Install from GitHub** (or Plugin Manager).
2. Paste this repository URL:
   `https://github.com/satriop271/VaalTempleRush`
3. POEFixer pulls the latest `VaalTempleRush.zip` release (`Plugins/VaalTempleRush/VaalTempleRush.dll`) and auto-updates whenever a new `v*` tag is released.

### Manual Install
Download `VaalTempleRush.zip` from the [Releases](https://github.com/satriop271/VaalTempleRush/releases) page and extract into your POEFixer folder so the DLL sits at:
`Plugins/VaalTempleRush/VaalTempleRush.dll`

## Features
- **1-Glance Isometric 9×9 Overlay:** Highlights the single `#1` recommended card, medallion, and click tile directly on the temple console.
- **Exact PoE 2 Ground-Truth Memory Reads:** Door masks, `Juatalotli` lock bit (`0x20`), `FX` fixed-door bit (`0x40`), pre-click `Path` door shapes (`Card +0x522`), and frame-1 room auto-ID.
- **Atziri Rush Strategy:** 9/9 `y=4` spine priority, `x=8` tip room-chain shielding, 7-leaf Atziri buffer, Smart Lock-First, 2×2 loop prevention, and compact Medallion Guide overlay.
- **Telemetry & Offline Replay:** Press `Ctrl+Shift+T` on the temple console to save a compact replayable snapshot (`snapshot_*.json`) and log post-run collapse diffs (`board_diffs.jsonl`).

## Contributing (Human & AI Agents)
Read [AGENTS.md](AGENTS.md) before making changes—it documents the verified memory layout, proven PoE 2 mechanics, anti-overfitting rules, and the mandatory `self_check.exe` offline test/replay workflow.
