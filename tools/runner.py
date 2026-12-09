import os, subprocess, sys

# Runs idf.py with MSYSTEM scrubbed from the environment (the MSYS runtime re-injects it into direct children, and
# idf.py silently does nothing when it is present). Point it at your ESP-IDF install with the usual variables:
#   IDF_PATH             the ESP-IDF checkout (6.0.1)
#   IDF_PYTHON_ENV_PATH  ESP-IDF's Python virtual environment
#   IDF_TOOLS_PATH       ESP-IDF's tools folder (optional)
# Usage: python tools/runner.py <idf.py arguments>     (e.g. build, -p COM5 flash monitor)
# Or skip all this and build with PlatformIO: see README.md.

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(os.path.dirname(HERE), "source")
IDF = os.environ.get("IDF_PATH")
VENV = os.environ.get("IDF_PYTHON_ENV_PATH")
if not IDF or not VENV:
    sys.exit("runner.py: set IDF_PATH and IDF_PYTHON_ENV_PATH to your ESP-IDF install (or use PlatformIO)")
PY = os.path.join(VENV, "Scripts" if os.name == "nt" else "bin", "python")

env = dict(os.environ)
env.pop("MSYSTEM", None)
args = sys.argv[1:] or ["--version"]
sys.exit(subprocess.call([PY, os.path.join(IDF, "tools", "idf.py")] + args, env=env, cwd=SRC))
