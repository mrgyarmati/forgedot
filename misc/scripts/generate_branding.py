#!/usr/bin/env python3
"""Generate every Forgedot logo and icon file from the two master drawings.

The masters are `misc/logo/mark.svg` (full detail) and `misc/logo/mark_small.svg`
(simplified, for icons of about 40 pixels and below). To change the logo, replace
them and run this script from any folder:

    pip install cairosvg fonttools[woff] pillow
    python misc/scripts/generate_branding.py

Then run `pre-commit run --all-files svgo`, which compacts the SVG files.

The masters must be square and use `INK` for every shape that has to change color
between light and dark backgrounds.
"""

import io
import re
import struct
from pathlib import Path

import cairosvg
from fontTools.misc.transform import Transform
from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.ttLib import TTFont
from PIL import Image

if __name__ != "__main__":
    raise ImportError(f"{__name__} should not be used as a module.")

ROOT = Path(__file__).resolve().parents[2]
LOGO = ROOT / "misc/logo"
EDITOR_ICONS = ROOT / "editor/icons"
ANDROID = ROOT / "platform/android/java"

NAME = "Forgedot"
FONT = ROOT / "thirdparty/fonts/Inter_Bold.woff2"

INK = "#23272e"  # Dark parts of the mark. Also the background color of the app icon.
ACCENT = "#ff6b1a"
ON_DARK = "#e8eaed"  # Replaces `INK` on dark backgrounds.
EDITOR = "#e0e0e0"  # Common editor icon color. The editor converts it for light themes.
WHITE = "#fff"

# At this rendered size (in pixels) and below, the full mark is too detailed to read.
SMALL_MARK_MAX_SIZE = 40


def load_mark(path):
    """Return the shapes of a master drawing, and its width."""
    text = re.sub(r"<title>.*?</title>", "", path.read_text(encoding="utf-8"), flags=re.DOTALL)
    match = re.search(r"<svg([^>]*)>(.*)</svg>", text, re.DOTALL)
    if match is None:
        raise ValueError(f"{path} is not an SVG file.")
    view_box = re.search(r'viewBox="0 0 ([\d.]+) ([\d.]+)"', match[1])
    width = view_box[1] if view_box else re.search(r'width="([\d.]+)"', match[1])[1]
    return match[2].strip(), float(width)


MARK = load_mark(LOGO / "mark.svg")
MARK_SMALL = load_mark(LOGO / "mark_small.svg")


def mark(x, y, size, ink, small=False, accent=ACCENT):
    shapes, width = MARK_SMALL if small else MARK
    shapes = re.sub(re.escape(ACCENT), accent, shapes, flags=re.IGNORECASE)
    shapes = re.sub(re.escape(INK), ink, shapes, flags=re.IGNORECASE)
    return f'<g transform="translate({x:g} {y:g}) scale({size / width:g})">{shapes}</g>'


def wordmark(x, center_y, width, color):
    """Return the name as outlines, so that it doesn't depend on installed fonts."""
    font = TTFont(FONT)
    glyphs = font.getGlyphSet()
    names = [font.getBestCmap()[ord(char)] for char in NAME]

    bounds = BoundsPen(glyphs)
    offset = 0
    for name in names:
        glyphs[name].draw(TransformPen(bounds, Transform(1, 0, 0, 1, offset, 0)))
        offset += glyphs[name].width
    left, _, right, _ = bounds.bounds

    scale = width / (right - left)
    baseline = center_y + font["OS/2"].sCapHeight * scale / 2
    pen = SVGPathPen(glyphs, ntos=lambda value: f"{value:.2f}".rstrip("0").rstrip("."))
    offset = -left
    for name in names:
        glyphs[name].draw(TransformPen(pen, Transform(scale, 0, 0, -scale, x + offset * scale, baseline)))
        offset += glyphs[name].width
    return f'<path fill="{color}" d="{pen.getCommands()}"/>'


def svg(width, height, content, view_box=None):
    view_box = view_box or (width, height)
    return (
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {view_box[0]} {view_box[1]}">{content}</svg>\n'
    )


