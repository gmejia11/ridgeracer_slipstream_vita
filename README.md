# Ridge Racer Slipstream Vita

<p align="center"><img src="./docs/screenshots/title.jpg"></p>

This is a wrapper/port of <b>Ridge Racer Slipstream</b> for the *PS Vita*.

The port works by loading the official Android ARMv7 executables in memory, resolving its imports with native functions and patching it in order to properly run.
By doing so, it's basically as if we emulate a minimalist Android environment in which we run natively the executable as is.

<p align="center">
  <img src="./docs/screenshots/screenshot1.jpg" width="32%">
  <img src="./docs/screenshots/screenshot2.jpg" width="32%">
  <img src="./docs/screenshots/screenshot3.jpg" width="32%">
</p>

## Changelog

### v.1.1

**Sound**

- Fixed the background music, which never played in menus or races. FMOD, the game's sound engine, asks for a very small stack for the thread that streams the music; Android accepts it, but the port rejected it and the thread was never created.
- The game's sound update (volume and distance of every car and effect) now runs on another CPU core while the frame is drawn, instead of taking almost 2 ms of every race frame from the game's main thread. Turn it off with `soundthread 0`.

**4th CPU core (optional, with [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker))**

- Games can normally use 3 of the Vita's 4 CPU cores. If the CapUnlocker plugin is installed, the port detects it by itself and lets the sound, music streaming and background loading threads use the 4th one too, which leaves more room on the others for the game.
- That core is shared with the system, so it is never the only choice of those threads, and the game's own threads don't use it. Without the plugin everything works the same on the usual 3 cores. Turn it off with `core3 0`.

**Fixes**

- Fixed crashes while loading a race: the game reads its data pack from the main thread and the music streaming thread through one shared file handle, so models and textures could be loaded with bytes of the music. Each thread now has its own position and buffer, and a damaged block is read again.
- `obbcache 0` could crash the game: it used to bring back the shared file handle above. Now it only turns the cache off.
- Fixed two more memory errors of the original game: a buffer a few bytes too small for data that does not compress, and deleted pop-ups that stayed in the queue of pop-ups to show.

**Performance**

- The pause when crossing the finish line went from about 0.4 s to under 0.1 s: the profile is saved in the background and the results screen is built over several frames.
- The CPU no longer stops in the middle of a race frame waiting for the GPU (up to 22 ms before). Turn it off with `gpuscenes 0`.
- When the GPU can't hold 60 FPS the game stays at a steady 30 instead of moving between 35 and 50.
- The GPU clock is kept at 222 MHz, it could stay at 111 MHz after starting the game.
- Lighter shaders with the same image (`fastshaders 0` for the original ones). They are compiled again the first time, so expect some stutter in the first race.
- Some tracks still drop to about 25 FPS in their heaviest places, mostly with 8 cars.

**Interface**

- New `controls 1` option: accelerate with R and use the nitro with Cross, for those who play with manual acceleration (see the options table).
- The touch pedals and arrows are hidden in races, the nitro button stays (`touch_controls 1` shows them all).
- The "watch ad" buttons, which can't work on the Vita, are hidden.

### v.1.0

