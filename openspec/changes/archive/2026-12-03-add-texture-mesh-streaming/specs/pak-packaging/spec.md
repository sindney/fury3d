# pak-packaging

## MODIFIED Requirements

### Requirement: The pak format SHALL use an EOF footer, a path-keyed index, and per-entry compression blocks

The `.pak` layout SHALL be: a data region of sequentially stored entry payloads, an index region, and a fixed-size footer at end of file. The footer SHALL carry a magic, a format version, the index offset and size, and a content hash of the index. The index SHALL map each canonical path to entry metadata: data offset, uncompressed size, compression codec (`none` or `lz4`), compression block size, the per-block compressed sizes, a SHA-1 hash of each uncompressed block, and a content hash (SHA-1) of the complete uncompressed payload, plus the boot entry's path. Index paths SHALL be normalized (forward slashes, defined case policy) so lookups are deterministic across pack and load. Readers SHALL locate the index via the footer (never by scanning) and SHALL validate the footer magic, version, and index hash before mounting.

The stream-capable pak version SHALL require block hashes for every compressed entry. Readers SHALL mount a supported prior version for whole-entry compatibility reads, but entries without block hashes SHALL NOT be served as verified partial reads.

#### Scenario: Index round-trips entry metadata

- **WHEN** a pak is written with an entry `a/b.png` of 1000 bytes uncompressed, LZ4-compressed
- **THEN** reading the index yields the offset, uncompressed size 1000, codec `lz4`, the block records, a SHA-1 hash for each uncompressed block, and the SHA-1 of the 1000 bytes for `a/b.png`

#### Scenario: Unknown pak version is rejected clearly

- **WHEN** the runtime opens a pak whose footer magic or format version it does not support
- **THEN** it fails with an error naming the pak version and the supported versions (no crash, no partial mount)

#### Scenario: Tampered index is rejected

- **WHEN** the index bytes of a pak are modified after packaging
- **THEN** mounting fails with an index integrity error

#### Scenario: Deterministic index order

- **WHEN** the same scene is packaged twice with unchanged inputs
- **THEN** the two index listings are identical (entries in a defined sorted order)

#### Scenario: Prior-version pak remains whole-read compatible

- **WHEN** the runtime mounts a supported prior-version pak whose index lacks block hashes
- **THEN** whole-entry reads retain their existing integrity behavior
- **AND** a ranged streaming request is rejected with a repackage-required error rather than an unverified partial read

### Requirement: Package SHALL compress entries in fixed-size blocks with an uncompressed option

Package SHALL compress entry payloads with LZ4 in fixed-size blocks (64 KB, matching UE's pak chunk granularity) by default and SHALL accept an option to store entries uncompressed for maximum read speed. Block-level compression SHALL be what the index records, so a reader can decompress a single block without touching the rest of the entry. Package SHALL compute and record each uncompressed block's SHA-1 hash before compression, allowing ranged readers to verify only intersecting blocks. An entry whose compressed blocks total >= its source size SHALL be stored uncompressed instead, and the index SHALL record what was actually done.

#### Scenario: Default package compresses in blocks

- **WHEN** package runs with default options on a scene with a 1 MB passthrough asset
- **THEN** that entry's index record shows codec `lz4`, block size 65536, one compressed-size record per 64 KB block, and one block hash per block

#### Scenario: Block hashes cover the uncompressed source

- **WHEN** package compresses an entry containing two full blocks and one partial block
- **THEN** each recorded hash equals the SHA-1 of the corresponding uncompressed source block
- **AND** the final block hash covers only the partial block's actual byte count

#### Scenario: Uncompressed packaging for load speed

- **WHEN** package runs with `--compression none`
- **THEN** every entry's index record shows codec `none` and no block records

#### Scenario: Incompressible entry falls back to store

- **WHEN** an entry compresses to a size >= its source size
- **THEN** it is stored uncompressed and its index record says so
