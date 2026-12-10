# Authoring viewport prop review

On a D3D12 build, `cartographer_authoring_review` captures the existing native
authoring viewport from a saved project and a Radiance RGBE environment:

```text
cartographer_authoring_review PROJECT HDR NEW_DIRECTORY WIDTH HEIGHT TARGET_X TARGET_Y TARGET_Z DISTANCE YAW PITCH VERTICAL_FOV [FRAMES off|on [environment|scene [DISPLACED_OBJECT_ID]]] [--hdr-high|--hdr-ultra]
```

Angles are radians. The optional frame count (1–120) makes a complete orbit;
the last argument enables or disables temporal history. Without the optional
arguments the tool captures one frame with history disabled. Image output is
bounded to 1 GiB and the native viewport extent limit; the separate journal
also consumes disk space. The directory must be new. The first display image
is `frame.ppm` and later frames are `frame-0001.ppm`, etc.; `frame.pfm` is the
first frame's little-endian, bottom-up linear RGB float data. The display is
Reinhard tone mapped, sRGB encoded, and uses exposure EV 0.

The tool decodes Radiance HDR into one of three lighting tiers and records
the source digest, quality and both extents. It uses a journaled in-memory
project copy with the supplied environment and no authored direct lights.
The optional object ID displaces a visible mesh in the review request.
The saved project and its asset store remain the source of record.

The optional scene mode uses a bounded opaque color/depth snapshot on D3D12.
Environment mode samples only the authored HDR. The native v9 material packet
accepts up to two UV sets, optical texture maps and RGBA channel extraction.
Graph outputs for transmission or anisotropy can use the explicit high-precision
glTF bake. Native anisotropy uses an authored tangent frame. The CPU reference
evaluates environment transmission without tracing the scene snapshot.

The receipt records the camera, source and per-frame display digests, GPU
timestamps, temporal eligibility, and logical allocation figures. A failed
capture may leave its output directory available for inspection.

The manual GPU integration check is:

```text
python tests/authoring_review_capture_tests.py EXECUTABLE PROJECT HDR NEW_PARENT TARGET_X TARGET_Y TARGET_Z DISTANCE YAW PITCH VERTICAL_FOV
```

It checks the GPU-generated PPM/PFM relationship, distinct frames, journal and
source identity, both temporal modes, and refusal of existing or excessive
output. It requires a compatible GPU and a suitable caller-owned project.
