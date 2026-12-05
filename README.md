# hyprdecor

Lerp's C++ window decoration plugin for Hyprland.
It provides compositor-side title bars and window chrome, pointer interactions, per-app bar tinting, genie minimize animation, workspace mode helpers, and window motion.

Not affiliated with Hyprland or hyprwm.

## Requirements

- Hyprland **>= 0.57** (with development headers discoverable via `pkg-config hyprland`)
- A C++23-capable `g++` compiler (unit tests require only C++20)
- Build dependencies: `pkg-config`, `pixman-1`, `libdrm`, `libinput`, `libudev`, `wayland-server`, `xkbcommon`, `lua5.5`

## `LERP_NATIVE` mode on `hyprlerp`

`build.sh` automatically detects whether the active `hyprland` headers belong to `hyprlerp` via `pkg-config --variable=lerp_native hyprland`, falling back to probing `WindowBackend.hpp` for native Lerp window support (`hasPendingResize`) on older installs.

- On **`hyprlerp`**, the plugin compiles with `-DLERP_NATIVE`, omits modules handled natively by the compositor (`Placement.cpp`, `ResizeSync.cpp`, `Zoom.cpp`, `Stacking.cpp`, `ClientState.cpp`), and installs to `${XDG_DATA_HOME:-$HOME/.local/share}/hyprdecor/lerp/hyprdecor.so`.
- On **stock Hyprland**, the full plugin is built and installed to `${XDG_DATA_HOME:-$HOME/.local/share}/hyprdecor/hyprdecor.so`.

Stock and `hyprlerp` builds stay isolated so sessions never load the wrong ABI.

## Build

Compile without touching user data directories or a running compositor:

```sh
bash build.sh --build-only
```

Build and install into `${XDG_DATA_HOME:-$HOME/.local/share}/hyprdecor` (or `.../hyprdecor/lerp` on `hyprlerp`):

```sh
bash build.sh
```

Rebuild only when Hyprland headers, runtime ABI, or plugin sources have changed, then load and re-apply options in the active session:

```sh
bash build.sh --if-stale
```

When `--if-stale` refreshes plugin options, it looks for `hyprdecor-apply` in `$XDG_BIN_HOME/hyprdecor-apply`, then `$HOME/.local/bin/hyprdecor-apply`, and finally `${LERP_DIR:-../lerp}/bin/hyprdecor-apply`.
Set `LERP_DIR` if your `lerp` checkout is not a sibling directory.

## Sibling repositories

This repository is part of the [Lerp](https://github.com/thelerp) desktop stack and expects sibling checkouts by default:

- [`lerp`](https://github.com/thelerp/lerp) (`../lerp`) — session configuration, installer, and helper scripts (override with `LERP_DIR`)
- [`hyprlerp`](https://github.com/thelerp/hyprlerp) (`../hyprlerp`) — Lerp's Hyprland fork with native window support
- [`core`](https://github.com/thelerp/core) (`../core`) — shared QML services and native C++ `SettingsCore` modules
- [`mac`](https://github.com/thelerp/mac) (`../mac`) — macOS-inspired Quickshell desktop shell, settings app, and lock screen

If `hyprdecor` itself is checked out outside the sibling layout, set `HYPRDECOR_DIR` when running scripts from `../lerp`.

## Test

Run the offline C++20 unit tests (no Hyprland headers or compositor required):

```sh
bash tests/run.sh
```

## License

GNU General Public License v3.0 or later (`GPL-3.0-or-later`) — see [`LICENSE`](LICENSE), [`AUTHORS.md`](AUTHORS.md), and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
