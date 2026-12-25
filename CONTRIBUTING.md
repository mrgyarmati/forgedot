# Contributing to Forgedot

Thank you for your interest in Forgedot, an independent fork of Godot Engine 4.8.
This guide covers what is specific to the fork. For everything else, including
code style, Forgedot follows Godot's
[contributing documentation](https://contributing.godotengine.org/en/latest/index.html).

## Where to report a bug

First check whether the bug also happens in an official build of the same
[Godot version](https://godotengine.org/download/archive/).

- **It also happens in Godot:** report it to
  [Godot](https://github.com/godotengine/godot/issues), following their guidelines
  and testing with an official build. The fix can then reach Forgedot through an
  upstream merge.
- **It only happens in Forgedot:** report it
  [here](https://github.com/mrgyarmati/forgedot/issues). Never send these to Godot.

Include the version from **Help > Copy System Info**, the steps to reproduce the
problem, and a small project that shows it, without its `.godot` folder.

## What belongs in Forgedot

Forgedot focuses on large, dense 3D worlds. A new feature should:

- Solve a problem that many kinds of games have. Rules for a particular game
  belong in that game's project.
- Be hard to do well as an add-on or GDExtension.
- Leave existing projects and add-ons working.

Open an [issue](https://github.com/mrgyarmati/forgedot/issues) before starting
anything large. Improvements that are useful to every Godot user are best
proposed to [Godot](https://github.com/godotengine/godot-proposals) first.

## Pull requests

Open pull requests against Forgedot's `4.8` branch. Please make sure that:

- Each pull request covers one topic, and says what it changes and why.
- New or changed scripting APIs are documented in the class reference. Run the
  editor binary with `--doctool` to update the XML files, then fill in the
  descriptions.
- New behavior and bug fixes have unit tests where practical. Build with
  `tests=yes` and run the editor binary with `--test`.
- Performance claims come with measurements, including the hardware, the scene,
  and the numbers before and after.
- Code passes the style checks: `pip install pre-commit`, then
  `pre-commit run --all-files`.
- Changes that users will notice are listed in [RELEASES.md](RELEASES.md), in the
  section of the next release.
- Any use of AI is disclosed and described.

Automated checks run once for each update to a pull request, and again on `4.8`
after it is merged. To check a branch that has no pull request, start the
**GHA** workflow by hand from the **Actions** tab.

Changes to existing Godot files should be as small as possible. Put new code in
its own files or in a module under `modules/` where you can, because every edit
to an upstream file makes later merges harder.

See [BRANDING.md](BRANDING.md) for when to write "Forgedot" and when to write
"Godot".

## Commit messages

Start with a short title in the imperative, such as "Fix instance culling in
shadow passes". Add a prefix for the engine area if it helps, and explain the
reason for the change in the body.

## License

Contributions are accepted under the [MIT license](LICENSE.txt).
