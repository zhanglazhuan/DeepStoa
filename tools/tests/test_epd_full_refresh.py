"""Legacy test entry point; full/fast/gray transactions now live in display_panel."""
import runpy
from pathlib import Path

runpy.run_path(str(Path(__file__).with_name('test_display_panel.py')), run_name='__main__')
