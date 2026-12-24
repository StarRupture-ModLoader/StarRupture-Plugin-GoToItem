# StarRupture-Plugin-GoToItem

A StarRupture plugin built on the StarRupture ModLoader. Search for an item, a building, an ore deposit and more, tick it, and the plugin points you to it: on the full map and on your screen.

**Target:** Game client, plus a headless server build for multiplayer

**Requires:** ModLoader 1.24.0 or newer ([StarRupture-ModLoader](https://github.com/StarRupture-ModLoader/StarRupture-ModLoader)). It is the first release with the image library the icons come from.

**Works with:** these mods use Go to Item when it is installed and turned on, and do nothing without it. [Production Viewer](https://github.com/StarRupture-ModLoader/StarRupture-Plugin-ProductionViewer) has a **Go** button on its production rows. [Codex](https://github.com/StarRupture-ModLoader/StarRupture-Plugin-Codex) has a **Go** button on the recipe tab and Track boxes in its search. [WAILA](https://github.com/StarRupture-ModLoader/StarRupture-Plugin-WAILA) marks the building you aim at when you press its Go To Target key (End by default). A place another mod marks (WAILA's middle-click, for example) stays until you untick it. Places are not saved, and loading a world clears them.

![The Go to Item window: a search, a tracked item and its locations](images/gti-source-picker.png)

---

## How to Use

1. Press `Shift+T` (rebindable in the plugin's settings page) to open **Go to Item**. `Shift+T` or `Esc` closes it.
2. Type in the search box. Each result shows its distance and a **Track** checkbox. Tick as many as you like, up to 64 at once. Each gets a color (seven colors, reused past that), shown in the Tracked list under the search box. The list shows how many you track ("Tracking 12") and the whole window scrolls when it gets long. Untick to stop tracking, or click **Untrack all** next to the "Tracking" heading (it shows while you track something, asks "Untrack all N?" and untracks everything on Yes). At 64, the boxes that are left unticked turn grey and say to untrack one first. The search finds every item, and each one names the station that makes it, such as "Furnace (Tier 1)". Results are ordered by how well the name fits what you typed: an exact name, then names that start with it, then names with a word that starts with it, then names that hold it inside a word, and last the items that match only through their station or kind. Type several words ("ti bar") and a result has to match all of them. The **X** at the right end of the search box clears what you typed. Drag the right edge of the window to make it wider or narrower: long names and locations are cut with "..." when they do not fit. The window's height follows its content, up to the room on screen, and the window scrolls past that. With **Auto height** off (see the settings below), drag the bottom edge or a corner to set the height instead: the window scrolls when it is shorter than its content. The window keeps its size the next time you open it.
3. Look around in the world. Every tracked target has a locator: its icon, the distance under it, and an arrow that points to it. A target with several ticked locations gets one locator for each, all in its color. When the target is off screen, the locator sits at the screen edge and the arrow points the way to turn. It works on foot and while flying the drone. It draws above other mod windows, and it hides while a game menu, the map or the Go to Item window is open.

   ![Two locators on screen: each tracked item's icon, its distance and an arrow. The one at the right edge points the way to turn.](images/gti-locators.png)

4. Look at the full map: every location of a tracked target has a mark, the icon on a big colored circle. The locations that have a locator are drawn bigger, and the ones you ticked get an extra ring in the target's color. You can also click on the map: **Ctrl+click** a mark or a game icon to track or untrack it. On a Go to Item mark it turns that location's locator on or off (the last one untracks the target). On a building, point of interest, dead body, drone, map pin or player icon it tracks that spot, and a second Ctrl+click untracks it. At 64, the text "You're tracking 64 already. Untrack one first." shows next to the mouse for a moment. With **Hide locations in fog** on, icons in fog cannot be clicked. The map's hint bar shows **Ctrl + click: Track / Untrack** next to the game's own hints, so you can see it is there.

   ![The full map with tracked targets: each location's mark is the item's icon on a circle in its color](images/gti-map.jpg)

5. A target points at its nearest location. To point at others, click **Locations** on its row in the Tracked list. Each location has a checkbox: tick as many as you like and each gets its own locator and map mark. **Only** picks one location and drops the rest. Tick **Nearest** to go back. Each pick counts toward the 64. Picks last the session: they are not saved, and a plugin reload drops them.
6. Three other settings are on the **Config** tab of the Mod Loader window. **Hide locations in fog** (on by default) leaves out locations in parts of the map you have not explored yet. They get no locator, no map mark and do not count as the nearest. They come back as you uncover the map. Turn it off to see every location. With the setting on, buildings whose known locations are all in fog can't be tracked from Codex until one is uncovered. When the game does not give the plugin your map fog, nothing is hidden. In multiplayer the server picks the 16 nearest locations before the fog is applied, so a target whose 16 nearest are all in fog shows no location. **Tracker size (%)** (50 to 200, 100 by default) scales the whole locator: icon, arrow and distance. **Auto height** (on by default) makes the window's height follow its content. Turn it off to drag the bottom edge or a corner and keep the height you set. With it on, only the right edge drags, for the width.

### Turning parts off

The same Config tab has a **Features** section with seven switches, all on by default. A change applies within a few seconds, with no reload. Turning a part off deletes nothing you have saved.

| Switch | Turned off |
|---|---|
| `Locators` | No on-screen markers. |
| `MapMarks` | No marks on the full map, no **Ctrl+click** and no map hint. |
| `CargoReceivers` | Cargo Receivers are not listed. |
| `StandingMachines` | Machines that are full, idle or stalled are not listed for that reason. |
| `MapEntries` | Buildings, points of interest, dead bodies, drones, map pins and other players are not listed, and **Ctrl+click** on their map icons does nothing. Ones you already track stay in the Tracked list with no location, marker or map mark. |
| `OreDeposits` | Ore deposits are not listed. Ore you already track stays in the Tracked list with no location, marker or map mark. |
| `PublicApi` | Other mods cannot ask Go to Item for anything, so their Go buttons hide. Its own window works as usual, and places they already marked stay until you untick them. |

Locations you ticked under **Locations** come back when you turn `MapEntries` or `OreDeposits` on again. A ticked Cargo Receiver or full, idle or stalled machine keeps its marker and map mark while its switch is off, until you untick it.

Machines that make an item are always listed, so one that finished a craft this session stays listed even with `StandingMachines` off.

A dedicated server has three of these: `CargoReceivers`, `StandingMachines` and `PublicApi`. With one of the first two off on the server, or on a host, nobody who joins gets those locations, apart from ones already ticked. With it on there, you see them even if your own switch is off. `PublicApi` on a server only affects other mods running on the server.

### What you can track

- **Items**, at the machines that make them. A tracked item leads to the machine that made it, such as the Compounder, named with its station and your base name when you gave the base one. Cargo Receivers set to receive the item are listed too, as "Cargo Receiver", with the base name when you gave the base one. Machines and receivers of the same item are separate locations, nearest first.
- **Map entries**: buildings, points of interest you have found, dead bodies, drones, your own map pins and other players.
- **Ore deposits** across the loaded world, not only the ones nearby. On a game version the loader has no full ore data for yet, only the deposits around you are listed.

Map targets belong to the world you tracked them in. When you load another world, the map targets from the old one are dropped. Tracked items and ore stay across worlds. Your tracked items, map targets and ore are saved, and tracked again the next time you start the game. When you join someone's server, map targets from other servers are not dropped on their own, because a joined client cannot tell servers apart: click **Untrack all** to clear them.

A machine shows up when it is set to make the item or holds it in its output, whether running, full or idle. An item also becomes known once a machine has produced it this session, or once a Cargo Receiver is set to receive it. Right after loading a save, a freshly tracked item can take a moment to show its locator.

---

## Multiplayer

The host or dedicated server needs Go to Item too. If the server does not have Go to Item, or has it turned off, your tracked items show "Server needs Go to Item" in place of their location (only tracked items; the search list and map and ore entries are unchanged). Items come from the server: your client sends the items you track, and the server answers with where they are. When an item is in more than 16 places, you get the 16 nearest to you, plus the one you picked. Because the server answers only for tracked items, an item you have not ticked shows no distance in the search list. Map entries and ore deposits are found on your own game, with no help from the server. A joined client lists the ore its own game has loaded, which is the area around it. On a dedicated server, use the server download from the release page (`GoToItem-Server.dll`, saved as `GoToItem.dll` in the server's `Plugins\` folder). It has no window of its own.

0.1.1 and 0.1.2 work together when the player's side and the server both run ModLoader 1.27.0 or newer. Otherwise, update Go to Item on both.

---

## For Plugin Authors

Other mods can ask Go to Item to track a target with `plugin_go_to_item.h` (API version 3) from the plugin SDK. The header is the whole API, there is nothing to link. A target is a kind plus a key: `GOTO_KIND_ITEM` with an item key, `GOTO_KIND_MAP` with a key like `poi.Cave` or `building.BaseCore`, `GOTO_KIND_ORE` with `ore.<resource>`. `CanTrack` answers for items.

Here is a Go button for one item. The tick does the calling and the draw callback only reads and writes atomics, because the loader can reload Go to Item while the game runs.

```cpp
#include "plugin_go_to_item.h"

static std::atomic<bool> s_showGo{false};
static std::atomic<bool> s_goClicked{false};

void OnTick(float)                                   // engine tick: game thread
{
    bool show = false;
    if (const GoToItemApi* go = GoToItem::GetIfOn()) // null: not installed or turned off
    {
        if (GOTOITEM_HAS(go, TrackTarget))           // an older Go to Item has no TrackTarget
        {
            const int32_t can = go->CanTrack(kItemKey);
            show = can == GOTO_OK || can == GOTO_NO_LOCATION_YET;
            if (s_goClicked.exchange(false) && show)
                go->TrackTarget(GOTO_KIND_ITEM, kItemKey);
        }
    }
    else
        s_goClicked = false;
    s_showGo = show;
}

void DrawGo(IModLoaderImGui* imgui)                  // UI callback: no Go to Item calls
{
    if (s_showGo && imgui->Button("Go"))
        s_goClicked = true;
}
```

Take the table again for each use and do not keep it: a reload frees the DLL it points into. `ListSources` and `ListTargetSources` are game thread only, as the header says, and **Hide locations in fog** applies to their lists, tracked or not. `ResultToString` gives a short reason for a non-OK result. The header explains the rest, including how to mark a single place with `TrackPlace`.

A player can turn parts of Go to Item off. With its `PublicApi` switch off, calls that return a result give `GOTO_OFF`, as when Go to Item is turned off, and `GetIfOn()` returns null. Tracking a map or ore target whose switch (`MapEntries` or `OreDeposits`) is off gives `GOTO_FEATURE_OFF`, the same result as on a game version without the data, so hide or grey out your button for both.

### Showing the search list

API version 3 adds `SearchRows`, the rows Go to Item's own window lists for a search, in the same order, and `AddTargetPick` / `RemoveTargetPick` to tick one location of a target. `plugin_go_to_item_rows.h` draws those rows the same way Go to Item does: the tick, the icon, the name with its dim hint, and the distance. Check `GOTOITEM_HAS(go, RemoveTargetPick)` first, because an older Go to Item does not have them.

Same rule as above: the API is called from the tick, never from the draw callback. The tick copies the rows, the draw callback draws the copy and records a click, and the next tick runs the click.

```cpp
#include "plugin_go_to_item.h"
#include "plugin_go_to_item_rows.h"

static std::mutex s_lock;
static std::vector<GoToSearchRow> s_rows;            // the copy the draw callback reads
static GoToItemRows::Action s_click;                 // set by the draw callback

void OnTick(float)                                   // engine tick: game thread
{
    std::lock_guard<std::mutex> lock(s_lock);
    s_rows.clear();
    const GoToItemApi* go = GoToItem::GetIfOn();
    if (!go || !GOTOITEM_HAS(go, RemoveTargetPick))  // not installed, off, or older than the search list
        return;

    if (s_click.op == GoToItemRows::Action::Op::Track)
        go->TrackTarget(s_click.kind, s_click.key.c_str());
    else if (s_click.op == GoToItemRows::Action::Op::Untrack)
        go->UntrackTarget(s_click.kind, s_click.key.c_str());
    s_click = GoToItemRows::Action();

    uint32_t total = 0;
    s_rows.resize(20);
    if (go->SearchRows("", GOTO_KIND_BIT(GOTO_KIND_ITEM), s_rows.data(),
                       sizeof(GoToSearchRow), 20, &total) == GOTO_OK)
        s_rows.resize(std::min<uint32_t>(total, 20));
    else
        s_rows.clear();                              // not ready yet: try again next tick
}

void DrawList(IModLoaderImGui* imgui, IPluginHooks* hooks)   // UI callback: no Go to Item calls
{
    std::lock_guard<std::mutex> lock(s_lock);
    const float rowHeight = GoToItemRows::RowHeight(imgui, hooks);
    for (const GoToSearchRow& r : s_rows)
    {
        GoToItemRows::Row row;
        row.kind = r.kind;
        row.key = r.key;
        row.name = r.displayName;
        row.hint = r.hint;
        row.iconId = r.iconId;
        row.nearestMeters = r.nearestMeters;
        row.tracked = (r.flags & GOTO_ROW_TRACKED) != 0;
        row.full = (r.flags & GOTO_ROW_FULL) != 0;

        imgui->PushIDStr(r.key);
        imgui->SelectableFull("##row", false, 0, 0.0f, rowHeight);
        GoToItemRows::DrawResultRow(imgui, hooks, r.key, row, rowHeight, "Untrack one first.", s_click);
        imgui->PopID();
    }
}
```

`DrawLocations` draws the locations of a tracked target (read them with `ListTargetSources`), and `DrawSearchField` draws the search box with its clear button. The header comment at the top of `plugin_go_to_item_rows.h` explains both.

---

## Building

You need Windows with Visual Studio 2022 (or its Build Tools) with the C++ tools (v143) and a Windows 10 SDK. The plugin builds for x64.

The build expects the two SDKs next to this repo. For example:

```powershell
git clone https://github.com/StarRupture-ModLoader/StarRupture-Plugin-GoToItem.git
git clone https://github.com/AlienXAXS/StarRupture-Plugin-SDK.git
git clone https://github.com/AlienXAXS/StarRupture-Game-SDK.git
cd StarRupture-Plugin-GoToItem
tools\Build.ps1
```

This builds the client and server DLLs into `build\Client Release\Plugins\` and `build\Server Release\Plugins\`, then runs the tests. If your SDKs are somewhere else, pass `-GameSdkRoot` and `-PluginSdkRoot`. `.github/workflows/release.yml` names the SDK refs releases are built from.

| Option | What it does |
|---|---|
| `-Mode Dev` | The default: an incremental build. |
| `-Mode Release -Version 0.2.0` | A clean rebuild with the checks below. It refuses a `-dev` version, so give the release number if the `version` file has one. |
| `-Strict` | Level 4 warnings, as errors, on this plugin's own files. Works with either mode. |

A Release build also runs:

- `tools\check-source.ps1`, which lists problems in the source. A missing doc comment fails it and the Release build; other findings do not. It reads extra patterns, one regular expression per line, from the file named by the optional `SOURCE_CHECK_WORDS` environment variable.
- `tools\format-check.ps1`, which fails the build on a formatting finding. It is skipped when clang-format is not on your PATH.
- `doxygen Doxyfile`, skipped when Doxygen is not on your PATH.

Code style is in [docs/STYLE.md](docs/STYLE.md).

## Running the tests

```powershell
tools\Build.ps1 -Test
```

This builds and runs every `tests\*_test.cpp` without building the plugin. It needs only the Plugin SDK.

## License

MIT, see [LICENSE](LICENSE).

---

## Credits

Author: [@msantoro12](https://github.com/msantoro12), creator of [StarRupture Planner](https://starrupture.goodstuff.software)

Based on the Go feature in [AlienX's Production Viewer](https://github.com/StarRupture-ModLoader/StarRupture-Plugin-ProductionViewer), since rebuilt into its own mod.
