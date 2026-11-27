"""Legacy entry point; overlay isolation now uses the complete-frame scheduler."""
import runpy
from pathlib import Path

runpy.run_path(str(Path(__file__).with_name('test_display_scheduler.py')), run_name='__main__')
