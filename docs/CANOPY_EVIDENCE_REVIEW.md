# Evidence review dimensions (proposed additive contract)

This companion extends the [company engineering tenets](CANOPY_FUTURE_ENGINEERING_TENETS.md) as **human-reviewed, optional evidence metadata**. It does not change existing telemetry or ontology schema versions, instrument a live producer, authorize actions, or assert runtime acceptance. No new data collection, export or remote service is required. Existing local ownership and retention boundaries apply.

The companion [metadata schema](CANOPY_EVIDENCE_REVIEW_V1.schema.json) is a declarative review format, not an execution contract. Do not fabricate values: absent, unknown, invalid, conflicting, not applicable and observed zero are distinct. Bind any provided metadata to the cited existing evidence record and exact claim revision.

## Eight questions

- Continuity: prior/current revision, source/observation/record time, validity horizon and superseding evidence.
- Composition: identify the relationships between claims and evidence, and separately reviewed combined result. Never infer a whole from components alone.
- Counterfactual: compare a named baseline and scope; disclose whether conditions are matched and whether observed or inferred.
- Scale: preserve units, population, coverage, time window, context and limitations. A scalar is not a universal conclusion.
- Observability: separate observed, reported, inferred, projected and unknown; distinguish contradictory or invalid documents from absent evidence.
- Adaptation: distinguish the revised proposal, earlier reviewed evidence and independently observed new evidence; no automatic promotion.
- Authority: document the human review role, decision rule, scope and expiry; neither evidence nor a proposed result authorizes a change.
- Meta-correctness: name the reference, measuring instrument, review method and available independent evidence; leave unverified items explicit.

## Product evidence boundary

Creative authoring evidence: distinguish source, artifact, receipt and independently reviewed combined result. Existing local evidence ledger, operation descriptors and verification reports remain authoritative for their own scope. No telemetry export or ABI change.

See the [v2 depth proposal](CANOPY_EVIDENCE_REVIEW_V2.md) for optional structured identities, time, scope, relationships and review metadata. V1 and existing runtime contracts remain unchanged.
