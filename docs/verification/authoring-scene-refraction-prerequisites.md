# Scene-refraction descriptor prerequisite

The native authoring viewport's v9 surface path uses seventeen sampled
texture tables and 45 root constants. Its opaque color and depth snapshots
are t9 and t10. The 64-DWORD graphics limit and the separate seven sampled
textures for compute still apply. The targeted graphics fixture covers the
graphics boundary and checks native readback of an alternate texture binding.

The native path draws opaque geometry, snapshots HDR color and depth, then
draws potentially transmissive materials. The refraction shader checks opaque
depth and draw identity before using a scene hit. Misses fall back to the
authored environment. The request defaults to a 256 MiB logical snapshot
budget and lets the caller select environment-only transmission. The CPU
reference evaluates authored environment transmission. The desktop checkbox
changes preview state.

## Historical prop review

An amber-bottle 4K capture on a Quadro P5200 showed a rectangular artifact
above the label with this option enabled. A foreground-depth guard fixed an
independently reproduced foreground leak but did not remove the bottle artifact.
Moving the paper backing out of view in a disposable render request removed
the rectangle; moving only the printed artwork did not. The backing wraps
around the bottle, so this isolates the contributor without proving whether
its appearance is physically correct.
The source and lighting receipts, captures and existing environment-only
comparison must be retained for follow-up; this failure prevents treating the
approximation as accepted glass quality.
