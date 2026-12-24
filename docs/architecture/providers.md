# Capability provider registry

`carto_providers` resolves capabilities instead of naming a concrete private
or vendor implementation. Built-in and future external providers use the same
descriptor and lifecycle path.

## Lifecycle

```text
discovered -> inspected -> registered -> verified -> ready -> loaded
```

Each stage transition is explicit. Version mismatch, missing dependency,
untrusted provider, load failure, unsupported capability, and unavailability
remain distinct states. A capability query returns a ready/loaded descriptor;
if a matching provider exists but is not ready, the diagnostic includes the
provider states rather than flattening the failure into a generic plugin error.

Provider descriptors contain only bounded metadata: stable ID, kind,
capabilities, semantic version, and trust class. The registry does not load
code, grant permissions, access a project, or imply that a provider has been
verified merely because it was discovered.

## Built-ins and future adapters

The in-process OBJ, PLY, STL, and deterministic glTF interchange functions are
registered through this path and the CLI requires their capabilities to be
ready before invoking them. The actual functions remain statically linked and
deterministic; registry resolution is a lifecycle/authority gate, not dynamic
loading. Hosted providers and moat runtime adapters remain outside the public
target graph. Other external providers and adapters require provenance,
licensing, and release evidence before they move into the public graph.

## Generated surface contract

`CARTO_SURFACE_PROVIDER_ROOT` opts a build into procedural surface generators.
The directory's `provider.cmake` defines `carto_surface_provider`, which
exposes `<carto/surface_provider_factory.hpp>` with
`carto::surface_provider::make_provider()` returning a
`procedural::ProceduralSurfaceProvider`. The default public build has none.
Material studio lists whatever the provider declares, draws a lit swatch and
adds the result to the project; the CLI offers the same through `surfaces` and
`add-surface`. Every set of maps passes `generate_surface` first, then enters
the project through the ordinary glTF material import. Maps are opaque and
tile on both axes unless the provider declares cut-out or blended coverage, or
an edge that does not wrap, as for a leaf or a strip of hair.

## Sculpt preview contract

The desktop can opt into a host-supplied `SculptPreviewProvider` through
`CARTO_SCULPT_PREVIEW_PROVIDER_ROOT`; the default public build remains
standalone. The provider evaluates a source mesh and authored sculpt stack
into disposable compiled geometry without mutating either input. Its result
must retain the source revision, vertex IDs, triangle indices, face IDs and
edge mappings, and its bounds must contain every evaluated position. The
viewport and explicit sculpt export apply the same admission checks and report
invalid results rather than treating them as current evaluated geometry.

The provider is installed by a trusted host. These structural checks do not
independently prove that an otherwise valid result was computed from the
requested stack; providers remain responsible for validating their inputs.

## Cloth artifact compatibility

The production receipt API distinguishes `cloth-simulation` from a derived
`cloth-rest-pose` artifact. Recipe version 2 writes each artifact kind by name
(`PRODUCT cloth-rest-pose ...`), so kind identity no longer depends on enum
order, and the reader refuses names it does not know.

Recipe version 1 encoded artifact kinds as integers: public recipes use 6 for a
cloth rest pose and 7 for a cloth simulation. Some pre-consolidation recipes
used those two values in the opposite order under the same version number, and
also used 8 for a kind the public build does not define. Their bytes are ambiguous without
provenance. `ProductionRecipe::deserialize` still opens version 1 text, but
always in the public order. A caller that knows a version 1 recipe came from a
pre-consolidation build must open it with
`ProductionRecipe::migrate_v1(text, RecipeV1KindOrder::pre_consolidation)`,
which swaps the two cloth kinds, re-sorts the products and validates the
result. Value 8 is refused in both orders because the public build has no
matching kind. Saving either result writes version 2. Recipe digests, and
therefore cook keys, change with the version 2 encoding.
This API alone does not imply that a cloth solver or editor integration is
available in the public build.
