# Biological scalar field desktop view — source continuation

The biological source instrument can explicitly load the saved, revision-bound
field metadata, select a scalar statistical-shading field, and choose a local
`CBF32LE1` sample blob. The existing field compiler checks the exact blob
digest, header, sample count, finite values and authored bounds before a
read-only preview is retained. The project generation, revision, source key
and source payload digest fence the view; a changed source suppresses it until
the user loads the current metadata and blob again.

The view shows at most 512 individual samples per window in their authored
index order. The grayscale strip is quantized and normalized to the declared
range; hovering displays the corresponding original float32 value and units.
The user can move the first sample index without averaging or dropping the
other samples from the retained preview. The view labels itself as indexed
and non-spatial. It neither infers sample positions nor writes authoring data,
executes a provider, publishes a result, or changes runtime state. The blob is
read only after an explicit file choice and is retained in memory as a
digest-matched snapshot, not a live file watch.

Changed files: `apps/desktop/main.cpp`, `apps/desktop/CMakeLists.txt`, this
handoff and `docs/roadmap.md`. The desktop target now links the existing
biological library directly. No project schema, dataset, training or promotion
change is claimed. No tests or builds were run, per instruction.

Integration must cover native file selection and rendering; exact digest,
wrong field, malformed or over-budget blobs, non-finite and out-of-range
samples, signed and extreme values, first/last index, sample counts exceeding
the visible window, changed project generation/revision/source, changed files
after loading, cancellation, memory limits and UI responsiveness. CPU drawing
of this indexed strip is not a spatial field renderer or GPU acceptance; those
and external biology-provider execution remain open.

Rollback by selectively removing the scalar-field desktop state and controls,
its direct `carto_biological` link, and this roadmap/handoff entry. Preserve
the existing field compiler, authored records, blobs, and unrelated dirty work.
Rejected synthetic sample positions, silent downsampling, automatic provider
execution, and treating the selected file as authoritative without its digest.
