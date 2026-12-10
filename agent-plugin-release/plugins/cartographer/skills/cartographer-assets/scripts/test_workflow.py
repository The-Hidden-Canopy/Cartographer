"""Small graphic fixtures have no external resources; use a trusted CLI via env."""
import json, os, pathlib, shutil, subprocess, sys, tempfile, unittest
import interop
BASE=pathlib.Path(__file__).resolve().parents[1]
RUNNER=BASE/"scripts"/"carto_workflow.py"
class Tests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix="carto-smoke-",dir=os.environ.get("CARTOGRAPHER_TEST_ROOT"))
        self.root=pathlib.Path(self.tmp.name)
        for source in (BASE/"fixtures").iterdir():
            shutil.copyfile(source,self.root/source.name)
    def tearDown(self): self.tmp.cleanup()
    def call(self,request,operation,*args,env=None):
        cmd=[sys.executable,"-B",str(RUNNER),"--workspace",str(self.root),"--request-id",request,"--operation",operation,*args]
        p=subprocess.run(cmd,text=True,capture_output=True,timeout=90,env=env)
        out=json.loads(p.stdout)
        self.assertEqual(out["schema"],"cartographer.assets.receipt.v1")
        return p.returncode,out
    def test_missing_cli(self):
        env=dict(os.environ);env.pop("CARTOGRAPHER_CLI",None)
        rc,o=self.call("missing","preflight",env=env)
        self.assertEqual(o["error"]["code"],"CLI_UNAVAILABLE")
    def test_data_only_receipt(self):
        local={"schema":"cartographer.assets.receipt.v1","status":"ok","error":None,"operation":"convert","inputs":[{"relative_path":"local-only"}],"outputs":[{}],"steps":[{"command":"local-only"}]}
        receipt=interop.cartographer_receipt(local,tier="experimental")
        handoff=interop.make_handoff(receipt,"dasre","synthetic")
        self.assertEqual(handoff["input"]["artifact_sha256"],interop.digest(receipt))
        self.assertNotIn("local-only",interop.canonical(handoff).decode())
        self.assertNotIn("command",interop.canonical(receipt).decode())
        with self.assertRaises(interop.InteropError):
            interop.make_handoff({**receipt,"receipt_id":"sha256:"+"0"*64},"dasre")
    @unittest.skipUnless(os.environ.get("CARTOGRAPHER_CLI"),"requires public CLI")
    def test_real_cli(self):
        for request,operation,args in [
            ("preflight","preflight",[]),
            ("obj","convert",["--source","quad.obj","--format","ply","--roundtrip","--handoff-target","vanta-public-core","--correlation-id","carto-test"]),
            ("ply","convert",["--source","triangle.ply","--format","stl","--roundtrip"]),
            ("stl","convert",["--source","triangle.stl","--format","gltf"]),
            ("prep","prepare",["--source","carto-obj/imported.carto"]),
            ("inspect","inspect",["--source","carto-prep/prepared","--source-project","carto-obj/imported.carto"]),
            ("demo","demo",[]),
            ("valid","validate",["--source","carto-demo/sample.carto"]),
        ]:
            rc,o=self.call(request,operation,*args)
            self.assertEqual(rc,0,o)
            self.assertTrue((self.root/f"carto-{request}"/"receipt.json").exists())
            self.assertEqual(o["status"],"ok")
        receipt=json.loads((self.root/"carto-obj"/"interop-receipt.json").read_text())
        handoff=json.loads((self.root/"carto-obj"/"interop-handoff.json").read_text())
        self.assertEqual(receipt["evidence"]["contract_tier"],"observed")
        self.assertEqual(handoff["input"]["artifact_sha256"],interop.digest(receipt))
        self.assertEqual(handoff["operation"],"asset.metadata.admit")
        rc,o=self.call("demo","demo")
        self.assertEqual(o["error"]["code"],"OUTPUT_EXISTS")
        rc,o=self.call("bad","validate","--source","../escape.carto")
        self.assertEqual(o["error"]["code"],"PATH_REJECTED")
        rc,o=self.call("invalid","convert","--source","quad.obj","--format","obj")
        self.assertEqual(o["error"]["code"],"UNSUPPORTED_FORMAT")
if __name__=="__main__":unittest.main()
