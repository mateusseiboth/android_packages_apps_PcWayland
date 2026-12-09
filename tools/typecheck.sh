#!/bin/bash
# Compiles the app (core + Android sources) on the host with the tree's Kotlin compiler against the
# framework jar of a previous build (out/soong/.intermediates). A quick check before a full build; it
# builds no APK and runs nothing.
#   tools/typecheck.sh [WORK_DIR]
set -e
HERE=$(cd "$(dirname "$0")/.." && pwd)
TOP=${ANDROID_BUILD_TOP:-$(cd "$HERE/../../.." && pwd)}
WORK=${1:-$HERE/build/typecheck}
INTER=$TOP/out/soong/.intermediates
rm -rf "$WORK" && mkdir -p "$WORK/gen"

# R with the ids the code uses: strings, layouts, view ids, mipmaps, drawables.
python3 - "$HERE/res" "$WORK/gen/R.kt" <<'PY'
import re, sys, xml.etree.ElementTree as ET
from pathlib import Path
res = Path(sys.argv[1])
root = ET.parse(res / "values" / "strings.xml").getroot()
ids = set()
for layout in (res / "layout").glob("*.xml"):
    ids |= set(re.findall(r'@\+id/([a-z0-9_]+)', layout.read_text()))
kinds = {
    "string": [e.get("name") for e in root if e.tag == "string"],
    "layout": sorted(f.stem for f in (res / "layout").glob("*.xml")),
    "id": sorted(ids),
    "mipmap": sorted(f.stem for f in res.glob("mipmap*/*.xml")),
    "drawable": sorted({f.stem for f in res.glob("drawable*/*") if f.suffix in (".xml", ".png", ".webp")}),
}
blocks = []
for kind, names in kinds.items():
    body = "\n".join(f"        const val {n} = {i + 1}" for i, n in enumerate(names))
    blocks.append(f"    object {kind} {{\n{body}\n    }}")
open(sys.argv[2], "w").write("package org.lineageos.pcwayland\n\nobject R {\n" + "\n".join(blocks) + "\n}\n")
PY

CP=$INTER/frameworks/base/framework-minus-apex/android_common/combined/framework.jar
# android.system (Os, OsConstants) lives in the ART module's core library, not in framework.jar.
CORE_LIBART=$(ls "$INTER"/libcore/core-libart/android_common*/javac/core-libart.jar 2>/dev/null | head -1)
[ -n "$CORE_LIBART" ] && CP=$CP:$CORE_LIBART
JAVA_OPTS="-Xmx1536m" nice -n 19 "$TOP/external/kotlinc/bin/kotlinc" -no-reflect -jvm-target 21 \
  -cp "$CP" -d "$WORK/out" "$HERE/core/src" "$HERE/src" "$WORK/gen"
echo "typecheck: ok"
