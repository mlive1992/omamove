#!/bin/bash

# Remove what install.sh put in place: the app, its app grid entry, its icons,
# and the checkout it kept. What a restore saved to undo it, in
# ~/.local/state/omamove, stays, and so do packages on your drives.

set -euo pipefail

SRC=$HOME/.local/share/omamove/source

rm -f "$HOME/.local/bin/omamove" "$HOME/.local/share/applications/omamove.desktop"
rm -rf "$HOME/.local/share/licenses/omamove"

# The icon templates go only if they are still the ones Omamove brought.
for set in papercraft arcade; do
  tpl=$HOME/.config/omarchy/icons/$set/omamove.svg.tpl
  ours=$SRC/share/icons/$set/omamove.svg.tpl
  [[ -f $ours ]] || ours=$(dirname "$(readlink -f "${BASH_SOURCE[0]:-/dev/null}")")/share/icons/$set/omamove.svg.tpl
  if [[ -f $tpl && -f $ours ]] && cmp -s "$tpl" "$ours"; then
    rm "$tpl"
    rmdir --ignore-fail-on-non-empty "$(dirname "$tpl")"
  fi
done

# Redrawing drops the drawn icon and its link; a plain icon from the install goes by hand.
command -v omarchy-theme-set-icons &>/dev/null && omarchy-theme-set-icons || true
icon=$HOME/.local/share/icons/hicolor/scalable/apps/omamove.svg
[[ -L $icon ]] || rm -f "$icon"

# The checkout and the diagnostic logs.
rm -rf "$HOME/.local/share/omamove"
update-desktop-database "$HOME/.local/share/applications" &>/dev/null || true

echo "Omamove is removed. What a restore kept to undo it is still in ~/.local/state/omamove."
