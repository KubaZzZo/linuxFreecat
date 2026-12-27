"""Collect the notices from the actual inputs of the pinned Mihomo build."""
from pathlib import Path
import re
import sys
from zipfile import ZipFile

bundle, sdk = map(Path, sys.argv[1:])
source = bundle / "source"
notice = re.compile(r"^(?:licen[cs]e|copying|notice|copyright|patents|authors)(?:[.-].*)?$", re.I)


def include(label, data):
    print(f"\n--- {label} ---\n")
    print(data.decode("utf-8", errors="replace").strip())


print("Mihomo v1.19.35, MetaCubeX and contributors. See COPYING (GPL-3.0).")
print("The following notices apply to individual components.")
print(source.joinpath("README.md").read_text().split("## Credits\n", 1)[1])
for name in ("transport/kcptun/LICENSE.md", "transport/hysteria/conns/faketcp/LICENSE"):
    include(name, (source / name).read_bytes())
include("Additional upstream notices", Path(__file__).with_name("mihomo-credits.txt").read_bytes())
for path in sorted(sdk.rglob("*")):
    if path.is_file() and notice.fullmatch(path.name):
        include("Go/" + str(path.relative_to(sdk)), path.read_bytes())

for path in sorted((bundle / "proxy").rglob("*.zip")):
    with ZipFile(path) as archive:
        names = sorted(n for n in archive.namelist() if notice.fullmatch(Path(n).name))
        if not names:
            raise SystemExit(f"Missing module notice in {path.name}")
        for name in names:
            include(name, archive.read(name))
