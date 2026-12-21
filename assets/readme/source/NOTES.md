# README visual sources

- `hero-layout.svg` defines the 1200 × 428 header. It uses the original
  `../brand/quarkstar-logo.webp`.
- `../brand/hero.webp` is the self-contained 2400 × 856 render used by GitHub.
- `../architecture.svg` is the editable Builder workflow strip.

To regenerate the header, make a temporary copy of the layout and replace its
logo reference with a base64 `data:image/webp` URL for the original file.
Render the temporary SVG at 2× with `rsvg-convert`, then encode the PNG using
`cwebp -q 90 -m 6`. Keep the relative logo path in the editable source.

The [clean-room policy](../../../docs/dev/CLEAN_ROOM.md) limits original raster
branding and its README renders to `assets/readme/brand/`.
