# Go to Item code style

Short rules for C++ in this repo. Tools: `.clang-format` (layout), `.editorconfig` (editors), `Doxyfile` (API docs), `tools/check-source.ps1` (source check), `tools/format-check.ps1` (format check).

## Doc comments

Doxygen `///`.

- Every declaration in a header has one. So does every function in a .cpp, file-local helpers included (keep those brief), unless a header already documents it or it is an `override`.
- Each comment has a one-sentence summary line, then as needed:
  - `@param` and `@return` where not obvious;
  - `@pre` for preconditions;
  - `@note` for the thread or phase contract, for example `Game thread only.`
- Say what a caller must know: what a failure return means (`null`, `false`, `-1`) and why a non-obvious rule exists. Do not repeat the name or restate the code.
- Every source file outside `tests/` opens with `/// @file` and a short paragraph on what it holds. It goes before the includes: first in a .cpp, first or right after `#pragma once` in a header. The check looks in the first 20 lines.
- `tools/check-source.ps1` reports a source file without `/// @file` and a function with no `///` directly above it. Either one fails the check, and with it a Release build.

Header function:

```cpp
/// Tells whether a world point is on ground the player has not uncovered.
/// @param x World position, cm.
/// @param y World position, cm.
/// @return False also when the fog mask cannot be read or the point is off the map, so nothing is hidden on a doubt.
/// @note Game thread only.
bool IsFogged(double x, double y);
```

File-local helper in a .cpp:

```cpp
/// Saves a config value only when it differs from the last one written.
static void WriteIfChanged(Written& last, const char* name, const std::string& value)
```

## Names

- Files: `snake_case`, named for what they hold. Sources in `GoToItem/Go To Item/` start with `gotoitem_` (`gotoitem_fog.h`); the loader entry points are in `GoToItem/Plugin Core/`. Tests are `tests/<name>_test.cpp`.
- Types and enums: `PascalCase`. Enumerators `PascalCase`.
- Functions: verb-first `PascalCase` (`MakeGrid`, `LocateCell`). Predicates start `Is`, `Has` or `Can`.
- Constants: `kPascalCase`.
- Locals, parameters and struct members: `camelCase`.
- Mutable namespace-level state in a .cpp: `g_camelCase` (most of the code; the `s_` names move to `g_` when touched).
- Private members of a class: `m_camelCase`. Plain structs carry no prefix.
- Namespaces: `GoToItemTopic`, `PascalCase` (`GoToItemFog`, `GoToItemState`).
- No unexplained abbreviations. Allowed: UE, UI, and the game terms below.

## Layout

`.clang-format` holds it: tabs (width 4) for indentation and spaces for alignment, Allman braces, aligned declarations and trailing comments, 140 columns. Include order is left as written, because it matters in places. The whole tree follows `.clang-format`, and `tools/format-check.ps1` checks every source file in Release builds.

## API docs

`doxygen Doxyfile` writes HTML to `build/docs/html/` (ignored by git).

## Glossary

| Term | Meaning |
|---|---|
| target | Something the player tracks: an item, a map entry or an ore. |
| location | One spot where a target can be found. |
| locator | The on-screen icon, distance and arrow for a tracked location. |
| mark | A tracked location's icon on the full map. |
| place | A spot or actor another mod asks Go to Item to mark. |
| version object map (version map) | The per-game-version data the loader serves, which plugins look up by name. |
