# screensaver.3dclock addon for Kodi

This is a [Kodi](https://kodi.tv) screensaver addon.

Rotating cubes with hours, minutes and seconds in front of the flame.
Port of the [3dclock_screensaver](https://github.com/rozhuk-im/3dclock_screensaver) project.

![screenshot](screensaver.3dclock/resources/screenshot-01.png)

[![License: BSD 2-Clause](https://img.shields.io/badge/License-BSD%202--Clause-blue.svg)](LICENSE.md)
[![Build and run tests](https://github.com/rozhuk-im/screensaver.3dclock/actions/workflows/build.yml/badge.svg?branch=master)](https://github.com/rozhuk-im/screensaver.3dclock/actions/workflows/build.yml)
[![Build Status](https://dev.azure.com/teamkodi/binary-addons/_apis/build/status/screensaver.3dclock?branchName=master)](https://dev.azure.com/teamkodi/binary-addons/_build/latest?branchName=master)
[![Build Status](https://jenkins.kodi.tv/view/Addons/job/xbmc/job/screensaver.3dclock/job/master/badge/icon)](https://jenkins.kodi.tv/blue/organizations/jenkins/xbmc%2Fscreensaver.3dclock/branches/)

## Build instructions

When building the addon you have to use the correct branch depending on which version of Kodi you're building against.
For example, if you're building the `master` branch of Kodi you should checkout the `master` branch of this repository.
Also make sure you follow this README from the branch in question.

### Linux

The following instructions assume you will have built Kodi already in the `kodi-build` directory
suggested by the README.

1. `git clone https://github.com/xbmc/xbmc.git`
2. `git clone https://github.com/rozhuk-im/screensaver.3dclock.git`
3. `cd screensaver.3dclock && mkdir build && cd build`
4. `cmake -DADDONS_TO_BUILD=screensaver.3dclock -DADDON_SRC_PREFIX=../.. -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_PREFIX=../../xbmc/kodi-build/addons -DPACKAGE_ZIP=1 ../../xbmc/cmake/addons`
5. `make`

The addon files will be placed in `../../xbmc/kodi-build/addons` so if you build Kodi from source and run it directly
the addon will be available as a system addon.

### Dependencies

* [Kodi](https://kodi.tv) addon development environment (`kodi-addon-dev` or Kodi built from source)
* OpenGL or OpenGL ES (selected with `APP_RENDER_SYSTEM`)
* [glm](https://github.com/g-truc/glm) (non-Windows)
* [FreeType](https://www.freetype.org)

## Settings

* **Rotation speed** — rotation speed of the cubes.
* **Show flame background** — display the flame effect in the background.
* **Flame implementation** — CPU or GPU (shaders) flame rendering.
* **Flame refresh rate (fps)** — flame update rate, from 5 to 120 fps.
* **Show spheres** — display decorative spheres.
* **Show flame reflections on cube edges** — flame reflections on the cube edges.
* **Antialiasing (post process)** — Off, FXAA or Supersampling 2x.
* **Analytic edge antialiasing (no post process)** — antialiasing of the cube edges without post processing.

## License

BSD 2-Clause, see [LICENSE.md](LICENSE.md)

Copyright (C) 2002-2020 Naezzhy Petr (Наезжий Пётр)

Copyright (C) 2020-2026 Rozhuk Ivan
