# Accepted demonstration parameter boundary

Source-only continuation of the Agent Workbench demonstration format v4 work.

The accepted-task demonstration format and the native demonstration trace share
the parameterization enum, but have different wire formats. The accepted-task
reader accepts kinds through `material_region_assignment`; later kinds belong
to the native trace format. Previously accepted-task validation could accept an
edge-sharp or custom-face-normal parameterization even though its serializer
does not encode the corresponding data and its reader rejects those kinds.

Accepted-task validation now rejects parameterizations beyond its v4 wire-format
boundary before serialization. This leaves existing v1-v4 encodings and the
separate native trace validation and replay paths unchanged. It adds no new
agent mutation authority.

No tests or builds were run, per the current instruction. Integration should
verify rejection of later parameter kinds and continued v1-v4 round trips,
including material aliases, before claiming validated behavior.
