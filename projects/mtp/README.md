# SwitchU-MTP (optional)

USB MTP server so a PC can mount the SD card while SwitchU HOME is open.

This binary **vendors Atmosphère haze (GPLv2)**. It is **not** linked into
`SwitchU-menu`. Install it only if you want the feature.

## Install

Copy onto the SD card:

```
atmosphere/contents/01000000000008FE/exefs.nsp
atmosphere/contents/01000000000008FE/flags/boot2.flag
```

(`build.ps1` / xmake install place these under `sd_out/optional/switchu-mtp/`.)

Reboot. With the sysmodule present, SwitchU creates
`sdmc:/config/SwitchU/mtp_enable` while HOME is in the foreground and removes it
when launching a title/applet/homebrew (and on menu exit) so USB is free for
games and installers such as Sphaira MTP.

Without this folder installed, the menu never claims USB.

## Uninstall

Delete `atmosphere/contents/01000000000008FE/` (and the `ams_contents` twin if
present) and reboot.

## Conflicts

If Sphaira (or another USB installer) errors while HOME still has focus and this
module is installed, delete `01000000000008FE` or return to HOME only after the
transfer finishes — SwitchU reclaims USB when the menu is foreground again.

## License

GPLv2 — see haze headers and [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere).
