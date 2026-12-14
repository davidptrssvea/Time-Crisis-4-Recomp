"""Build the in-place patch from the very same payload used by Setup."""
import ast
import zipfile
from pathlib import Path


def build_patch():
    with zipfile.ZipFile("beta.zip") as source:
        tree = ast.parse(source.read("app/system256/tc4-link/updates.py"))
        files = next(ast.literal_eval(stmt.value) for stmt in tree.body if isinstance(stmt, ast.Assign)
                     and getattr(stmt.targets[0], "id", None) == "FILES")
        version = source.read("app/" + files[-1]).decode("ascii").strip()
        with zipfile.ZipFile("Time-Crisis-4-Update.zip", "w", zipfile.ZIP_DEFLATED) as out:
            for name in files:
                out.writestr(name, source.read("app/" + name))
            out.writestr("UPDATE.txt", (
                f"Time Crisis 4 for Windows   /   v{version}\r\n\r\n"
                "For existing installations only. Close the game and launcher.\r\n"
                "Extract this ZIP into the folder containing Play Time Crisis 4.exe.\r\n"
                "Replace the matching files, then open Play Time Crisis 4.exe.\r\n"
                "Your dump, saves and settings are not included or replaced.\r\n"
            ))
