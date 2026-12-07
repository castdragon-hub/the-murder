import os, subprocess, sys

# Runs idf.py with MSYSTEM scrubbed from the environment (the MSYS runtime
# re-injects it into direct children, and idf.py silently does nothing when
# it is present).
SRC = r"C:\Projects\wardriveesp\source"
PY = r"C:\Espressif\tools\python\v6.0.1\venv\Scripts\python.exe"
IDF = r"C:\esp\v6.0.1\esp-idf"

env = dict(os.environ)
env.pop("MSYSTEM", None)
env["IDF_PATH"] = IDF
env["IDF_TOOLS_PATH"] = r"C:\Espressif\tools"
env["IDF_PYTHON_ENV_PATH"] = r"C:\Espressif\tools\python\v6.0.1\venv"
env["ESP_IDF_VERSION"] = "6.0.1"
env["ESP_ROM_ELF_DIR"] = r"C:\Espressif\tools\esp-rom-elfs\20241011"
env["PATH"] = ";".join([
    r"C:\Espressif\tools\python\v6.0.1\venv\Scripts",
    r"C:\Espressif\tools\cmake\4.0.3\bin",
    r"C:\Espressif\tools\ninja\1.12.1",
    r"C:\Espressif\tools\ccache\4.12.1\ccache-4.12.1-windows-x86_64",
    r"C:\Espressif\tools\xtensa-esp-elf\esp-15.2.0_20251204\xtensa-esp-elf\bin",
    env.get("PATH", ""),
])

args = sys.argv[1:] or ["--version"]
sys.exit(subprocess.call([PY, os.path.join(IDF, "tools", "idf.py")] + args, env=env, cwd=SRC))
