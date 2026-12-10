"""Narrow shared Hidden Canopy data-only receipt/handoff contract."""
import hashlib
import json
import re
RECEIPT_SCHEMA="hidden-canopy.plugin-receipt.v1"
HANDOFF_SCHEMA="hidden-canopy.plugin-handoff.v1"
DIGEST=re.compile(r"^sha256:[0-9a-f]{64}$")
CORRELATION=re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$")
CARTO_WORKFLOWS={"preflight","demo","validate","convert","prepare","inspect"}
VANTA_WORKFLOWS={"verify_source_snapshot":"verification","verify_license_delivery":"verification","inventory_public_packages":"manifest_metadata","inspect_headless_example_contract":"source_contract_inspection","inspect_public_sdk_contract":"documented_interface_inspection","inspect_headless_example_output":"caller_supplied_output"}
CARTO_KIND="cartographer-asset-receipt"
CARTO_SCOPE="static-asset-metadata"
VANTA_KIND="vanta-public-evidence-receipt"
VANTA_SCOPE="public-source-evidence"
class InteropError(ValueError):
    def __init__(self,code,message):
        super().__init__(message);self.code=code

def fail(code,message):raise InteropError(code,message)
def canonical(value):
    try:return json.dumps(value,ensure_ascii=True,sort_keys=True,separators=(",",":"),allow_nan=False).encode("ascii")
    except (ValueError,TypeError,RecursionError):fail("INVALID_JSON","Value is not canonical JSON.")
def digest(value):return "sha256:"+hashlib.sha256(canonical(value)).hexdigest()
def exact(obj,keys):
    if type(obj) is not dict or set(obj)!=set(keys):fail("INVALID_SHAPE","Expected exact interoperable fields.")
def bounded_int(x,lo,hi):return type(x) is int and lo<=x<=hi
def digest_ok(x):return type(x) is str and bool(DIGEST.fullmatch(x))
def tier_ok(x):return x in ("observed","experimental")
def identity(producer,operation,code,input_obj,evidence):
    body={"schema":RECEIPT_SCHEMA,"producer":producer,"operation":operation,"status":"accepted","code":code,"input_sha256":digest(input_obj),"evidence":evidence}
    return {**body,"receipt_id":digest(body)}
def validate_producer_receipt(receipt):
    exact(receipt,("schema","producer","operation","status","code","input_sha256","evidence","receipt_id"))
    if receipt["schema"]!=RECEIPT_SCHEMA or receipt["status"]!="accepted" or not digest_ok(receipt["input_sha256"]) or not digest_ok(receipt["receipt_id"]):
        fail("INVALID_RECEIPT","Receipt schema/status/digest mismatch.")
    if receipt["receipt_id"]!=digest({k:v for k,v in receipt.items() if k!="receipt_id"}):
        fail("RECEIPT_ID_MISMATCH","Receipt ID does not match canonical body.")
    e=receipt["evidence"]
    if receipt["producer"]=="cartographer":
        exact(e,("artifact_kind","scope","contract_tier","workflow","input_count","output_count","step_count"))
        if receipt["operation"]!="asset.metadata.describe" or receipt["code"]!="ASSET_RECEIPT_ACCEPTED" or e["artifact_kind"]!=CARTO_KIND or e["scope"]!=CARTO_SCOPE or not tier_ok(e["contract_tier"]) or type(e["workflow"]) is not str or e["workflow"] not in CARTO_WORKFLOWS or not bounded_int(e["input_count"],0,256) or not bounded_int(e["output_count"],0,256) or not bounded_int(e["step_count"],1,16):
            fail("INVALID_RECEIPT","Cartographer metadata claims differ from the supported contract.")
    elif receipt["producer"]=="vanta-public-core":
        exact(e,("artifact_kind","scope","contract_tier","workflow","evidence_kind"))
        if receipt["operation"]!="public.evidence.describe" or receipt["code"]!="PUBLIC_EVIDENCE_ACCEPTED" or e["artifact_kind"]!=VANTA_KIND or e["scope"]!=VANTA_SCOPE or not tier_ok(e["contract_tier"]) or type(e["workflow"]) is not str or VANTA_WORKFLOWS.get(e["workflow"])!=e["evidence_kind"]:
            fail("INVALID_RECEIPT","VANTA metadata claims differ from the supported contract.")
        if e["evidence_kind"] in {"manifest_metadata","caller_supplied_output"} and e["contract_tier"]!="experimental":
            fail("INVALID_RECEIPT","Manifest metadata and supplied output remain experimental.")
    else:fail("UNSUPPORTED_PRODUCER","Producer not supported by this local contract.")
    return receipt
