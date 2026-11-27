"""Compile/run the production scheduler with no ESP-IDF dependencies."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='deepstoa-scheduler-') as temp:
    exe = Path(temp) / 'test.exe'
    subprocess.run(['gcc', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
                    '-I', str(root / 'system/controller'),
                    str(root / 'tools/tests/test_display_scheduler.c'),
                    str(root / 'system/controller/display_scheduler.c'),
                    str(root / 'system/controller/display_refresh_policy.c'), '-o', str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=30)
