#!/usr/bin/env bash
set -euo pipefail
# Fix sort/glob order so stamps match across Hyprland and interactive locales.
export LC_ALL=C

root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
src="$root/src"
dest="${XDG_DATA_HOME:-$HOME/.local/share}/hyprdecor"
hypr_version="$(pkg-config --modversion hyprland)"
hypr_headers=""
for include_flag in $(pkg-config --cflags-only-I hyprland); do
    include_dir="${include_flag#-I}"
    if [[ -f "$include_dir/src/plugins/PluginAPI.hpp" ]]; then
        hypr_headers="$include_dir"
        break
    fi
done
[[ -n "$hypr_headers" ]] || { echo "Hyprland headers not found" >&2; exit 1; }
# Keep hyprlerp builds separate from stock Hyprland builds.
lerp_native=""
pc_lerp_native="$(pkg-config --variable=lerp_native hyprland 2>/dev/null || true)"
if [[ "$pc_lerp_native" == 1 ]] \
    || { [[ -z "$pc_lerp_native" ]] && grep -q 'hasPendingResize' "$hypr_headers/src/desktop/view/window/WindowBackend.hpp" 2>/dev/null; }; then
    lerp_native=1
    dest="$dest/lerp"
fi
stamp="$dest/built-for"
# hyprlerp handles placement, maximize, stacking, minimize, and resize sync natively.
sources=()
for f in "$src"/*.cpp; do
    if [[ -n "$lerp_native" ]]; then
        case "$(basename "$f")" in Placement.cpp | ResizeSync.cpp | Zoom.cpp | Stacking.cpp | ClientState.cpp) continue ;; esac
    else
        case "$(basename "$f")" in NativeWindow.cpp) continue ;; esac
    fi
    sources+=("$f")
done
headers_hash="$(find "$hypr_headers" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum | cut -d' ' -f1)"
runtime_abi="$(hyprctl version 2>/dev/null | sed -n 's/^Version ABI string: //p' | head -n 1 || true)"
built_for="$hypr_version $headers_hash ${runtime_abi:-offline} $(cat "$src"/*.cpp "$src"/*.hpp | sha256sum | cut -d' ' -f1)"

# Match Hyprland's Lua 5.5 runtime ABI (avoid linking lua5.4 against a Lua 5.5 lua_State*).
lua_pc=""
for candidate in lua55 lua5.5 lua-5.5 lua; do
    if pkg-config --exists "$candidate" && pkg-config --atleast-version=5.5 "$candidate" 2>/dev/null; then
        lua_pc="$candidate"
        break
    fi
done
if [[ -z "$lua_pc" ]]; then
    echo "Lua 5.5 pkg-config package not found (required by Hyprland 0.57+)" >&2
    exit 1
fi

compile() {
    # shellcheck disable=SC2046 # pkg-config's flags are meant to split
    g++ -shared -fPIC -O2 -std=c++2b --no-gnu-unique -Wall ${lerp_native:+-DLERP_NATIVE} \
        $(pkg-config --cflags pixman-1 libdrm hyprland libinput libudev wayland-server xkbcommon "$lua_pc") \
        "${sources[@]}" -o "$1" $(pkg-config --libs "$lua_pc")
}

# Compile only without touching user data or a running compositor.
if [[ "${1:-}" == --build-only ]]; then
    work="$(mktemp -d)"
    trap 'rm -rf "$work"' EXIT
    echo "building hyprdecor for Hyprland ${hypr_version} (build only)"
    compile "$work/hyprdecor.so"
    echo "built $work/hyprdecor.so"
    exit 0
fi

load_if_missing() {
    [[ -n "${HYPRLAND_INSTANCE_SIGNATURE:-}" ]] || return 0
    local hyprland plugins
    hyprland="$(pidof -s Hyprland || true)"
    [[ -n "$hyprland" && "$(readlink "/proc/$hyprland/exe")" != *"(deleted)" ]] || return 0
    plugins="$(hyprctl plugin list)" || return 1
    if ! grep -q '^Plugin hyprdecor ' <<< "$plugins"; then
        hyprctl plugin load "$dest/hyprdecor.so" >/dev/null
    fi
}

apply_options() {
    # hyprland.lua runs before the plugin exists on first login; re-apply options now.
    local candidate
    for candidate in \
        "${XDG_BIN_HOME:+$XDG_BIN_HOME/hyprdecor-apply}" \
        "$HOME/.local/bin/hyprdecor-apply" \
        "${LERP_DIR:-$root/../lerp}/bin/hyprdecor-apply"; do
        if [[ -n "$candidate" && -f "$candidate" && -x "$candidate" ]]; then
            "$candidate" >/dev/null 2>&1 || true
            return 0
        fi
    done
}

if [[ "${1:-}" == --if-stale ]]; then
    if [[ -e "$dest/hyprdecor.so" && "$(cat "$stamp" 2>/dev/null)" == "$built_for" ]]; then
        load_if_missing
        apply_options
        exit 0
    fi
    notify() { notify-send -a hyprdecor "$@" 2>/dev/null || true; }
    if ! "${BASH_SOURCE[0]}"; then
        notify "The window plugin could not be rebuilt for Hyprland ${hypr_version}" \
            "See journalctl --user -t hyprdecor, or run ~/.local/bin/build-hyprdecor."
        exit 1
    fi
    # Skip loading if already loaded or the running Hyprland binary was replaced on disk.
    if ! load_if_missing; then
        notify "The window plugin was rebuilt but could not be loaded" \
            "See journalctl --user -t hyprdecor for the error."
        exit 1
    fi
    apply_options
    notify "The window plugin was rebuilt for Hyprland ${hypr_version}"
    exit 0
fi

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
echo "building hyprdecor for Hyprland ${hypr_version}"

compile "$work/hyprdecor.so"
# Atomic rename keeps the running compositor's mapped copy intact.
install -Dm755 "$work/hyprdecor.so" "$dest/hyprdecor.so.new"
mv "$dest/hyprdecor.so.new" "$dest/hyprdecor.so"
printf '%s\n' "$built_for" > "$stamp.new"
mv "$stamp.new" "$stamp"
echo "installed -> $dest/hyprdecor.so"
