"""Build the watch with the same release number as the Mac project."""
from pathlib import Path
import tomllib

Import("env")

project = Path(env["PROJECT_DIR"]).parent / "pyproject.toml"
version = tomllib.loads(project.read_text(encoding="utf-8"))["project"]["version"]
env.Append(CPPDEFINES=[("VIBERING_VERSION", env.StringifyMacro(version))])
