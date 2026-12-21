# Iconoir (vendored subset)

[Iconoir](https://github.com/iconoir-icons/iconoir) v7.12.2 (commit
`39834e3f193bc0cca2c36bebb6a650471977433d`), MIT licensed. See `LICENSE`.

Only the icons the editor draws are kept here, under `icons/`. `editor-icons.txt`
lists them one per line; CMake embeds that list into the editor as
`EIcon` + the SVG sources (`engine/Tools/embed_iconoir.cmake`).

To add an icon: copy `icons/regular/<name>.svg` from the upstream clone into
`icons/`, add `<name>` to `editor-icons.txt`, re-run CMake. The enum identifier
is derived from the file name (`box-3d-point` -> `EIcon::Box3dPoint`).
