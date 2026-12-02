# Canopy evidence review v2 — depth and boundaries

Design proposal for human-reviewed optional metadata. The existing v1 companion and product's native runtime contracts remain unchanged. This is not instrumentation, automatic reasoning, evaluation code or authorization.

## Semantic depth

* **Identity and history:** exact claim, source, artifact and observation identities, revisions, optional digest, and separate event/observation/record times. Historical truth does not establish current validity. A missing memory does not establish that no event occurred.
* **Scope and scale:** distinguish claims about scalars, aggregates, existential/universal statements, conditions and forecasts. Record population, units, time span, context and measurement boundary. Coverage retains eligible/included/excluded counts where known; unknown is not zero. Do not compare mismatched denominators or infer a universal result from one observation.
* **Relationships and composition:** typed, explicitly evidenced relationships are review annotations; identities remain distinct from display names. A component claim does not establish a combined claim. Association is not causal proof; a reported reason is not a demonstrated cause. Duplicate records are not automatically duplicate events.
* **Evidence state:** observed, reported, inferred, projected, unknown, unavailable, invalid, conflicting and not applicable are distinguishable. Null or omitted metadata must not be mistaken for a negative fact. A forecast is not an observation.
* **Comparison and adaptation:** baseline and candidate remain separately identified. Report matched conditions or uncertainty, explicitly retain limits and independently reviewed evidence. Do not infer acceptance or correction solely from a change.
* **Authority and meta-correctness:** identify human review role, decision scope and expiry, independent reference and observation-method/instrument limitations. A valid record or passing check is not proof of the underlying claim, nor permission to act.

The companion [v2 schema](CANOPY_EVIDENCE_REVIEW_V2.schema.json) only describes annotations. Referential integrity, evidence relevance, independence, validity intervals and count reconciliation require human review; JSON shape validity alone is insufficient. No runtime producer is represented as supporting this extension. No new logging, collection, privacy scope, external export or behavior changes are implied.
