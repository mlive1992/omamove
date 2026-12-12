# Omamove

Move your setup to a new Omarchy install. On the old machine, Omamove scans what you have and packs what you choose (files, Omarchy and app settings, AI agent history, and the list of apps, plugins and themes to reinstall) into one package on a USB stick or another disk. On a fresh Omarchy install, it opens that package and restores it step by step, with a snapshot first and an undo afterwards.

> **Status:** early development. The app currently has its scaffold only (theme, language, Omarchy font, file picker, path checks); packing and restoring come next. The design is in the Omamove design document.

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
| `?` | Show or hide the shortcuts |
| `Q` | Quit |

## License

MIT
