"""Generate into the environment build directory, outside the source tree."""
from pathlib import Path
import subprocess
import sys

Import("env")
output = Path(env.subst("$BUILD_DIR")) / "web"
subprocess.check_call([sys.executable, "tools/generate_http_assets.py", str(output / "httpAssets.inc")])
env.Append(CPPPATH=[str(output)])
