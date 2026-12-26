#!/usr/bin/env python3
"""Generate the Fury3D wireframe cat logo SVGs."""

import argparse
from pathlib import Path

ORANGE = '#FF5A1F'
OUTER = 'M104 82L220 152L256 142L292 152L408 82L414 254L434 340L366 420L290 450L222 450L146 420L78 340L98 254Z'
EARS = 'M104 82L174 224L220 152M408 82L338 224L292 152'
EYES = 'M140 258L232 282L210 320L154 304ZM372 258L280 282L302 320L358 304Z'
NOSE = 'M236 340L276 340L256 364Z'
MOUTH = 'M256 364L256 384L236 396M256 384L276 396'


def parse_args():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output-dir', type=Path, default=Path(__file__).resolve().parent)
    parser.add_argument('--font', type=Path, default=Path('/System/Library/Fonts/Avenir Next.ttc'))
    parser.add_argument('--font-index', type=int, default=2, help='TTC index; 2 is Avenir Next Demi Bold')
    return parser.parse_args()


def load_font(path, index):
    if path.suffix.lower() == '.ttc':
        return TTCollection(str(path)).fonts[index]
    return TTFont(str(path))


def build_wordmark(font):
    from fontTools.misc.transform import Transform
    from fontTools.pens.svgPathPen import SVGPathPen
    from fontTools.pens.transformPen import TransformPen

    glyph_set = font.getGlyphSet()
    cmap = font.getBestCmap()
    scale = 94 / font['head'].unitsPerEm
    tracking = 2.0
    x_cursor = 0
    paths = []
    for char in 'FURY3D':
        glyph_name = cmap[ord(char)]
        pen = SVGPathPen(glyph_set)
        transform_pen = TransformPen(pen, Transform(scale, 0, 0, -scale, x_cursor, 0))
        glyph_set[glyph_name].draw(transform_pen)
        paths.append(pen.getCommands())
        x_cursor += glyph_set[glyph_name].width * scale + tracking
    width = x_cursor - tracking
    return ''.join(f'<path d="{path}"/>' for path in paths), (512 - width) / 2


def wireframe():
    return f'''<g fill="none" stroke="{ORANGE}" stroke-linecap="round" stroke-linejoin="round">
    <path d="{EARS}" stroke-width="5.5"/>
    <path d="{EYES}" stroke-width="7"/>
    <path d="{NOSE}" stroke-width="6"/>
    <path d="{MOUTH}" stroke-width="6"/>
    <path d="{OUTER}" stroke-width="8"/>
  </g>'''


# Small-size cut: the full mark's strokes drop below one pixel at icon
# sizes, so the outline is four times heavier and the eyes and nose are
# solid. The inner ear lines and mouth are dropped; they only add noise.
def small_wireframe():
    return f'''<g fill="none" stroke="{ORANGE}" stroke-linecap="round" stroke-linejoin="round">
    <path d="{OUTER}" stroke-width="36"/>
  </g>
  <g fill="{ORANGE}">
    <path d="{EYES}"/>
    <path d="{NOSE}"/>
  </g>'''


def background_rect(background_name, baked):
    if not baked:
        return ''
    color = '#000000' if background_name == 'dark' else '#FFFFFF'
    return f'  <rect width="512" height="512" fill="{color}"/>\n'


def make_mark(background_name=None, baked=False):
    treatment = f'for {background_name} backgrounds' if background_name else 'with a transparent background'
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512" role="img" aria-labelledby="title desc">
  <title id="title">Fury3D cat mark {treatment}</title>
  <desc id="desc">An orange angular wireframe cat face with pointed ears, angry eyes, and a simple nose and mouth.</desc>
{background_rect(background_name, baked)}  {wireframe()}
</svg>
'''


def make_small_mark():
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512" role="img" aria-labelledby="title desc">
  <title id="title">Fury3D cat mark for small sizes</title>
  <desc id="desc">An orange angular cat face with a heavy outline and solid angry eyes and nose, drawn to stay legible at icon sizes.</desc>
  {small_wireframe()}
</svg>
'''


def make_lockup(background_name, text_color, wordmark, word_x, baked):
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="512" height="512" viewBox="0 0 512 512" role="img" aria-labelledby="title desc">
  <title id="title">Fury3D cat logo for {background_name} backgrounds</title>
  <desc id="desc">An orange wireframe cat face above an uppercase FURY3D wordmark.</desc>
{background_rect(background_name, baked)}  <g transform="translate(72 20) scale(.72)">{wireframe()}</g>
  <g fill="{text_color}" transform="translate({word_x:.2f} 458)" aria-label="FURY3D">{wordmark}</g>
</svg>
'''


def write(path, content):
    path.write_text(content)
    print(path)


def main():
    args = parse_args()
    args.output_dir.mkdir(parents=True, exist_ok=True)
    wordmark, word_x = build_wordmark(load_font(args.font, args.font_index))
    write(args.output_dir / 'fury3d-mark-transparent.svg', make_mark())
    write(args.output_dir / 'fury3d-mark-small.svg', make_small_mark())
    for name, text_color in [('dark', '#FFFFFF'), ('light', '#000000')]:
        write(args.output_dir / f'fury3d-mark-on-{name}.svg', make_mark(name, True))
        write(args.output_dir / f'fury3d-logo-on-{name}.svg', make_lockup(name, text_color, wordmark, word_x, True))
        transparent_lockup = make_lockup(name, text_color, wordmark, word_x, False)
        write(args.output_dir / f'fury3d-logo-transparent-on-{name}.svg', transparent_lockup)


if __name__ == '__main__':
    main()
