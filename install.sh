#!/bin/bash

# Install Omamove for the current user, or update it: the packages it needs to
# build, the app in ~/.local, its app grid entry, and its icon in the theme's
# colors. Run from a checkout, it builds that checkout; piped from curl, it keeps
# a checkout of its own in ~/.local/share/omamove/source. Running it again
# updates it.

set -euo pipefail

REPO=https://github.com/mlive1992/omamove
here=$(dirname "$(readlink -f "${BASH_SOURCE[0]:-/dev/null}")")
if [[ -f $here/CMakeLists.txt && -f $here/src/Main.qml ]]; then
  SRC=$here
else
  SRC=$HOME/.local/share/omamove/source
  if [[ -d $SRC/.git ]]; then
    git -C "$SRC" pull --ff-only --quiet
  else
    mkdir -p "$(dirname "$SRC")"
    git clone --quiet --depth 1 "$REPO" "$SRC"
  fi
fi

missing=()
for pkg in age base-devel cmake libarchive pkgconf qt6-base qt6-declarative qt6-svg qt6-wayland xdg-desktop-portal zstd; do
  pacman -Q "$pkg" &>/dev/null || missing+=("$pkg")
done
((${#missing[@]} == 0)) || omarchy pkg add "${missing[@]}"

echo "Building Omamove…"
"$SRC/bin/build" >/dev/null

# Omarchy draws its own apps' icons in the theme's colors from templates in each
# icon set. Omamove's join the user's sets; a drawing already there is kept.
for set in papercraft arcade; do
  dest=$HOME/.config/omarchy/icons/$set/omamove.svg.tpl
  if [[ ! -e $dest ]]; then
    mkdir -p "$(dirname "$dest")"
    cp "$SRC/share/icons/$set/omamove.svg.tpl" "$dest"
  fi
done

# Omarchy links its drawing only where no icon file is yet, and the install keeps
# a link it finds, so the drawing goes first. A plain icon from an older install
# gives way to it.
icon=$HOME/.local/share/icons/hicolor/scalable/apps/omamove.svg
[[ -L $icon ]] || rm -f "$icon"
command -v omarchy-theme-set-icons &>/dev/null && omarchy-theme-set-icons || true

cmake --install "$SRC/build" --prefix "$HOME/.local" >/dev/null
update-desktop-database "$HOME/.local/share/applications" &>/dev/null || true

echo "Installed. Open Omamove from the app grid (Super+Alt+Space), or run omamove."
