# Nxsbuild

Nxsbuild generates a .nxs multiresolution 3D model given one or more .ply file(s):

	nxsbuild [PLY INPUT FILE(S)] [OPTIONS]

The process generates increasingly coarse partitions interleaved with mesh simplification.
Use `--nxs5` to write NXS5; otherwise nxsbuild writes NXS4. Geometry compression can be
enabled directly during either build with `--compress`.

### Options

**-o <val>**  filename of the nexus output file
**-f <val>**  number of faces per patch, default 32768. Decreasing this value allow for better resolution control but reduces rendering performance and will increase size of the dataset. Small models with very large textures might require a small value
**-t <val>**  number of triangles in the top node, default 4096
**-d <val>**  decimation method [quadric, edgelen], default is quadric
**-s <val>**  decimation factor between levels, default 0.5
**-S <val>**  decimation skipped for n levels, default 0
**-O**  use original textures, no repacking
**-a <val>**  split nodes adaptively [0-1], default 0.333
**-v <val>**  vertex quantization grid size (might be approximated)
**-q <val>**  texture quality [0-100], default 92
**-p**  generate a multiresolution point cloud
By default, input normals and vertex colors are retained. Input texture and material appearance is carried into generated node textures; NXS5 also stores material metadata.

### Geometry compression

These settings apply to both NXS4 and NXS5 and require `--compress`. Compressed output
uses the Corto geometry codec; when `-o` is omitted, the output extension is `.nxz`
instead of `.nxs`.
Every node uses the same position step. The final step follows nxsedit's power-of-two
grid quantization: `2^int(log2(requested_step))`.

**--compress**  compress each geometry patch with Corto while building; without this option geometry remains uncompressed

Choose at most one position quantization setting:

**--position-step <val>**  requested absolute position quantization step in model units; the effective step is mapped to nxsedit's power-of-two grid; mutually exclusive with `--position-bits` and an explicitly supplied `--error-factor`

**--position-bits <val>**  derive the requested step from the largest scene extent and this bit count (1-21); the effective step is mapped to nxsedit's power-of-two grid; mutually exclusive with `--position-step` and an explicitly supplied `--error-factor`

**--error-factor <val>**  derive one global step from this fraction of the global minimum node error, divided by two; default 0.1 and used when no explicit position step or bit count is given

**--normal-bits <val>**  normal quantization precision in bits (2-16); default 10

**--luma-bits <val>**  red/luma color-channel precision in bits (1-8); default 6

**--chroma-bits <val>**  green and blue/chroma color-channel precision in bits (1-8); default 6

**--alpha-bits <val>**  alpha-channel precision in bits (1-8); default 5

**--texture-step <val>**  texture-coordinate quantization step in pixels; default 0.25

For example:

```sh
nxsbuild --compress --error-factor 0.1 model.ply
nxsbuild --nxs5 --compress --position-bits 16 model.ply
```

**--normals**  force per-vertex normals
**--no-normals**  omit per-vertex normals
**--colors**  force per-vertex colors; missing input colors are initialized to zero
**--no-colors**  omit per-vertex colors
**--no-texcoords**  omit per-vertex texture coordinates
**-r <val>**  max ram used (in MegaBytes), default 2000 (WARNING: not a hard limit, increase at your risk)
