# Native Cartographer package contract (candidate)
Keep ProjectDocument serialization and prepared-scene publication canonical. The compressed container is transport, not a new source revision. OBJ/glTF remain common interchange; lossless authoring and prepared products remain separate logical entries referring to the same digest.

## Content depth
The existing PreparedSceneEnvelope enumerates render mesh, lookdev draw package, world model, material catalog, texture source, semantic sidecar, connection graph, physical twin, collision candidates, navigation, kinematic graph, temporal clip, archetype, world position/material ID maps, character skeleton, weights, morphs, clips and secondary data. Preserve every included product, format version, identity and exact digest. A capability marked unsupported or preserved_source is not runtime validated. No invented products: missing required dependencies fail existing publication checks.
## Package admission
A verified publication and matching saved document are the only input. Use prepared_publication_freshness, verify selected revision once, require complete product digest closure. Package authoring source, canonical prepared manifest and every included product. Keep source namespace/revision/digest, material bindings, correspondence, dependency disposition and capability evidence in the authoritative manifest, not contradictory copies in the index.
## Native representation
Independent 1 MiB blocks; choose raw for already compressed or incompressible data. Little-endian versioned index; bounded entry and block counts, checked sizes and offset arithmetic, canonical ordering, no overlapping byte ranges. SHA-256 index, entries and blocks, explicit codec identifiers. One open handle for index and payload reads; no extraction path required. Hashes establish integrity, not authenticity. Use established Zstandard via explicit CMake package (no implicit download) and raw-only fallback if optional writer; readers explicitly reject unsupported codec. No private runtime dependency.
## Qualification
Exact full source round-trip through ProjectDocument; exact prepared payload and root digest; selected read verifies only requested blocks plus authoritative index/manifest; verify all on full admission. Cold and warm repeated reads, memory and bytes per asset, corruption and truncated data refusal, stale source/revision, unknown codec, missing product, raw fallback and empty entry handling. Compare same mesh channels with OBJ and GLB without silently discarding attributes; separately report full authoring size and prepared size. No VANTA modification yet.

## Experimental evidence (2026-12-07)
Python prototype only; no native reader or writer is shipped by this change. Four real authoring documents round-tripped byte-for-byte with independent 1 MiB Zstandard level-3 blocks:
| Fixture | Uncompressed bytes | Indexed bytes |
|---|---:|---:|
| Small asset | 9,511 | 2,425 |
| Large vegetation A | 48,745,208 | 5,740,679 |
| Large vegetation B | 35,048,421 | 4,155,790 |
| Character | 45,792,674 | 5,201,033 |

A coupled scene fixture preserved the authoring document, its prepared manifest and 16 prepared products: 11,887,501 bytes became 7,786,554 bytes. All entries reconstructed exactly; source/manifest digest matched. Selected access to a 952,224-byte mesh required approximately 87 KB of index and compressed payload reads. Index and selected-product corruption were rejected by the prototype. These results are not native parsing or performance comparisons against OBJ/glTF.

Block-size comparison on the coupled fixture (payload only, excluding index):
| Block size | Blocks | Payload bytes |
|---|---:|---:|
| 64 KiB | 194 | 7,812,838 |
| 256 KiB | 57 | 7,797,912 |
| 1 MiB | 25 | 7,780,289 |
| 4 MiB | 18 | 7,773,723 |

No duplicate blocks were found in this fixture. A 1 MiB initial profile balances smaller reads and compression; qualification must cover more assets, exact authoring reopen, native prepared product reading, bounded memory, and equivalent OBJ/glTF inputs before promotion to the default save path.
