## ADDED Requirements

### Requirement: furye-cli SHALL bake adaptive probe volumes headlessly

`furye-cli` SHALL provide `bake-probes <scene> [--volume <node-name>] [--output <path>] [--samples <count>] [--bounces <count>] [--jobs <count>]`. With no volume selector it SHALL bake every enabled volume in the scene; a selector SHALL choose exactly one named volume. `--output` SHALL be valid only for a single selected volume. Quality overrides SHALL affect that bake and the asset's recorded settings but SHALL NOT silently rewrite other scene settings. The command SHALL use the same placement, baker, validation, and atomic asset writer as the editor, create no window or GPU context, print progress and final statistics, and return nonzero for selection, loading, validation, cancellation, or write failures.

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
