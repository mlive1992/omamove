# Omamove

Move your setup to a new Omarchy install. On the old machine, Omamove scans what you have and packs what you choose (files, Omarchy and app settings, AI agent history, and the list of apps, plugins and themes to reinstall) into one package on a USB stick or another disk. On a fresh Omarchy install, it opens that package and restores it step by step, with a snapshot first and an undo afterwards.

![Choosing what to bring](screenshot.png)

## How it works

- **Pack** scans your home, groups what it finds (personal files, Omarchy and Hyprland settings, app
  settings, AI agents, browsers, other folders, secrets) and writes what you tick into one folder:
  an index, parts of about 4 GB each (tar + zstd, safe on FAT32), and a `README.txt` with the commands to
  open it by hand. Nothing on the computer is changed. Encryption (age, with your password) is
  optional, and needed for keys, tokens and saved logins. Packing that stops carries on from the last
  checked part.
- **Restore** checks every part first, then goes step by step: a safety snapshot, apps (installed with
  Omarchy's own commands, one sudo password asked once and kept in memory only), plugins and themes,
  settings, personal files, and secrets. A different username is fine: paths in settings are
  rewritten. Settings that bring Hyprland errors can be taken back, and the whole restore can be
  undone. A restore that stops carries on where it was.
- Never copied: the boot menu, snapshots, fingerprints, disk layout and the graphics card setup. They're
  written down in the package instead. Nothing from a package is run while restoring.

## Requirements

Omarchy 4.6 or newer within 4.x, with Qt 6 (part of Omarchy). Packages use `age` for optional encryption.

## Build and test

```bash
bin/build
bin/test
```

To try it in the app launcher before it is packaged:

```bash
cmake --install build --prefix ~/.local
```

## Shortcuts

| Key | Action |
|---|---|
| `P` | Pack this computer |
| `R` | Restore from a package |
| `↑` `↓` | Move through the list |
| `Space` | Tick or untick the selected line |
| `←` `→` | Close or open a group |
| `V` | Look inside the selected settings row |
| `S` | Choose where to save the package; while restoring, skip the rest of a step |
| `E` | Turn encryption on or off |
| `Ctrl+Enter` | Pack |
| `Enter` | Run the restore step, or go on to the next |
| `G` | Go on without a snapshot |
| `T` | Take the restored settings back |
| `D` | Show the details of Omarchy's commands |
| `F` | Show the files whose paths are rewritten |
| `O` | Open the full restore report |
| `U` | Undo the restore |
| `Esc` | Go back |
| `?` | Show or hide the shortcuts |
| `Q` | Quit |

## Icon in the theme's colors

Omarchy draws its own apps' launcher icons from templates in each icon set, in the current
theme's colors. Omamove's are in `share/icons/papercraft` and `share/icons/arcade`, meant to join
Omarchy's sets. Until then, add them to your own sets and redraw the icons:

```bash
for set in papercraft arcade; do mkdir -p ~/.config/omarchy/icons/$set && cp share/icons/$set/omamove.svg.tpl ~/.config/omarchy/icons/$set/; done
omarchy-theme-set-icons
```

The `original` set keeps Omamove's own icon, `share/omamove.svg`.

## License

MIT
