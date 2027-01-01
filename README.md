# Omamove

**Move your setup to a new Omarchy install.** On the old computer, Omamove scans your home and packs
what you choose into one package on a USB stick or another disk: your files, your Omarchy and
Hyprland settings, app settings, AI agent history, and the lists of apps, plugins and themes to
install again. On a fresh Omarchy install, it opens that package and restores it step by step, with
a snapshot first and an undo afterwards.

![Choosing what to bring](screenshot.png)

## Features

- **You pick what goes.** The scan sorts your home into groups (personal files, Omarchy and
  Hyprland, app settings, AI agents, browsers, apps to reinstall, secrets), with sizes. Tick a whole
  group or a single folder, and press `V` on a settings row to see the files inside it.
- **Only what you changed.** Omarchy and Hyprland settings are compared with Omarchy's own
  defaults. Each file you changed gets a row of its own, so the new computer keeps Omarchy's
  current defaults for the rest.
- **Apps travel as lists, not files.** Packages from the repositories and the AUR, Flatpaks, web
  apps, shell plugins and themes are listed in the package. On the new computer you tick which to
  install, and they're installed with Omarchy's own commands. Anything already there is left as it
  is.
- **Your changes to plugins and themes come too.** If you edited a plugin or theme that came from
  git, or added files to it, those files are packed. On the new computer it goes back to the version
  you changed, with your files on top.
- **Tags warn you.** Rows are tagged *hardware-specific* (kernels, drivers, firmware that may not
  suit the new computer), *reinstall*, *made by hand*, *large* (1 GB or more) and *locked*.
- **Encryption for secrets.** Encrypt the package with a password (age). SSH and GPG keys, tokens,
  sign-ins and saved logins can only be packed into an encrypted package.
- **Spots tokens in ordinary files.** Settings files such as `.bashrc` are checked for tokens, keys
  and passwords. One that looks like it holds any is left out of an unencrypted package, and its row
  says so; press `V` to see which file and line. Personal files, conversations with AI agents,
  browser profiles and files over 1 MB aren't checked.
- **Works on any drive.** The package is split into parts of about 4 GB (tar + zstd), so it fits
  on a FAT32 stick. Before packing, Omamove shows the free space and how long it should take on that
  drive.
- **Survives a full or pulled drive.** Packing that stops says why (the drive is full, or it stopped
  answering), and when you pack again it carries on from the last checked part.
- **Every part checked first.** A restore reads every part and checks it before it changes
  anything.
- **A safety snapshot.** The restore takes a system snapshot before installing anything, so app
  installs can be undone from the boot menu.
- **A different username is fine.** When the new account has another name, paths inside settings
  files are rewritten to the new home. Press `F` to see which files were rewritten.
- **See what will change first.** Before the settings step runs, it says how many of Omarchy's files
  will be replaced, how many are added and how many stay as they are. Press `F` to list them.
- **Hyprland errors are caught.** After the settings step, Omamove asks Hyprland to check the config.
  If the restored settings cause errors, it lists them and `T` takes the settings back.
- **Undo.** `U` removes what the restore added to your home and puts back the default files it
  replaced.
- **Carries on after a restart.** A restore that is stopped, or needs a log out, opens where it
  left off.
- **Your password stays in memory.** The sudo password is asked once and kept in memory only:
  never on disk, on the command line or in the environment. It is forgotten once the apps are
  installed.
- **Settings take effect at once.** Omamove never runs a program from a package itself, but
  restored settings do what they do at login: Hyprland reloads its config, and switching on the
  theme runs your Omarchy hooks. Restore settings only from a package you made or trust.
- **Never copied:** the boot menu, snapshots, fingerprints, disk layout and changes to system files in `/etc` belong to the old
  computer. They're written down in the package, to set up again by hand.
- **Readable without Omamove.** Each package has a `README.txt` with the commands to open it by
  hand.
- **Feels like Omarchy.** Follows your theme's colors, Hyprland's window rounding and Omarchy's
  font, live. Its launcher icon is drawn in your theme's colors, and it's driven from the keyboard:
  press `?` in the window to see every shortcut.

## Install

```bash
curl -fsSL https://raw.githubusercontent.com/mlive1992/omamove/master/install.sh | bash
```

This installs the packages Omamove needs to build, if any are missing, and builds Omamove from a
copy of this repository kept in `~/.local/share/omamove/source`. Then it installs Omamove into
`~/.local` and adds it to the app grid. Its icon templates are added to your Papercraft and Arcade
icon sets in `~/.config/omarchy/icons`, so the icon follows your theme. Run the same command again to
update.

Or from a checkout, which builds and installs that checkout:

```bash
git clone https://github.com/mlive1992/omamove
omamove/install.sh
```

Install Omamove on both computers: the old one to pack, the new one to restore.

## Use

Open **Omamove** from the app grid (Super+Alt+Space), or run `omamove`.

1. **On the old computer**, press `P` to pack. Tick what to bring, pick the drive, turn on encryption
   if you're bringing secrets, and press `Ctrl+Enter`.
2. **On the new computer**, a fresh Omarchy install, press `R` to restore and pick the package
   folder. Omamove checks it, then walks through the steps: snapshot, apps, plugins and themes,
   settings, personal files and secrets. Each step shows what it will do before you press `Enter`,
   and `S` skips the rest of a step.

## Uninstall

```bash
curl -fsSL https://raw.githubusercontent.com/mlive1992/omamove/master/uninstall.sh | bash
```

Or run `~/.local/share/omamove/source/uninstall.sh`, or `uninstall.sh` in your checkout. This removes
the app, its app grid entry, its icons and the copy of the source. An icon template you changed is
kept. The data a restore keeps for its undo stays in `~/.local/state/omamove`; delete that folder
once you're sure you won't undo. Packages on your drives are never touched.

## Requirements

Omarchy 4.6 or newer within 4.x. Everything else (Qt 6, CMake, libarchive, `age`, `zstd`) is part of
Omarchy or installed by `install.sh`.

## Build and test

```bash
bin/build
bin/test
```

## License

MIT
