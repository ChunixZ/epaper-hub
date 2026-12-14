"""Validate local Markdown and HTML references from the project docs."""
import re
from pathlib import Path
from urllib.parse import unquote, urlsplit

ROOT = Path(__file__).resolve().parents[1]
sources = [ROOT / name for name in ("README.md", "CHANGELOG.md", "gateway/README.md")]
sources.extend(ROOT.glob("clients/*/README.md"))
sources.extend(ROOT.glob("contracts/*.md"))
sources.extend(ROOT.glob("docs/**/*.md"))
sources.extend(ROOT.glob("docs/**/*.html"))

broken = []
checked = 0
for source in sources:
    for md, html in re.findall(r'\]\(([^)]+)\)|(?:href|src)="([^"]+)"', source.read_text(encoding="utf-8")):
        link = urlsplit(md or html)
        if link.scheme or link.netloc or link.path.startswith(("/", "$")):
            continue
        target = source.parent / unquote(link.path) if link.path else source
        checked += 1
        if not target.exists():
            broken.append((source, link.path))
        elif link.fragment and target.suffix == ".html":
            ids = re.findall(r'\bid="([^"]+)"', target.read_text(encoding="utf-8"))
            if unquote(link.fragment) not in ids:
                broken.append((source, md or html))
for source, reference in broken:
    print(f"{source.relative_to(ROOT)} -> {reference}")
print(f"{checked} references, {len(broken)} broken")
raise SystemExit(bool(broken))
