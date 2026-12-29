"""Bundle the files needed to build the Render Docker image."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

root = Path(__file__).resolve().parent
frontend = root / "frontend"
backend = root / "backend"
files = [
    root / "Dockerfile",
    root / ".dockerignore",
    backend / "requirements.txt",
    backend / "cloud.py",
    *sorted((backend / "app").glob("*.py")),
    frontend / "package.json",
    frontend / "pnpm-lock.yaml",
    frontend / "pnpm-workspace.yaml",
    frontend / "index.html",
    frontend / "tsconfig.json",
    frontend / "vite.config.ts",
    *sorted(path for path in (frontend / "src").rglob("*") if path.is_file()),
]
with ZipFile(root / "cloud-upload.zip", "w", ZIP_DEFLATED) as archive:
    for path in files:
        archive.write(path, path.relative_to(root))
print("cloud-upload.zip", len(files), "files")
