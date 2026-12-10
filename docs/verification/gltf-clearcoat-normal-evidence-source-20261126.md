# glTF clearcoat-normal loss evidence — source continuation

The bounded material importer still cannot represent `clearcoatNormalTexture`.
For an optional clearcoat extension it now returns the exact raw texture-info
JSON token, its SHA-256 digest and the source material's zero-based index in a
transient inspection list. The existing loss warning names that index and
digest. The parent import result identifies the complete captured source by
artifact digest; the application material-library and scene paths already keep
their source artifact in the project content-addressed store. A caller can use
the raw token to locate the omitted source data without interpreting it as an
admitted texture binding. Tokens above 64 KiB refuse the import, and the
existing 32-material bound limits their aggregate count.

Required clearcoat extensions with this input still fail closed. For an
optional descriptor within the existing UV0 texture profile, the transient
record also contains an inspected temporary image/sampler/UV/transform binding
and finite non-negative normal scale. The inspection marks the binding as
linear with glTF's +Y normal convention. Unsupported, malformed or negative
scale descriptors retain only raw evidence; a missing inspected value does not
establish that the source is invalid under every glTF profile. The raw token is
not itself semantically validated, persisted as a material field, remapped,
rendered, or exported; successful optional import remains explicitly lossy.
The material catalog format and VANTA decoder are unchanged. Durable lossless
normal-map representation, normal scale and texture-transform semantics,
variants, sampling, export and coordinated consumers remain open.

Changed `libs/io/include/carto/io/gltf_material_import.hpp`,
`libs/io/src/gltf_material_import.cpp`, the work queue, and this handoff. No
tests, builds, shader compilation or runtime import were performed. Integration
needs required/optional cases, absent and repeated descriptors, material-index
mapping, exact token and digest verification, malformed/oversized inputs,
source-package and GLB cases, warning propagation, and source-blob retention.
The transient list adds bounded copies and changes the C++ aggregate API; it
does not create a new project schema or authority. Roll back the list and
warning detail together; retain any stored source blobs and existing imported
projects. Rejected declaring a raw token to be a supported material binding or
silently dropping the original source.

The typed inspection continuation changes the same importer header and source
and this handoff. It does not alter required-extension admission or add a
material catalog slot. The inspected texture and sampler IDs belong to the
temporary import catalog and must not be used as project identities. Integration
must cover UV0 and transformed bindings, sampler/image bounds, scale zero and
negative values, unsupported UVs/extensions, malformed descriptors, optional
loss behavior, and the absence of persistent or rendered claims. No tests,
builds, shader compilation, or runtime import were performed. Roll back the two
optional inspected fields and their decoding while retaining raw loss evidence.