def cartographer_receipt(local_receipt,tier="observed"):
    if type(local_receipt) is not dict or local_receipt.get("schema")!="cartographer.assets.receipt.v1" or local_receipt.get("status")!="ok" or local_receipt.get("error") is not None:
        fail("LOCAL_RECEIPT_FAILED","A successful local asset workflow is required.")
    workflow=local_receipt.get("operation")
    if type(workflow) is not str or workflow not in CARTO_WORKFLOWS or not tier_ok(tier):fail("INVALID_RECEIPT","Unknown local workflow.")
    keys=("inputs","outputs","steps")
    if not all(type(local_receipt.get(k)) is list for k in keys):fail("INVALID_RECEIPT","Missing bounded workflow metadata.")
    counts=[len(local_receipt[k]) for k in keys]
    if not (0<=counts[0]<=256 and 0<=counts[1]<=256 and 1<=counts[2]<=16):fail("INVALID_RECEIPT","Workflow metadata exceeds limits.")
    evidence={"artifact_kind":CARTO_KIND,"scope":CARTO_SCOPE,"contract_tier":tier,"workflow":workflow,"input_count":counts[0],"output_count":counts[1],"step_count":counts[2]}
    return validate_producer_receipt(identity("cartographer","asset.metadata.describe","ASSET_RECEIPT_ACCEPTED",local_receipt,evidence))
def vanta_receipt(local_receipt,force_experimental=False):
    if type(local_receipt) is not dict or local_receipt.get("schema")!="vanta.public.evidence.v1" or local_receipt.get("status")!="ok" or local_receipt.get("error") is not None:
        fail("LOCAL_RECEIPT_FAILED","A successful local evidence workflow is required.")
    workflow=local_receipt.get("operation");kind=local_receipt.get("evidence_kind")
    if type(workflow) is not str or VANTA_WORKFLOWS.get(workflow)!=kind:fail("INVALID_RECEIPT","Unknown evidence workflow.")
    tier="experimental" if force_experimental or kind in {"manifest_metadata","caller_supplied_output"} else "observed"
    evidence={"artifact_kind":VANTA_KIND,"scope":VANTA_SCOPE,"contract_tier":tier,"workflow":workflow,"evidence_kind":kind}
    return validate_producer_receipt(identity("vanta-public-core","public.evidence.describe","PUBLIC_EVIDENCE_ACCEPTED",local_receipt,evidence))
def correlation_check(value):
    if type(value) is not str or not CORRELATION.fullmatch(value):fail("INVALID_CORRELATION","Invalid correlation ID.")
def make_handoff(receipt,consumer,correlation_id=None):
    r=validate_producer_receipt(receipt);p=r["producer"]
    if consumer=="dasre":operation="evidence.validate"
    elif consumer=="vanta-public-core" and p=="cartographer":operation="asset.metadata.admit"
    else:fail("UNSUPPORTED_ROUTE","No compatible data-only consumer operation.")
    e=r["evidence"]
    result={"schema":HANDOFF_SCHEMA,"producer":p,"consumer":consumer,"operation":operation,"input":{"artifact_kind":e["artifact_kind"],"artifact_sha256":digest(r),"artifact_bytes":len(canonical(r)),"producer_receipt_id":r["receipt_id"],"summary":{"status":"metadata_admitted","scope":e["scope"],"contract_tier":e["contract_tier"]}}}
    if correlation_id is not None:
        correlation_check(correlation_id);result["correlation_id"]=correlation_id
    return result
def admit_cartographer_handoff(handoff,receipt=None):
    if type(handoff) is not dict:fail("INVALID_HANDOFF","Handoff object required.")
    keys=("schema","producer","consumer","operation","input")
    exact(handoff,(*keys,"correlation_id") if "correlation_id" in handoff else keys)
    if handoff["schema"]!=HANDOFF_SCHEMA or handoff["producer"]!="cartographer" or handoff["consumer"]!="vanta-public-core" or handoff["operation"]!="asset.metadata.admit":fail("UNSUPPORTED_ROUTE","Handoff does not address VANTA asset metadata.")
    if "correlation_id" in handoff:correlation_check(handoff["correlation_id"])
    data=handoff["input"];exact(data,("artifact_kind","artifact_sha256","artifact_bytes","producer_receipt_id","summary"));summary=data["summary"]
    exact(summary,("status","scope","contract_tier"))
    if data["artifact_kind"]!=CARTO_KIND or not digest_ok(data["artifact_sha256"]) or not digest_ok(data["producer_receipt_id"]) or not bounded_int(data["artifact_bytes"],1,65536) or summary["status"]!="metadata_admitted" or summary["scope"]!=CARTO_SCOPE or not tier_ok(summary["contract_tier"]):
        fail("INVALID_HANDOFF","Unsupported asset metadata shape, scope, or digest.")
    attachment_check="not_supplied";verification_scope="metadata_shape_only"
    if receipt is not None:
        r=validate_producer_receipt(receipt)
        expected=make_handoff(r,"vanta-public-core",handoff.get("correlation_id"))
        if expected!=handoff:fail("ATTACHMENT_MISMATCH","Canonical attached receipt does not match handoff.")
        attachment_check="canonical_receipt_match";verification_scope="canonical_receipt_consistency_only"
    evidence={"source_producer":"cartographer","artifact_kind":data["artifact_kind"],"artifact_sha256":data["artifact_sha256"],"artifact_bytes":data["artifact_bytes"],"producer_receipt_id":data["producer_receipt_id"],"summary":summary,"attachment_check":attachment_check,"verification_scope":verification_scope}
    return identity("vanta-public-core","asset.metadata.admit","ASSET_METADATA_ADMITTED",handoff,evidence)
