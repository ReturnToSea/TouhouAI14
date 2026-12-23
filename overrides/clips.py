"""MkDocs hook: where the site's clips come from. They are kept in a project of their own (TouhouAI14-clips),
so this one stays small. A clip that is here in docs/media is used from here (previews on the PC); on GitHub
none are, and the address below is used."""

import re
from pathlib import Path

ONLINE = "https://returntosea.github.io/TouhouAI14-clips/"


def on_page_content(html, page, config, files):
    def place(match):
        name = match.group(2)
        here = Path(config["docs_dir"]) / "media" / name
        return match.group(0) if here.exists() else f'src="{ONLINE}{name}"'
    return re.sub(r'src="((?:\.\./)*media/)([\w-]+\.mp4)"', place, html)
