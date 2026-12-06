# AGENTS.md

**hyprdecor**: C++ window decoration plugin for `hyprlerp` (title bars, window buttons, adaptive tinting, genie minimize, and window motion).

## Map & Verify

| Area | Path | Verify |
| --- | --- | --- |
| Plugin source | `src/` | `bash build.sh --build-only` |
| Unit tests | `tests/` | `bash tests/run.sh` |

## Anti-Slop Rules

- **No banners or Doxygen walls**: never write `// ── ... ──`, `/* === ... === */`, or `/*! ... */` prose blocks restating function signatures.
- **Comment *why*, never *what***: one short line only for compositor ABI quirks, math invariants, or coordinate spaces.
- **Reuse shared helpers**: use `HookHelper.hpp`, `StateFile.hpp`, `WindowLookup.hpp`, and `Style::isLight()` instead of duplicating hook/file/math boilerplate.
- **Zero dead code & zero warnings**: drop unused headers, `#ifdef` branches, fields, and glyphs immediately; keep the build at `0` compiler warnings.
- **No doc sprawl**: do not add new `.md` files unless asked.

## Invariants

1. **Clean `hyprlerp` build**: `hyprdecor` targets `hyprlerp` only; do not reintroduce stock-Hyprland emulation hacks.
2. **No personal paths or secrets** in source or scripts.
3. **Live reload**: build with `bash build.sh`, then `hyprctl plugin unload/load` and `hyprdecor-apply`; never kill the compositor.
4. **Evidence only**: run `bash tests/run.sh` and `bash build.sh --build-only` before reporting done. Commit only when asked.
