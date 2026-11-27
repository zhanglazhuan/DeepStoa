"""Compile/run actual SD blob, index and folder-import code on the host."""
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
build = root / "build" / "app_storage_host"
build.mkdir(parents=True, exist_ok=True)
compiler = shutil.which("gcc")
if not compiler:
    raise SystemExit("gcc is required")
exe = build / "test_app_storage.exe"
command = [compiler, "-std=gnu11", '-DAPP_DATA_ROOT="data/.deepstoa"',
           "-include", str(root / "tools/tests/app_storage_mocks/host_compat.h")]
for directory in ["tools/tests/app_storage_mocks", "system/controller", "apps/anki"]:
    command += ["-I", str(root / directory)]
command += [str(root / name) for name in [
    "tools/tests/test_app_storage.c", "system/controller/app_storage.c",
    "apps/anki/index_store.c", "apps/anki/source_sync.c"]]
command += ["-o", str(exe)]
subprocess.run(command, check=True)
with tempfile.TemporaryDirectory(dir=build) as work:
    subprocess.run([str(exe)], cwd=work, check=True)

for name, sources in [
    ("index_store", ["apps/anki/tests/index_store_host_test.c", "apps/anki/index_store.c", "apps/anki/blob_store.c"]),
    ("rating_journal", ["apps/anki/tests/rating_journal_host_test.c"]),
]:
    target = build / (name + ".exe")
    subprocess.run([compiler, "-std=gnu11", "-I", str(root / "apps/anki/tests/mocks"),
                    "-I", str(root / "apps/anki"), *[str(root / p) for p in sources],
                    "-o", str(target)], check=True)
    subprocess.run([str(target)], check=True)
