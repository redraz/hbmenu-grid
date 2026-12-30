# hbmenu grid

<img src="screenshots/grid-night.jpg" width="49%"> <img src="screenshots/grid-stock.jpg" width="49%">

### About
A fork of [hbmenu](https://github.com/ouncebrew/ounce-hbmenu) that adds support for grid-style themes.  
The default view is a list, the grid view is available only when using themes.  
Added support for 1080p backgrounds for themes.  
Tested and work on Switch 1&2

#### Switch 2 features

- Vulkan GPU rendering
- Vectorized icons
- Native resolution up to 4K/60 fps
- Joy-Con 2 mouse mode

### Usage
See [Homebrew_Applications](https://switchbrew.org/wiki/Homebrew_Applications) for SD layout and applications, etc. See [Switchbrew](https://switchbrew.org/wiki/Homebrew_Menu) for hbmenu docs.

### Download
The latest release is available from the [releases](https://github.com/switchbrew/nx-hbmenu/releases/latest) page.

### Building
Build for Nintendo Switch 2/Ounce with ```make``` or ```make ounce```.  
Build for Switch 1 with ```make nx```, and PC with ```make pc```.  
Running ```make all``` builds all targets.

#### Switch 2 requirements

- Switch 2 devkit in devkitPro (`libounce`, OunceVK, `switch2_rules`)
- `switch2vars.sh` sourced
- Switch 2 portlibs: `libconfig`, `libjpeg-turbo`, `freetype2`, `physfs`
- Python 3 and `glslangValidator`

#### Switch 1 requirements

The following [pacman packages](https://devkitpro.org/wiki/devkitPro_pacman) are required to build for Switch:
- `switch-dev`
- `switch-freetype`
- `switch-libconfig`
- `switch-libjpeg-turbo`
- `switch-physfs`

#### PC requirements

The following libraries are required to build for PC:
- `libfreetype`
- `libconfig`
- `libjpeg-turbo`
- `libphysfs`
- `sdl2`

Building for Switch/PC requires `zip`.

Since C11 threads are used, building for the PC may fail if C11 threads are not available.

#### Credits

* This fork is based on [ouncebrew/ounce-hbmenu](https://github.com/ouncebrew/ounce-hbmenu).
* This uses code based on 3DS [new-hbmenu](https://github.com/fincs/new-hbmenu).
* `libjpeg-turbo` is used for handling JPEG icons. This library doesn't support lossless JPEG (likewise for official sw which uses `libjpeg-turbo`).
* `c11threads` is used for implement C11 Threads on Windows and macOS.