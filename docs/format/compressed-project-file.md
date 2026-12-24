# Compressed project files

Cartographer saves a `.carto` project compressed when its text is 64 KiB or
larger and compression makes it smaller. Smaller projects stay plain text. The
compressed file holds the exact project text, so the schema, digests and
revisions are the same in either form, and both forms open everywhere in
Cartographer. VANTA opens both from commit ddf494a58a1 on.

## Layout

    CARTOGRAPHER_PACKED 1 <text bytes> <crc32> <blocks>\n
    <block> <block> ...

Each block is a 32-bit little-endian stored size followed by one raw DEFLATE
stream (RFC 1951). Every block except the last holds 1 MiB of text. The CRC-32
(IEEE 802.3) covers the whole text. A reader refuses a file when the declared
size exceeds its limit, a block does not inflate to its exact size, bytes are
left over, or the checksum does not match.

The code is `pack_document` and `unpack_document` in
`libs/core/include/carto/core/compact_codec.hpp`. Read a project file's bytes
as text with `ProjectDocument::read_file_text`.

A save unpacks its own output and compares it with the project text before it
replaces the file.

## Copies for older tools

A tool that predates this form, such as a game pinned to an older VANTA, needs
plain text:

- Desktop: File > Save Uncompressed Copy...
- Command line: `cartographer_cli save-uncompressed <project.carto> <new.carto>`

A copy leaves the open project, its file and its history alone.

## Measured size

| Project | Text | Compressed |
| --- | --- | --- |
| Gas price board | 0.82 MB | 0.10 MB |
| General store, motel | 0.18-0.19 MB | 0.03 MB |
| 15 spheres with generated surfaces | 5.52 MB | 0.72 MB |
