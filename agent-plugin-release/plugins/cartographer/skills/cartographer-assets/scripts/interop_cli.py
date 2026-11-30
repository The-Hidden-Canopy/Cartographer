"""Data-only Cartographer interoperability. Reads bounded JSON from stdin and writes JSON to stdout."""
import argparse
import json
from pathlib import Path
import sys
import interop
MAX_INPUT=65536
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation",choices=["capabilities","describe","handoff"])
    parser.add_argument("--target",choices=["dasre","vanta-public-core"],default="dasre")
    parser.add_argument("--correlation-id")
    args=parser.parse_args()
    try:
        if args.operation=="capabilities":
            manifest=Path(__file__).resolve().parents[3]/"interop"/"capabilities.json"
            data=json.loads(manifest.read_text(encoding="utf-8"))
        else:
            raw=sys.stdin.buffer.read(MAX_INPUT+1)
            if len(raw)>MAX_INPUT:interop.fail("INPUT_LIMIT","Interoperability input exceeds 64 KiB.")
            try:value=json.loads(raw)
            except (ValueError,UnicodeError,RecursionError):interop.fail("INVALID_JSON","Expected one bounded JSON object.")
            if args.operation=="describe":
                # External producer data is supplied claims, not an observed local run.
                data=interop.cartographer_receipt(value,tier="experimental")
            else:
                if type(value) is not dict or value.get("producer")!="cartographer":interop.fail("UNSUPPORTED_PRODUCER","Expected a Cartographer metadata receipt.")
                data=interop.make_handoff(value,args.target,args.correlation_id)
        print(interop.canonical(data).decode("ascii"));return 0
    except (OSError,interop.InteropError) as e:
        code=e.code if isinstance(e,interop.InteropError) else "IO_FAILURE"
        body={"schema":interop.RECEIPT_SCHEMA,"producer":"cartographer","operation":"asset.metadata.describe" if args.operation=="describe" else "evidence.export","status":"rejected","code":code,"input_sha256":None,"evidence":None}
        print(interop.canonical({**body,"receipt_id":interop.digest(body)}).decode("ascii"));return 1
if __name__=="__main__":raise SystemExit(main())
