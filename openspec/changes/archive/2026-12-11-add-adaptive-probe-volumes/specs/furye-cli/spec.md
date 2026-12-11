## ADDED Requirements

### Requirement: furye-cli SHALL bake adaptive probe volumes headlessly

`furye-cli` SHALL provide `bake-probes <scene> [--volume <name>] [--output <path>] [--samples <n>] [--bounces <n>] [--jobs <n>]`. It SHALL bake all enabled volumes or one named volume; output requires one selection, and overrides affect only that bake. It SHALL use the shared baker and atomic writer without a window or GPU context, print progress and statistics, and return nonzero on selection, loading, validation, cancellation, or write failure.

#### Scenario: Headless Sponza bake

- **WHEN** `furye-cli bake-probes sponza_gi.bin --volume GI --jobs 4` runs on a machine without a display
- **THEN** the named volume is baked without creating a graphics context
- **AND** the command reports brick, probe, validity, elapsed-time, and output-path statistics and exits zero only after a valid complete asset is written

#### Scenario: Invalid selection fails without damaging assets

- **WHEN** the requested volume name is absent, ambiguous, disabled, or combined with an invalid output/quality argument
- **THEN** the command exits nonzero with an actionable message
- **AND** no existing probe asset is truncated or replaced

#### Scenario: CLI and editor bakes are equivalent

- **WHEN** the CLI and editor bake the same unchanged scene snapshot with identical effective settings
- **THEN** both assets have identical content hashes and runtime placement
