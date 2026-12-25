# Branding

Forgedot is an independent fork of Godot Engine. This page explains where
Forgedot uses its own name, where it keeps Godot's, and why. Read it before
merging upstream changes or distributing builds.

## Rules

The Godot Foundation's
[trademark policy](https://godot.foundation/policies-and-procedures/trademark-policy)
is separate from the MIT license that covers the source code. In short:

- Godot's name may be used to describe what Forgedot is based on, but not as
  Forgedot's own name.
- Godot's logo, or anything derived from it, may not be Forgedot's logo.
- Nothing may suggest that the Godot Foundation makes or endorses Forgedot.

The license and copyright notices are not branding. Never remove or rename them.

## What uses the Forgedot name

Anything that tells a user which product they are running: the engine name in
`version.py`, window titles, the About dialog, the command-line header, copied
system information, installer and desktop metadata, and links for reporting bugs
or viewing engine source code.

In `version.py`, `website` must stay the repository URL, because the editor derives
its issue tracker and source code links from it. Do not add comments or blank lines
to that file: the Android build expects `key = value` on every line.

Forgedot's version number, such as 4.8.1-f1, goes in the same places.
[RELEASES.md](RELEASES.md#how-versions-work) explains it, and lists where Godot's
version format has to stay.

In C++ code, use `GODOT_VERSION_NAME` and `GODOT_VERSION_WEBSITE` instead of
writing the name or the repository URL out.

## What stays as Godot

| Kept | Reason |
| --- | --- |
| Class names, C# and Java namespaces, `GODOT_*` macros, `project.godot`, `.godot/` | Projects, add-ons, and GDExtensions depend on them |
| `short_name` in `version.py` | It names the settings and user data folders |
| The engine name reported to Vulkan drivers | Drivers may use it to select engine-specific workarounds |
| Source file, build output, and icon file names | Build tools and upstream merges depend on them |
| File type names such as "Godot Engine scene" | The formats are Godot's |
| Other editor messages that mention Godot | They are true of Godot too, and changing them would discard their translations |
| `LICENSE.txt`, `COPYRIGHT.txt`, `AUTHORS.md`, `DONORS.md`, and source file headers | Legal notices and credit |

## Logo

`misc/logo/mark.svg` is the full logo, and `misc/logo/mark_small.svg` is a simpler
version for small icons. All other logo files, application icons, and splash
screens are generated from these two. To change the logo, replace them and run
`misc/scripts/generate_branding.py`, which explains what it needs at the top.

The exceptions are the three `misc/dist/document_icons/project*.svg` files, which
contain a copy of the logo and have to be edited by hand.

When merging upstream changes, keep Forgedot's version of every file that the
script writes. macOS builds do not include a Liquid Glass icon (`Assets.car`),
because it can only be compiled with Xcode; they use the regular `.icns` icon.

While the editor or Project Manager starts, `EditorSplashScreen` draws the loading
progress over the splash screen: the current step, Forgedot's version, and a bar in
the logo's orange. Projects that set their own splash image keep it, with the
progress drawn on top. Exported games are not affected.

## Editor theme

The editor has its own look, which is the default. The `interface/theme/look`
editor setting switches between it and Godot's. It uses the logo's orange as the
accent color, and has its own **Default** (dark) and **Light** color presets,
corner radius, and spacing. All of these values are set in
`EditorThemeManager::_create_theme_config()`; the widgets themselves are drawn by
Godot's Modern style, so that upstream changes to it apply to Forgedot too.

With the look set to **Godot**, the editor must look exactly as it does in Godot.
Forgedot and Godot can share a settings file, so do not add styles or presets with
new names: Godot would not recognize them.

## Before distributing builds

This is not done yet:

- **Application IDs:** Linux, macOS, and Android builds still use Godot's
  identifiers (`org.godotengine.*`). Packages that install system-wide need their
  own, or they will conflict with an installed copy of Godot.
