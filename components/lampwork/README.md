# Lampwork 3D Engine

3D games for the ESP32, in plain C++17. A software 3D renderer that draws a
W x H RGB565 frame (terrain, sky, light, effects, models, vehicles), and a
48 kHz sound mixer, with no allocation while drawing. The same sources build
as an ESP-IDF component and as a plain CMake library on a desktop.

This folder is the engine. The repository, with the examples, a desktop runner
and the checks: https://github.com/gkostadinov/lampwork

## Add it to an ESP-IDF project

The git way below works from the v0.1.0 tag. The registry way waits for the
registry's copy, which is not uploaded yet. Or clone the repository and name
this folder with `override_path` in `main/idf_component.yml`, as its examples do.

From the ESP Component Registry:

```sh
idf.py add-dependency "gkostadinov/lampwork^0.1.0"
```

From git, naming this folder (the repository's root is not a component):

```sh
idf.py add-dependency --git https://github.com/gkostadinov/lampwork.git --git-path components/lampwork --git-ref v0.1.0 gkostadinov/lampwork
```

which writes this into `main/idf_component.yml`:

```yaml
dependencies:
  gkostadinov/lampwork:
    git: https://github.com/gkostadinov/lampwork.git
    path: components/lampwork
    version: v0.1.0
```

In the build the component is called `gkostadinov__lampwork`, or `lampwork`
when this folder is copied into a project's `components/` folder. Name it in
your component's `REQUIRES`, and include `lampwork.h`.

## Options

In menuconfig, under "Lampwork 3D Engine":

- `LAMPWORK_FRAME_W` and `LAMPWORK_FRAME_H`: the frame's size in pixels,
  240 x 240 by default. The width must be even. Everything built against the
  engine gets the same values.
- `LAMPWORK_HOT_IN_IRAM`, on by default: keeps the hottest drawing and mixing
  code in internal RAM. Kconfig gives its size. Turn it off when internal RAM
  is short.

## Plain CMake

`add_subdirectory()` this folder and link `lampwork::lampwork`. The cache
variables `LAMPWORK_FRAME_W` and `LAMPWORK_FRAME_H` set the frame's size.

## Licence

Apache License 2.0: see LICENSE and NOTICE in this folder.