def logo(ink, small=False, width=187, height=69):
    """Return the mark followed by the name."""
    mark_size = height * 0.94
    text_x = height * 1.08
    return mark(0, (height - mark_size) / 2, mark_size, ink, small) + wordmark(
        text_x, height / 2, width - text_x - 1, ink
    )


def app_icon(small=False, margin=0.0):
    """Return a 128x128 icon that is readable on any background."""
    size = 128 * (1 - 2 * margin)
    start = 128 * margin
    mark_size = size * (0.88 if small else 0.86)
    offset = (128 - mark_size) / 2
    return (
        f'<rect x="{start:g}" y="{start:g}" width="{size:g}" height="{size:g}" rx="{size * 0.2:g}" fill="{INK}"/>'
        + mark(offset, offset, mark_size, ON_DARK, small)
    )


CONSOLE_BADGE = (
    f'<rect x="65" y="75" width="60" height="46" rx="5" fill="{INK}" stroke="{WHITE}" stroke-width="4"/>'
    f'<path d="m75 87 11 11-11 11M95 110h19" fill="none" stroke="{WHITE}" stroke-width="6"/>'
)


def render(source, width, height=None):
    png = cairosvg.svg2png(bytestring=source.encode(), output_width=width, output_height=height or width, unsafe=False)
    return Image.open(io.BytesIO(png)).convert("RGBA")


def render_app_icon(size, margin=0.0, extra=""):
    small = size * 0.86 <= SMALL_MARK_MAX_SIZE
    return render(svg(128, 128, app_icon(small, margin) + extra), size)


def save_svg(path, source):
    path.write_text(source, encoding="utf-8", newline="\n")


def save_png(path, image):
    # The artwork only has a few flat colors, so a palette saves space without a visible difference.
    image.quantize(256, method=Image.Quantize.FASTOCTREE).save(path, optimize=True)


def save_webp(path, image):
    image.save(path, lossless=True, quality=100, method=6)


def save_ico(path, extra=""):
    """Write all sizes in one file. Only the largest is PNG, for tools that can't read small PNG icons."""
    entries = []
    for size in (16, 32, 48, 64, 128, 256):
        single = io.BytesIO()
        bitmap_format = "png" if size == 256 else "bmp"
        render_app_icon(size, extra=extra).save(single, "ICO", sizes=[(size, size)], bitmap_format=bitmap_format)
        data = single.getvalue()
        length, offset = struct.unpack("<II", data[14:22])
        entries.append((data[6:14], data[offset : offset + length]))

    offset = 6 + 16 * len(entries)
    header = struct.pack("<HHH", 0, 1, len(entries))
    body = b""
    for description, data in entries:
        header += description + struct.pack("<II", len(data), offset + len(body))
        body += data
    path.write_bytes(header + body)


def save_icns(path, images):
    """`images` maps pixel sizes to images."""
    ordered = [images[size] for size in sorted(images, reverse=True)]
    ordered[0].save(path, "ICNS", append_images=ordered[1:])


# Logo files.

save_svg(LOGO / "mark_on_dark.svg", svg(800, 800, mark(0, 0, 800, ON_DARK)))
save_svg(LOGO / "logo.svg", svg(1024, 378, logo(INK), (187, 69)))
save_svg(LOGO / "logo_on_dark.svg", svg(1024, 378, logo(ON_DARK), (187, 69)))
save_svg(LOGO / "icon.svg", svg(128, 128, app_icon()))
save_png(LOGO / "icon.png", render_app_icon(256))
save_png(LOGO / "logo.png", render(svg(1024, 378, logo(INK), (187, 69)), 512, 189))

# Editor.

save_svg(EDITOR_ICONS / "Logo.svg", svg(187, 69, logo(EDITOR)))
save_svg(EDITOR_ICONS / "TitleBarLogo.svg", svg(100, 24, logo(EDITOR, True, 100, 24)))
save_svg(EDITOR_ICONS / "Godot.svg", svg(16, 16, mark(0, 0, 16, EDITOR, True)))
save_svg(EDITOR_ICONS / "GodotMonochrome.svg", svg(16, 16, mark(0, 0, 16, WHITE, True, WHITE)))
FILE_OUTLINE = (
    "M14 5a4 4 0 0 0-4 4v46a4 4 0 0 0 4 4h36a4 4 0 0 0 4-4V22a1 1 0 0 0-.285-.707l-16-16A1 1 0 0 0 37 5z"
    "m0 2h22v12a4 4 0 0 0 4 4h12v32a2 2 0 0 1-2 2H14a2 2 0 0 1-2-2V9a2 2 0 0 1 2-2z"
)
save_svg(
    EDITOR_ICONS / "GodotFile.svg",
    svg(64, 64, mark(18, 25, 28, WHITE, True) + f'<path fill="{WHITE}" fill-opacity=".6" d="{FILE_OUTLINE}"/>'),
)
save_svg(EDITOR_ICONS / "DefaultProjectIcon.svg", svg(128, 128, app_icon()))

