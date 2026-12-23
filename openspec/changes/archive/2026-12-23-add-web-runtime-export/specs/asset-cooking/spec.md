# asset-cooking delta

## MODIFIED Requirements

### Requirement: Cook SHALL map each texture to a block-compressed format by usage and cook target

Cook SHALL accept a `--texture-target` option with values `legacy`, `modern`, and `web`. The format mapping SHALL be:

| Texture usage | `legacy` target | `modern` target | `web` target |
| --- | --- | --- | --- |
| Color, no alpha | BC1 | BC7 | uncompressed RGBA8 |
| Color + alpha | DXT5 (BC3) | BC7 | uncompressed RGBA8 |
| Normal map | BC5 | BC5 | uncompressed RGBA8 |
| HDR | uncompressed HDR | uncompressed HDR (BC6H blocked on tool support) | uncompressed RGBA16F |

Texture usage SHALL be derived from the texture's cook settings (sRGB flag, normal-map flag, HDR source format). When the host is macOS, the default native target SHALL be `legacy` (macOS GL caps at 4.1 with no BPTC support); on other native hosts the default SHALL be `modern`. An explicit `--texture-target` always overrides the host default. The `web` target SHALL produce mip-complete KTX2 with no whole-file supercompression and no optional GPU compression-feature requirement. The runtime KTX2 loader SHALL accept the emitted uncompressed vkFormats and upload their level bytes with correct WebGPU row alignment.

#### Scenario: Legacy mapping on macOS by default

- **WHEN** a native cook runs on macOS without `--texture-target`
- **THEN** a color texture with alpha cooks to DXT5
- **AND** a normal map cooks to BC5

#### Scenario: Modern mapping when requested

- **WHEN** cook runs with `--texture-target modern`
- **THEN** a color texture with alpha cooks to BC7
- **AND** an HDR texture passes through uncompressed (BC6H requires a toolchain with uastc-hdr support)

#### Scenario: Web mapping is portable

- **WHEN** cook runs with `--texture-target web`
- **THEN** color/normal outputs are uncompressed KTX2 RGBA8 with full mips and HDR output is RGBA16F
- **AND** the manifest records `web`

#### Scenario: Explicit native target overrides host default

- **WHEN** cook runs on macOS with `--texture-target modern`
- **THEN** the modern mapping is used (the user accepts the pak will not render compressed textures on macOS GL)
