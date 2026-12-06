# hyprdecor

C++ window decoration plugin for [`hyprlerp`](https://github.com/thelerp/hyprlerp) in [Lerp](https://github.com/thelerp). Adds compositor-side title bars, traffic-light buttons, per-app tinting, genie minimize, and window motion.

Not affiliated with Hyprland or hyprwm.

## Requirements

- [`hyprlerp`](https://github.com/thelerp/hyprlerp) headers via `pkg-config hyprland`
- `g++` with C++23 support (unit tests need C++20)
- `pkg-config`, `pixman-1`, `libdrm`, `libinput`, `libudev`, `wayland-server`, `xkbcommon`, `lua5.5`

## Build

Compile only:

```sh
bash build.sh --build-only
```

Build and install into `${XDG_DATA_HOME:-$HOME/.local/share}/hyprdecor/lerp/hyprdecor.so`:

```sh
bash build.sh
```

Rebuild only when headers, ABI, or plugin sources changed, then reload and re-apply options:

```sh
bash build.sh --if-stale
```

`--if-stale` looks for `hyprdecor-apply` in `$XDG_BIN_HOME`, `$HOME/.local/bin`, then `${LERP_DIR:-../lerp}/bin`.

## Related repos

- [`lerp`](https://github.com/thelerp/lerp) (`../lerp`): session config, installer, and helper scripts (`LERP_DIR`)
- [`hyprlerp`](https://github.com/thelerp/hyprlerp) (`../hyprlerp`): Hyprland fork with native window support
- [`core`](https://github.com/thelerp/core) (`../core`): shared QML services and C++ `SettingsCore` modules
- [`mac`](https://github.com/thelerp/mac) (`../mac`): Quickshell desktop shell, settings app, lock screen, and greeter UI
- [`greeter`](https://github.com/thelerp/greeter) (`../greeter`): `greetd` Wayland greeter backend

## Test

Offline C++20 unit tests (no Hyprland headers needed):

```sh
bash tests/run.sh
```

## License

`GPL-3.0-or-later`, see [`LICENSE`](LICENSE), [`AUTHORS.md`](AUTHORS.md), and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
