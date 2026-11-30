"""Versioned, bounded Cartographer CLI workflows; no shell, network, or private runtime."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
import interop

SCHEMA = "cartographer.assets.receipt.v1"
MAX_INPUT = 32 * 1024 * 1024
MAX_OUTPUT = 128 * 1024 * 1024
MAX_FILES = 256
FORMATS = {"carto", "obj", "ply", "stl", "gltf"}
IMPORTABLE = {"obj", "ply", "stl"}
VALID_REQUEST = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}$")

class WorkflowError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code

def ordinary(path):
    st = path.lstat()
    if stat.S_ISLNK(st.st_mode) or (getattr(st,"st_file_attributes",0)&getattr(stat,"FILE_ATTRIBUTE_REPARSE_POINT",0)):
        raise WorkflowError("PATH_REJECTED","Symlinks and junctions are not accepted.")
    if not (stat.S_ISREG(st.st_mode) or stat.S_ISDIR(st.st_mode)):
        raise WorkflowError("PATH_REJECTED","Nonordinary path.")
    return st

def safe_absolute(raw):
    p = Path(raw)
    if not p.is_absolute() or ".." in p.parts or str(p).startswith(("\\\\","//")):
        raise WorkflowError("PATH_REJECTED","Use an absolute ordinary local path.")
    for part in reversed((p,*p.parents)):
        ordinary(part)
    return p.resolve(strict=True)

def relative(root, raw, directory=False):
    candidate = Path(raw)
    if candidate.is_absolute() or candidate.drive or ".." in candidate.parts or not candidate.parts:
        raise WorkflowError("PATH_REJECTED","Input must be a relative path within workspace.")
    p = safe_absolute(root/candidate)
    if not p.is_relative_to(root) or (directory and not p.is_dir()) or (not directory and not p.is_file()):
        raise WorkflowError("PATH_REJECTED","Input is outside the workspace or has the wrong kind.")
    if not directory and p.stat().st_size > MAX_INPUT:
        raise WorkflowError("INPUT_LIMIT","Input exceeds 32 MiB.")
    return p

def inspect_tree(root):
    entries=[]; count=0; total=0; pending=[root]
    while pending:
        for path in sorted(pending.pop().iterdir()):
            st=ordinary(path); count+=1
            if count>MAX_FILES: raise WorkflowError("OUTPUT_LIMIT","Too many tree entries.")
            if stat.S_ISDIR(st.st_mode): pending.append(path)
            else:
                total+=st.st_size
                if total>MAX_OUTPUT: raise WorkflowError("OUTPUT_LIMIT","Tree byte budget exceeded.")
                entries.append(path)
    return sorted(entries)

def digest(path):
    h=hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda:f.read(65536),b""):
            h.update(chunk)
    return h.hexdigest()

def json_receipt(request,operation):
    return {"schema":SCHEMA,"request_id":request,"operation":operation,"status":"pending","error":None,"inputs":[],"outputs":[],"steps":[],"limits":{"input_bytes":MAX_INPUT,"output_bytes":MAX_OUTPUT,"output_entries":MAX_FILES},"evidence_scope":"CLI exit status and artifact SHA-256, not production or visual acceptance"}

def artifact(path,root):
    return {"relative_path":path.relative_to(root).as_posix(),"bytes":path.stat().st_size,"sha256":digest(path)}

def run(args):
    receipt=json_receipt(args.request_id,args.operation)
    run_dir=None
    try:
        root=safe_absolute(args.workspace)
        if not root.is_dir() or root == Path(root.anchor):
            raise WorkflowError("PATH_REJECTED","Choose a dedicated workspace.")
        if not VALID_REQUEST.fullmatch(args.request_id):
            raise WorkflowError("INVALID_REQUEST","Invalid request ID; use 1-48 ASCII letters, digits, underscores or hyphens.")
        raw_cli=os.environ.get("CARTOGRAPHER_CLI","")
        if not raw_cli:
            raise WorkflowError("CLI_UNAVAILABLE","Set CARTOGRAPHER_CLI to a trusted public CLI executable.")
        cli=safe_absolute(raw_cli)
        if not cli.is_file() or cli.name.lower() not in {"cartographer_cli","cartographer_cli.exe"}:
            raise WorkflowError("CLI_UNAVAILABLE","Expected the public cartographer_cli executable.")
        src=relative(root,args.source,directory=args.operation=="inspect") if args.source else None
        if src and args.operation=="inspect":
            receipt["inputs"].extend(artifact(p,root) for p in inspect_tree(src))
        if src and args.operation!="inspect":
            receipt["inputs"].append(artifact(src,root))
        if args.operation in {"validate","prepare","convert","inspect"} and src is None:
            raise WorkflowError("INVALID_REQUEST","Source is required.")
        if args.operation=="inspect" and args.source_project:
            src_project=relative(root,args.source_project)
            if src_project.suffix.lower()!=".carto":
                raise WorkflowError("UNSUPPORTED_FORMAT","Expected a .carto source.")
            receipt["inputs"].append(artifact(src_project,root))
        else:
            src_project=None
        if args.operation in {"validate","prepare"} and src.suffix.lower()!=".carto":
            raise WorkflowError("UNSUPPORTED_FORMAT","Expected a .carto input.")
        if args.operation=="convert":
            input_format=src.suffix.lower().lstrip(".")
            if input_format not in IMPORTABLE|{"carto"} or args.format not in FORMATS or input_format==args.format:
                raise WorkflowError("UNSUPPORTED_FORMAT","Supported source: OBJ, PLY, STL, CARTO; target: distinct CARTO, OBJ, PLY, STL, GLTF.")
        receipt["cli_sha256"]=digest(cli)
        run_dir=root/("carto-"+args.request_id)
        if run_dir.exists() or run_dir.is_symlink():
            run_dir=None
            raise WorkflowError("OUTPUT_EXISTS","Request output already exists; use a new request ID.")
        run_dir.mkdir()
        def nice(text):
            return text.replace(str(root),"<workspace>").replace(str(root).replace("\\","\\\\"),"<workspace>")[:16000]
        def step(*items):
            command=[str(cli),*map(str,items)]
            try:
                out=subprocess.run(command,cwd=str(run_dir),timeout=60,capture_output=True,text=True,encoding="utf-8",errors="replace",check=False)
            except subprocess.TimeoutExpired:
                raise WorkflowError("CLI_TIMEOUT","Cartographer command exceeded 60 seconds.")
            receipt["steps"].append({"command":[nice(str(x)) for x in items],"exit_code":out.returncode,"stdout":nice(out.stdout),"stderr":nice(out.stderr)})
            if out.returncode != 0:
                raise WorkflowError("CLI_REJECTED","Cartographer returned a nonzero status.")
        expected=[]
        if args.operation=="preflight":
            info=subprocess.run([str(cli),"--help"],cwd=str(run_dir),timeout=60,capture_output=True,text=True,encoding="utf-8",errors="replace",check=False)
            content=info.stdout+"\n"+info.stderr
            required=["validate","import-obj","import-ply","import-stl","export-obj","export-ply","export-stl","export-gltf","prepare","inspect-prepared"]
            receipt["steps"].append({"command":["--help"],"exit_code":info.returncode,"supported_geometry_commands":[command for command in required if command in content],"stdout":"Geometry command presence inspected; unrelated commands omitted.","stderr":""})
            if not all(command in content for command in required):
                raise WorkflowError("CLI_INCOMPATIBLE","Public CLI usage did not advertise required commands.")
        elif args.operation=="demo":
            out=run_dir/"sample.carto"
            step("demo",out);step("validate",out);expected.append(out)
        elif args.operation=="validate":
            step("validate",src)
        elif args.operation=="inspect":
            command=["inspect-prepared",src]
            if src_project: command += ["--source",src_project]
            step(*command)
        elif args.operation=="prepare":
            step("validate",src)
            out=run_dir/"prepared"
            step("prepare",src,out,"scene")
            step("inspect-prepared",out,"--source",src);expected.append(out/"current")
        elif args.operation=="convert":
            if input_format=="carto":
                project=src
            else:
                project=run_dir/"imported.carto"
                step("import-"+input_format,src,project);expected.append(project)
            step("validate",project)
            if args.format!="carto":
                out=run_dir/("converted."+args.format)
                step("export-"+args.format,project,out);expected.append(out)
                if args.roundtrip and args.format in IMPORTABLE:
                    rt=run_dir/"roundtrip.carto"
                    step("import-"+args.format,out,rt)
                    step("validate",rt);expected.append(rt)
        for p in expected:
            if not p.is_file(): raise WorkflowError("ARTIFACT_MISSING","Expected CLI artifact is absent.")
        for p in inspect_tree(run_dir):
            receipt["outputs"].append(artifact(p,root))
        for item in receipt["inputs"]:
            original=root/item["relative_path"]
            if not original.is_file() or artifact(original,root)!=item:
                raise WorkflowError("SOURCE_CHANGED","Input content changed during workflow.")
        receipt["status"]="ok"
    except WorkflowError as exc:
        receipt["status"]="failed";receipt["error"]={"code":exc.code,"message":str(exc)}
    except subprocess.TimeoutExpired:
        receipt["status"]="failed";receipt["error"]={"code":"CLI_TIMEOUT","message":"Cartographer command exceeded 60 seconds."}
    except OSError:
        receipt["status"]="failed";receipt["error"]={"code":"IO_FAILURE","message":"Local file or process operation failed."}
    if run_dir and run_dir.is_dir():
        receipt_path=run_dir/"receipt.json"
        # Refuse replacing even a CLI-emitted file of that name.
        try:
            with receipt_path.open("x",encoding="utf-8") as f:json.dump(receipt,f,sort_keys=True,indent=2,ensure_ascii=True);f.write("\n")
        except OSError:
            receipt["status"]="failed";receipt["error"]={"code":"EVIDENCE_WRITE_FAILED","message":"Unable to write the non-overwriting receipt."}
    return receipt

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workspace",required=True)
    parser.add_argument("--request-id",required=True)
    parser.add_argument("--operation",required=True,choices=["preflight","demo","validate","convert","prepare","inspect"])
    parser.add_argument("--source")
    parser.add_argument("--source-project")
    parser.add_argument("--format",choices=sorted(FORMATS))
    parser.add_argument("--roundtrip",action="store_true")
    parser.add_argument("--handoff-target",choices=["dasre","vanta-public-core"])
    parser.add_argument("--correlation-id")
    args=parser.parse_args()
    if args.correlation_id is not None:
        try:interop.correlation_check(args.correlation_id)
        except interop.InteropError as exc:parser.error(str(exc))
        if not args.handoff_target:parser.error("--correlation-id requires --handoff-target")
    out=run(args)
    if args.handoff_target and out["status"]=="ok":
        try:
            common=interop.cartographer_receipt(out,tier="observed")
            handoff=interop.make_handoff(common,args.handoff_target,args.correlation_id)
            root=safe_absolute(args.workspace)
            output=safe_absolute(root/("carto-"+args.request_id))
            with (output/"interop-receipt.json").open("x",encoding="ascii") as f:f.write(interop.canonical(common).decode("ascii")+"\n")
            with (output/"interop-handoff.json").open("x",encoding="ascii") as f:f.write(interop.canonical(handoff).decode("ascii")+"\n")
            out["interop"]={"receipt":common,"handoff":handoff}
        except (OSError,WorkflowError,interop.InteropError):
            out["interop"]={"status":"failed","code":"HANDOFF_WRITE_FAILED","message":"Local workflow succeeded, but common handoff could not be written."}
            print(json.dumps(out,sort_keys=True,ensure_ascii=True));return 2
    print(json.dumps(out,sort_keys=True,ensure_ascii=True))
    return 0 if out["status"]=="ok" else 1
if __name__=="__main__":raise SystemExit(main())