- Initial release.
- Physical controls: left stick / D-pad to steer, L to brake, R (or Square) for nitro; menus can be fully navigated with the D-pad / left stick, including the rolling menu wheels, or with the touch screen.
- Menus run at 60 FPS and races at a steady 30 FPS on most tracks (frame pacing avoids the judder of alternating between 30 and 60 FPS).
- The game's engine is compiled without optimizations: its hottest rendering and loading functions were rewritten in C or redirected to optimized code (zlib, libpng and libdeflate from the SDK), roughly doubling the race framerate.
- Greatly reduced loading times: the OBB is opened once and read through a shared cache, and race loads are recorded so the next load of the same track reads its data ahead in the background (race loads went from about a minute to 20-30 seconds).
- Fixed speckled textures on distant foliage and buildings (vitaGL regenerated the game's mipmaps with a wrong format).
- Fixed a crash when switching menus with the physical controls (the game un-focused an already deleted menu item).
- Social network buttons (Facebook, Google Play, Game Center, share), which can't work on the Vita, are hidden.

## Notes and Tips

- Online features (online races, challenges, friends, leaderboards and achievements) don't work.
- The first time a track is loaded is slower: that load is recorded in `ux0:data/ridgeracer/prefetch.bin` and the following loads of the same track are faster. Deleting the file only makes the next load of each track slow again.
- The very first time each shader is used there can be a small stutter while it is compiled; compiled shaders are cached in `ux0:data/shader_cache/RRSS00001/`.
- The Vita's touch screen can be used to navigate the game's menus: just tap the options like on a phone.
- If the car steers by itself, check the game's control settings: a tilt control scheme may be selected.
- Default controls:

| Vita | Action |
|---|---|
| Left stick / D-pad | Steer / navigate menus |
| Right stick | Rotate menu wheels |
| L | Brake |
| R / Square | Nitro |
| Cross | Confirm / accelerate (with manual acceleration) |
| Circle | Back |
| Start | Pause |
| Select | Android "Back" |
| Touch screen | Navigate menus (tap) / race nitro button (pedals and arrows only with `touch_controls 1`) |
| Tilting the Vita | Tilt steering (if selected in the game's settings) |

- Optional settings can be written to `ux0:data/ridgeracer/config.txt`, one `name value` per line (e.g. `msaa 1`):

| Option | Default | Meaning |
|---|---|---|
| `msaa` | `1` | Anti-aliasing: `0` off, `1` 2x, `2` 4x (too heavy for the GPU) |
| `framepacing` | `1` | `1` steady 30 FPS when 60 can't be held, `0` plain vsync, `2` always 30 |
| `prefetch` | `1` | Record race loads and read their data ahead next time |
| `obbcache` | `1` | Keep the last data read from the OBB in memory; `0` always reads the card (also turns `prefetch` off) |
| `fastpath` | `1` | Optimized replacements for hot game functions |
| `rewrite` | `1` | C rewrites of the big render / load functions |
| `libpng` | `1` | Decode PNGs with the SDK's optimized libpng |
| `deflate` | `1` | Decompress the OBB data with libdeflate |
| `cores` | `1` | Pin the game's threads to the Vita's CPU cores |
| `core3` | `1` | Let the sound and background loading threads also use the 4th core (only with CapUnlocker, needs `cores 1`) |
| `soundthread` | `1` | Update the sound on another core while the frame is drawn (needs `cores 1`) |
| `gpuscenes` | `1` | Queue the GPU's scenes without waiting for each one to finish; `0` restores the old behaviour |
| `fastshaders` | `1` | 16-bit colour maths in the shaders, as the game asks for; `0` uses the original 32-bit ones |
| `controls` | `0` | Buttons while driving: `1` R accelerates and Cross is nitro (for manual acceleration), `0` Cross accelerates and R is nitro. Menus don't change |
| `touch_controls` | `0` | `1` shows the touch pedals and arrows during races again; the nitro button is always shown, and the tutorial shows them all |
| `social` | `0` | `1` shows the (non-working) social network and "watch ad" buttons again |

## Setup Instructions (For End Users)

In order to properly install the game, you'll have to follow these steps precisely:

- Install [kubridge](https://github.com/bythos14/kubridge/releases/) by copying `kubridge.skprx` to your taiHEN plugins folder (usually `ux0:tai`) and adding an entry to your `config.txt` under `*KERNEL`:

```
  *KERNEL
  ux0:tai/kubridge.skprx
```

- *Optional*: install [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker/releases) in the same way (`CapUnlocker.skprx`, also under `*KERNEL`) to let the game use the 4th CPU core. The game, music included, works without it.

- Install `libshacccg.suprx`, if you don't have it already, by following [this guide](https://samilops2.gitbook.io/vita-troubleshooting-guide/shader-compiler/extract-libshacccg.suprx).
- Obtain your copy of *Ridge Racer Slipstream* **v2.5.4** legally for Android in form of an `.apk` file and an obb (`main.2319.com.namcobandaigames.ridgeracerss.obb`). [You can get all the required files directly from your phone](https://stackoverflow.com/questions/11012976/how-do-i-get-the-apk-of-an-installed-app-without-root-access) or by using an apk extractor you can find in the play store. Other versions won't work.
- Open the apk with your zip explorer and extract `lib/armeabi-v7a/libRidgeRacer.so`, `lib/armeabi-v7a/libfmodex.so` and `lib/armeabi-v7a/libfmodevent.so` to `ux0:data/ridgeracer`.
- From the same apk, extract the `assets` folder to `ux0:data/ridgeracer` (so you get `ux0:data/ridgeracer/assets`).
- Copy the obb to `ux0:data/ridgeracer` and rename it to `main.obb` (don't extract it).
- Install the `ridgeracer_slipstream.vpk` from the Release page.

You should end up with:

```
ux0:data/ridgeracer/
├── assets/
├── libfmodevent.so
├── libfmodex.so
├── libRidgeRacer.so
└── main.obb
```

## Reporting Issues

If you run into a problem (crash, freeze, graphical glitch, missing sound, controls not working...), please [open an issue](https://github.com/gmejia11/ridgeracer_slipstream_vita/issues/new) and describe it. It helps a lot to include:

- What you were doing when it happened and whether you can make it happen again.
- Your device (PS Vita 1000 / 2000 / PS TV), firmware and storage (memory card, SD2Vita, USB...).
- The port version and confirmation that you are using the Android **v2.5.4** apk with the **2319** obb.
- Your `ux0:data/ridgeracer/config.txt`, if you created one.
- If the game crashed: the crash dump (`ux0:data/psp2core-*.psp2dmp`) attached to the issue.
- A screenshot or photo, for graphical problems.

## Build Instructions (For Developers)

In order to build the loader, you'll need a [vitasdk](https://github.com/vitasdk) build fully compiled with softfp usage.

The required libraries ([so_util](https://github.com/Rinnegatamante/so_util), [FalsoJNI](https://github.com/v-atamanenko/FalsoJNI), [FalsoNDK](https://github.com/elliencode/FalsoNDK), [vitaGL](https://github.com/Rinnegatamante/vitaGL) and [libdeflate](https://github.com/ebiggers/libdeflate)) are included in the `lib` folder with the small fixes this port needs, and vitaGL is built automatically.

After all these requirements are met, you can compile the loader with the following commands:

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release -DVITA3K_BUILD=OFF && make
```

Optional CMake flags: `-DVITA3K_BUILD=ON` builds for the Vita3K emulator (software ETC1 textures; it is the default, use `OFF` for real hardware) and `-DPERF_PROFILE=ON` writes frame and loading timings to `ux0:data/ridgeracer/perf.txt`.

vitaGL is built in place in `lib/vitagl`: when switching between builds with different vitaGL flags (Vita3K / real hardware), delete `vitagl_flags.stamp` in the build folder so vitaGL is rebuilt.

## Credits

- gl33ntwine (Volodymyr Atamanenko) for [soloader-boilerplate](https://github.com/v-atamanenko/soloader-boilerplate), the base this port was built on, and for [FalsoJNI](https://github.com/v-atamanenko/FalsoJNI).
- TheFloW for the original .so loader.
- Rinnegatamante for [so_util](https://github.com/Rinnegatamante/so_util) and [vitaGL](https://github.com/Rinnegatamante/vitaGL).
- elliencode for [FalsoNDK](https://github.com/elliencode/FalsoNDK).
- bythos14 for [kubridge](https://github.com/bythos14/kubridge).
- [GrapheneCt](https://github.com/GrapheneCt) for [CapUnlocker](https://github.com/GrapheneCt/CapUnlocker), the plugin that lets the port use the 4th CPU core.
- Eric Biggers for [libdeflate](https://github.com/ebiggers/libdeflate).

## License

The port's code is released under the MIT license (see [LICENSE](LICENSE)), like the boilerplate it is based on. Bundled libraries keep their own licenses (vitaGL: LGPL-3.0, see `lib/vitagl/COPYING*`; FalsoNDK: Apache-2.0; libdeflate: MIT, see `lib/libdeflate/COPYING`).
