# Portal 2 on Android

Portal 2 running natively on Android, built on your PC from **your own copy of the game**. The x86 code of
the game's Linux version is translated to C and compiled for ARM64: no emulator, no Wine, no streaming.

![Portal 2's main menu on a Galaxy Tab S8 Ultra](docs/images/android-menu.jpg)

*The main menu on a Galaxy Tab S8 Ultra, the main test device.*

**You must own Portal 2.** This repository has no game files and no Valve code, and there is no ready-made APK:
it would contain Valve's game. The app you build is for you only, please don't share it.

> Unofficial fan project, not affiliated with or endorsed by Valve. Portal, Portal 2, Steam and Source are
> trademarks of Valve Corporation. Provided as is, without warranty.

## You need

- Portal 2 on Steam (about 14 GB), installed on a Windows 10 or 11 PC with 8 GB of memory, 10 GB free (5 GB more
  if the Android tools are missing) and an internet connection
- A 64-bit Android 10 or newer device with 16 GB free, and a USB data cable
- A **controller**: there are no touch controls yet
- Preferably a **Snapdragon** device (Adreno GPU). Others use a slower OpenGL ES renderer, barely tested. Only the
  Galaxy Tab S8 Ultra and, briefly, the S24 Ultra have been tried: see
  [which devices work](README-ANDROID.md#which-devices-work), and please report yours

## Install

1. Download "Source code (zip)" from the [Releases page](../../releases) and unpack it in a short folder, such as
   `C:\portal2`.
2. Double-click `setup-android.cmd` and follow the steps. It finds the game, asks before installing missing tools,
   builds the app, installs it and copies the game to the device.

The first build took about 35 minutes on the test PC and can take over an hour on a slower one. If it stops, run
it again: finished work is kept. The setup is new and has not been tested on a PC without the tools yet: please
report problems under [Issues](../../issues).

All the details, settings and troubleshooting: **[README-ANDROID.md](README-ANDROID.md)**.

## What works

| | |
|---|---|
| Single player | Finished from start to end on the test device (with an earlier build) |
| Graphics | Direct3D 9 through DXVK on Vulkan, with the Turnip driver; OpenGL ES as fallback |
| Speed (Tab S8 Ultra, a heavy scene) | 35 FPS at 2960x1848; 58-63 FPS with the scene at 1/2 to 3/5 resolution |
| Picture options | Lower resolutions with an upscaler (GSR 1); "Sharp HUD" keeps text at full resolution; FPS limit (60 by default) |
| Controller, saves, voices and music | Work |
| Game version | Portal 2's Linux release of 7 December 2026 |

Not there yet: touch controls, achievements, cloud saves, online co-op. Uninstalling the app deletes your saves.

## Credits

- Android port by Dr. Ali Toma, written with an AI coding agent (Anthropic's Claude).
- Based on **[source-recomp](https://github.com/kanapitsas/source-recomp)** 0.4.0 by Raphaël Kanapitsas and
  contributors, which does the translation and runs Portal 2, Half-Life 2 and Portal on Mac and iPhone. Its own
  README, with its credits, is kept as [README-MAC-IOS.md](README-MAC-IOS.md).
- [DXVK](https://github.com/doitsujin/dxvk) (zlib) by Philip Rebohle and contributors, modified;
  [libadrenotools](https://github.com/bylaws/libadrenotools) (BSD-2-Clause) by Billy Laws;
  [Mesa](https://mesa3d.org)'s Turnip driver, built by
  [StevenMXZ](https://github.com/StevenMXZ/Adreno-Tools-Drivers); Snapdragon Game Super Resolution 1
  (BSD-3-Clause) by Qualcomm.
- [SDL2](https://libsdl.org) (zlib), [FreeType](https://freetype.org) (FTL), [OpenAL Soft](https://openal-soft.org)
  (LGPL), [gl4es](https://github.com/ptitSeb/gl4es) (MIT) by ptitSeb.

## License

Copyright (C) 2026 Raphaël Kanapitsas and contributors.

[GNU GPL v3.0](LICENSE). It does not cover Portal 2 or any Valve material.
