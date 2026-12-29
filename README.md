# Forgedot

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="misc/logo/logo_on_dark.svg">
    <img src="misc/logo/logo.svg" width="400" alt="Forgedot logo">
  </picture>
</p>

**Forgedot is an independent fork of [Godot Engine](https://godotengine.org) 4.8
for games with large, dense 3D worlds.** It keeps Godot's editor, project format,
and scripting APIs. Its goal is to add general-purpose engine features for
drawing and streaming very large amounts of content.

> [!NOTE]
> Forgedot is not affiliated with or endorsed by the Godot Foundation. For the
> official engine, visit [godotengine.org](https://godotengine.org).

## Status

Forgedot is at an early stage. Its versions look like **4.8.1-f1**: the Godot
version that it is based on, followed by the number of the Forgedot release.
[RELEASES.md](RELEASES.md) lists what is new in each one.

Downloads are on the [releases page](https://github.com/mrgyarmati/forgedot/releases).
If there is none for your platform, [build it from source](#building-from-source).

| Feature | What it is for | Status |
| --- | --- | --- |
| Large-scale instancing (`InstanceMap3D`) | Drawing 100,000 or more individually removable objects, such as trees and rocks, with stable IDs, saved changes, and collision only where it is needed | Available, in active development |
| World streaming (`WorldStreamer3D`) | Loading and unloading the cells of a large world around one or more players, within a time limit per frame, with saved state per cell and a simplified far view | Available in source builds, in active development |
| Cached sun shadows (`DirectionalLight3D`) | Drawing the shadows of static objects only when needed, instead of in every frame, to save time in large outdoor scenes | Available in source builds, in active development |

Forgedot only takes on features that are useful to many kinds of games.
Game-specific rules belong in game projects, not in the engine.

## Compatibility with Godot

- **Projects:** Forgedot is based on the Godot 4.8 branch and uses the same
  `project.godot`, scene, and resource formats. Once a project uses a
  Forgedot-only feature, stock Godot can no longer fully load it. Keep your
  project in version control.
- **Add-ons and scripts:** class names, scripting APIs, the GDExtension
  interface, and the C# `Godot` namespace are unchanged.
- **Settings and data folders:** Forgedot uses the same folders as Godot, so both
  editors share editor settings, the project list, and `user://` data. To give
  Forgedot its own editor settings and project list, create an empty file named
  `._sc_` next to its executable. This turns on Godot's
  [self-contained mode](https://docs.godotengine.org/en/4.8/tutorials/io/data_paths.html#self-contained-mode).
- **Editor theme:** Forgedot has its own look by default. To use Godot's instead,
  set **Interface > Theme > Look** to **Godot** in the Editor Settings. A Godot
  editor that shares these settings keeps its own look either way.
- **Export templates:** build them from the same Forgedot commit as your editor.
  Official Godot templates do not contain Forgedot's features. The editor only
  compares the Godot version, so it does not warn about them or about templates
  from another Forgedot release.

## Building from source

Forgedot builds exactly like Godot, and the `godot.*` file names of the binaries
are unchanged. You need:

- Git
- Python 3.10 or later
- [SCons](https://scons.org) 4.4 or later, plus the `zstandard` module on Python
  3.13 and earlier: `python -m pip install scons zstandard`
- A C++17 compiler: GCC 11+, Clang 9+, Xcode 16+, or Visual Studio 2019 16.11+

The Godot manual lists the remaining dependencies for
[Windows](https://docs.godotengine.org/en/4.8/engine_details/development/compiling/compiling_for_windows.html),
[Linux and *BSD](https://docs.godotengine.org/en/4.8/engine_details/development/compiling/compiling_for_linuxbsd.html),
[macOS](https://docs.godotengine.org/en/4.8/engine_details/development/compiling/compiling_for_macos.html),
and [every other platform](https://docs.godotengine.org/en/4.8/engine_details/development/compiling/index.html).

### 1. Get the source

Development happens on the `4.8` branch:

```sh
git clone --branch 4.8 https://github.com/mrgyarmati/forgedot.git
cd forgedot
```

### 2. Build the editor

**Windows**

```sh
python misc/scripts/install_d3d12_sdk_windows.py
scons platform=windows target=editor
```

The first command downloads the Direct3D 12 dependencies. To build without
Direct3D 12, skip it and add `d3d12=no` to the second command.

**Linux and *BSD**

```sh
scons platform=linuxbsd target=editor
```

**macOS**

```sh
scons platform=macos target=editor
```

macOS builds also need the Vulkan SDK, which
`misc/scripts/install_vulkan_sdk_macos.sh` installs. To build without Vulkan, add
`vulkan=no`.

The finished editor is in the `bin` folder. Screen reader support is optional: to
include it, run `python misc/scripts/install_accesskit.py` before building.

### 3. Build export templates

To export a game, build both templates for each platform you target:

```sh
scons platform=windows target=template_debug
scons platform=windows target=template_release
```

Then select them under **Custom Template** in the editor's export preset.

## Documentation

The [Godot 4.8 manual](https://docs.godotengine.org/en/4.8/) and
[class reference](https://docs.godotengine.org/en/4.8/classes/) apply to
Forgedot. Features that Forgedot adds are documented in the class reference built
into the editor, and are listed in the [Status](#status) table once merged.

## Contributing

Bug reports and pull requests are welcome. Start with the
[contributing guide](CONTRIBUTING.md), which also explains when a report belongs
with Godot instead.

## License and credits

Forgedot is free and open source under the same [MIT license](LICENSE.txt) as
Godot Engine. It is built on the work of Juan Linietsky, Ariel Manzur, and the
Godot Engine [contributors](AUTHORS.md). Third-party components are listed in
[COPYRIGHT.txt](COPYRIGHT.txt).

If Forgedot is useful to you, please consider
[supporting Godot's development](https://fund.godotengine.org).

Godot's name and logo are trademarks of the Godot Foundation. See
[BRANDING.md](BRANDING.md) for how Forgedot handles them.
