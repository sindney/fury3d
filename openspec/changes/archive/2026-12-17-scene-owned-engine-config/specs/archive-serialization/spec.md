## MODIFIED Requirements

### Requirement: Archives SHALL preserve the existing scene envelopes and schema

The JSON archive SHALL read and write the named-field scene document. The `.bin` transport SHALL remain the existing LZ4-compressed envelope around that document, and `.json` SHALL remain plain UTF-8 JSON. `FileUtil` load/save functions and extension dispatch SHALL construct the appropriate archive and invoke the shared scene serializer; they SHALL NOT maintain type-specific field logic.

Existing version defaults, rejection of newer unsupported versions, path-keyed asset identity, working-directory resolution, and memory-backed texture extraction SHALL remain in force. The scene format version SHALL be incremented for the removal of engine-wide fields from `renderSettings`. Console variable values SHALL live in the sibling config file and SHALL NOT appear in the scene document.

#### Scenario: Existing compressed scene loads through an archive

- **WHEN** a supported `.bin` scene is loaded
- **THEN** its LZ4 envelope is decoded before JSON archive deserialization
- **AND** the resulting scene has the same assets and hierarchy as before the serialization migration

#### Scenario: Save by extension selects the envelope only

- **WHEN** the same scene is saved to `.json` and `.bin`
- **THEN** both outputs contain equivalent scene documents
- **AND** only compression and formatting differ

#### Scenario: Scene document carries no console variable values

- **WHEN** a scene with a sibling config file is saved
- **THEN** the scene document has no `config` object
- **AND** the sibling file holds the values
