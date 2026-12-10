# D3D12 bake dispatch timing — source handoff

Previously desktop and CLI bake receipts populated `gpu_milliseconds` from the
projection worker's wall time, which includes host work, shader setup, submission,
waiting and readback. That was not a GPU device-duration measurement. Existing
historical receipts remain unchanged and must not be reinterpreted as dispatch
timestamps.

The projection worker now optionally records two compute-queue timestamp queries
around the dispatch, resolves them to a bounded readback buffer, checks ordering
and conversion bounds, and seals the resulting nanosecond interval into its
transient evidence digest. Wall time remains a distinct field. Worker evidence
version is 3, so newly derived worker and platform identities change. When the
compute queue has no timestamp capability, the worker may still return a report
with no dispatch time, but D3D12 bake publication refuses: the existing receipt
schema requires a numeric GPU time and cannot express unknown. The D3D12
publication functions independently compare the supplied receipt value with the
sealed worker interval and refuse a total GPU-time admission budget, because the
dispatch measurement excludes transfer and other device work. Desktop and CLI populate it from that interval and
preflight timing before creating tile staging directories. The normal CLI now
labels worker wall and device dispatch time separately.

This is source work only. No build, test, device execution or performance
measurement was run. The timing interval covers the compute dispatch between
queue timestamps, not uploads, readback, CPU work or total GPU activity. No
throughput, end-to-end latency or production promotion is claimed. Timestamp
query indices 4094 and 4095 are used in each compute command list and resolved
within that list; integration must verify device queue ownership and concurrent
submission behavior on supported adapters.

Changed: `libs/d3d12/include/carto/d3d12/projection_worker.hpp`,
`libs/d3d12/src/projection_worker.cpp`, `libs/d3d12/src/bake_graph.cpp`,
`apps/desktop/bake_workflow.hpp`, `apps/cli/main.cpp`, this handoff and the
local work queue. No project or receipt-file schema is migrated. Existing
admission, source/target checks, parity gate and publication paths remain in
place. A receipt cannot authorize a mutation or infer human approval.

Integration must verify timestamp-capable and unavailable queues, measured tick
conversion including zero and overflow, resource cleanup, queue concurrency,
tampered timing or receipt refusal, total GPU-time budget refusal, CLI and
desktop no-staging refusal,
source/target drift, CPU artifact parity, cancellation and previous receipt
readability. Compare against independent device timestamps, not host wall time.
The worker ABI and versioned identities changed and consumers must rebuild.
The earlier `gpu_wall_nanoseconds` CLI field is now `worker_wall_nanoseconds`,
with a separate `gpu_dispatch_nanoseconds`; scripts may need adjustment.

Rollback requires reverting the worker evidence version/field and all receipt
consumers together. This restores the previous misleading receipt behavior, so
disable D3D12 receipt publication or correct its schema before relying on the
rollback. Preserve historical artifacts and unrelated work. Rejected: reporting
zero for unavailable device timing, calling host wall time GPU execution time,
or claiming measurements without a device run.
