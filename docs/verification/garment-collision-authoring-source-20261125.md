# Garment collision capsule authoring: source handoff

The Sculpt instrument can review saved collision capsules on a source-bound
garment and submit an explicitly confirmed add, update or removal. Capsule
endpoints and radius are mesh-local authored intent, not a measured body,
runtime collider, simulated fit or proof of collision quality. Selecting an
existing identity is required to update or remove it; a create intent refuses
if that identity already exists. The existing GarmentAsset validator governs
identity uniqueness, finite coordinates, radius and count bounds.

The application requires a human action and rechecks project generation and
revision, the selected visible unlocked mesh object, mesh revision, source
namespace and garment digest. All shared instances must be unlocked. A retained
cloth-rest-pose receipt blocks editing instead of being silently invalidated.
Edits stage on a candidate document and pass through the existing undoable
project history command; no garment serialization version or solver is added.

Integration should cover add/update/remove, duplicate and globally conflicting
identities, invalid or extreme coordinates and radius, stale source and changed
selection, locked shared instances, retained receipts, no-op updates, AI action
refusal, undo/redo and save/reopen. It must separately inspect native controls
and actual CPU-cloth behavior and fitting on a reviewed asset. No tests, builds,
native interaction, simulation or persistence run was performed for this
continuation. Roll back the action, UI and dispatch bindings together while
retaining previously authored garment bytes and any cloth receipt.
