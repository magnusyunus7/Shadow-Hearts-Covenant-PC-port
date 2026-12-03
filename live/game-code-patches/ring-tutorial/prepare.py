from pathlib import Path
import re
p=Path('C:/shc/config/overlays/FIELD.toml')
s=p.read_text()
s=s.replace('entry_points = [','entry_points = [\n  "ovl_entry_004AC000@0x004AC000",\n  "ovl_entry_004AC0B0@0x004AC0B0",')
Path('FIELD.toml').write_text(s)
