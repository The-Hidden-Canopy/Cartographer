# Reference-image shared decode source handoff

The reference-image queue requires verified project-local sources and explicit
handling of missing, stale and unsupported images. The application now exposes
a shared PNG/JPEG/TGA decode operation over the current plane's verified blob.
It bounds decoded pixels to 16,777,216, pins the source digest and dimensions,
and uses the existing asset decoder, which rejects unsupported color metadata
and returns an explicit platform limitation for PNG/JPEG when unavailable.
The existing TGA-specific API remains available.

The UI wrapper requires the displayed project generation and revision both
before and after decoding. The desktop Decode image pixels action now uses that
wrapper and retains its existing digest, source identity, generation, locator,
extent and visibility checks before upload. No cached or fallback pixels are
substituted on failure. This is read-only; no project document, history, journal
or source registry is mutated by decoding. The existing desktop decoder helper
is retained for existing consumers and its independent regression target.

No tests, builds, native interaction or GPU work were run, as requested. The
shared API's PNG/JPEG/TGA paths, stale displayed snapshots, decoder failures,
platform-specific behavior and native upload need integration verification.
Camera projection, depth-tested reference planes and color-managed decoding
remain separate open work. Roll back the shared application/UI methods and the
desktop call-site change together. Guessing color transforms or substituting a
previous image when its source is unavailable was rejected.