# Default window icon and splash screens.

save_png(ROOT / "main/app_icon.png", render_app_icon(128))
SPLASH = render(svg(800, 600, f'<g transform="translate(213 231) scale(2)">{logo(ON_DARK)}</g>'), 800, 600)
for splash in (
    "main/splash.png",
    "misc/dist/apple_embedded_xcode/godot_apple_embedded/Images.xcassets/SplashImage.imageset/splash@2x.png",
    "misc/dist/apple_embedded_xcode/godot_apple_embedded/Images.xcassets/SplashImage.imageset/splash@3x.png",
    "platform/android/java/editor/src/horizonos/assets/vr_splash.png",
    "platform/android/java/editor/src/picoos/assets/vr_splash.png",
):
    save_png(ROOT / splash, SPLASH)

# Windows.

save_svg(ROOT / "misc/dist/windows/icon_console.svg", svg(128, 128, app_icon() + CONSOLE_BADGE))
save_ico(ROOT / "platform/windows/godot.ico")
save_ico(ROOT / "platform/windows/godot_console.ico", CONSOLE_BADGE)

# macOS. App icons there have a transparent margin.

MACOS_MARGIN = 100 / 1024
save_icns(
    ROOT / "misc/dist/macos_tools.app/Contents/Resources/GodotLG.icns",
    {size: render_app_icon(size, MACOS_MARGIN) for size in (32, 64, 128, 256, 512, 1024)},
)
save_icns(
    ROOT / "misc/dist/macos_template.app/Contents/Resources/icon.icns",
    {size: render_app_icon(size, MACOS_MARGIN) for size in (32, 64, 128, 256)},
)
PROJECT_FILE = (ROOT / "misc/dist/document_icons/project.svg").read_text(encoding="utf-8")
save_icns(
    ROOT / "misc/dist/macos_tools.app/Contents/Resources/Project.icns",
    {size: render(PROJECT_FILE, size) for size in (32, 64, 128, 256, 512, 1024)},
)

# Web.

save_svg(ROOT / "misc/dist/html/logo.svg", svg(1024, 378, logo(ON_DARK), (187, 69)))

# Android. Launchers only guarantee that the middle 66 of 108 units of an adaptive icon are visible.

save_svg(ANDROID / "app/src/instrumented/assets/icon.svg", svg(128, 128, app_icon()))


def adaptive_layer(size, ink, accent=ACCENT):
    small = size * 60 / 108 <= SMALL_MARK_MAX_SIZE
    return render(svg(108, 108, mark(24, 24, 60, ink, small, accent)), size)


RESOURCES = ANDROID / "lib/src/main/res"
for folder, icon_size, layer_size in (
    ("mipmap", 192, 108),
    ("mipmap-mdpi", 48, 108),
    ("mipmap-hdpi", 72, 162),
    ("mipmap-xhdpi", 96, 216),
    ("mipmap-xxhdpi", 144, 324),
    ("mipmap-xxxhdpi", 192, 432),
):
    save_webp(RESOURCES / folder / "icon.webp", render_app_icon(icon_size))
    save_webp(RESOURCES / folder / "icon_foreground.webp", adaptive_layer(layer_size, ON_DARK))
    save_webp(RESOURCES / folder / "icon_monochrome.webp", adaptive_layer(layer_size, WHITE, WHITE))
    save_webp(RESOURCES / folder / "icon_background.webp", Image.new("RGB", (layer_size, layer_size), INK))
save_webp(RESOURCES / "drawable/splash_icon.webp", adaptive_layer(432, ON_DARK))
