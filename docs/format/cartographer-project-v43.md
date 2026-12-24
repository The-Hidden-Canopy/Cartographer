# Cartographer project schema v43

Schema v43 is the compact schema. It stores large mesh tables as compressed
blocks inside the project text and adds an optional imported skin table. A
project is written at v43 when it has an imported skin, or a mesh with at
least 4096 vertices, faces or values in a float attribute layer. Every other
project keeps the v41 or v42 form it already used, so small projects stay
readable and diffable. A v41 or v42 project reads unchanged and saves at v43
once it qualifies. A v43 project that needs neither compact tables nor skins is
refused as non-canonical. Larger projects are also compressed as a whole; see
[Compressed project files](compressed-project-file.md).

## Compact blocks

A compact block is written inline as:

    <raw bytes> <crc32> <stored bytes> <base64>

The base64 text carries one raw DEFLATE stream (RFC 1951). The CRC-32
(IEEE 802.3, as in zlib and PNG) covers the raw bytes. Readers refuse a block
when its declared sizes exceed their bounds, it fails to inflate to exactly
`raw bytes`, input is left over, or the checksum does not match. The encoder is
deterministic, so a save followed by a reload and another save gives the same
text. Cartographer's encoder and decoder live in
`libs/core/include/carto/core/compact_codec.hpp`. VANTA's reader carries the
same code.

Compact tables replace the record forms. At v43 a table at or above the 4096
threshold must be compact and a smaller one must use records:

- `VERTICES_PACKED <count> f32|f64 <block>`: vertex id deltas as LEB128
  varints, then x, y and z for every vertex. They are stored as float32 when
  every coordinate is exactly a float32, otherwise as float64, with the bytes
  grouped by byte position so that the slowly varying sign and exponent
  bytes form long runs.
- `FACES_PACKED <count> <block>`: for each face, the face id delta, the
  corner count, and each corner as the zigzag-encoded delta from the previous
  corner's vertex id.
- `ATTRIBUTE_COMPACT f32|f64 <scalar count> <block>`: the layer's scalars in
  serialized order, little-endian and not shuffled, because per-corner layers
  repeat whole values that the compressor finds directly.

The v41 `ATTRIBUTE_PACKED` record is still read in v41 and v42 projects and is
refused in v43.

## Imported skins

`IMPORTED_SKINS <count>` follows the retarget clip table. Each
`IMPORTED_SKIN` record holds the identity, revision, digest and quoted bytes of
a `CARTOGRAPHER_IMPORTED_SKIN 1` document: the skinned object, its kinematic
graph identity, the joint objects, the binding header, the clips, and an
`INFLUENCES` block. The influences block is a compact block with a leading
vertex count and head size. The head holds, for each influenced vertex, the
index delta, the influence count and each joint id as varints. Every weight
follows as a float64, byte-plane shuffled, so weights round-trip bit for bit.

## Measured size

Measured on Condition model 4890 (16 parts, 72,924 vertices, 145,712
triangles) and on a 299,388-vertex skinned creature import. The figures are in
`docs/verification` with the commit that introduced this schema.
