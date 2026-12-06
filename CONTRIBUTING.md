# Contributing to hyprdecor

Contributions to `hyprdecor` that keep the plugin clean, self-contained, and aligned with `hyprlerp` (`../hyprlerp`) are welcome.
Changes to session helpers or Hyprland config belong in `../lerp`; shared services belong in `../core`; shell UI changes belong in `../mac`.

## Code style

- Follow `.editorconfig` (UTF-8, LF line endings, 4-space indentation, final newline).
- C++: C++20/C++23 style matching existing files in `src/`. Keep pure geometry, ordering, and parsing helpers in header-only utilities such as `src/WindowMath.hpp` so they remain unit-testable without Hyprland headers.
- Shell scripts: keep `tests/run.sh` POSIX `sh`-compatible; use `bash` only where arrays or `[[ ]]` are needed (`build.sh`).
- Commits: use `area: short message` (for example, `titlebar: fix hover hit-test`, `build: detect hyprlerp headers`, `tests: cover placement clamp`).

## Testing

Run the offline unit test suite before submitting changes:

```sh
sh tests/run.sh
```

If Hyprland development headers are installed, verify a full plugin compile without modifying your session:

```sh
bash build.sh --build-only
```

Check shell syntax on script edits:

```sh
bash -n build.sh
sh -n tests/run.sh
```

Do not commit build artifacts (`build/`, `*.so`, `*.o`) or machine-specific paths.
