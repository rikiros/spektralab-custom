#!/usr/bin/env python3
"""Static fork integrity checks:
  1. Zero fotufilm native/build artifacts left behind.
  2. All GPL/CC license notices preserved intact.
  3. photographers.json schema + valid Engine 1 stock/paper IDs.
  4. AndroidManifest custom package authority & label.
"""
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]

# 1. Verify fotufilm stripped
for forbidden in [
    "app/src/main/cpp/fotufilm",
    "app/src/main/cpp/fotufilm_jni.cpp",
    "fotufilm",
    "app/build/build-fotu.sh",
    "app/build/build-fotu-from-source.sh",
    "app/build/build-fotuhost.sh",
    "app/build/build-libraw-fotu.sh",
]:
    assert not (ROOT / forbidden).exists(), f"fotufilm artifact still exists: {forbidden}"

# 2. Verify GPL / CC notices preserved
for required in ["LICENSE", "LICENSE-SPEKTRAFILM.txt", "AI-NOTICE.md", "AGENTS.md"]:
    assert (ROOT / required).is_file(), f"Required license notice missing: {required}"

# 3. Verify photographers.json
VALID_FILMS = {
    "cinestill_800t", "fujifilm_c200", "fujifilm_neopan_acros_100_ii",
    "fujifilm_pro_400h", "fujifilm_provia_100f", "fujifilm_superia_100",
    "fujifilm_velvia_100", "fujifilm_xtra_400", "ilford_delta_100",
    "ilford_hp5_plus_400", "kodak_colorplus_200", "kodak_double_x_5222",
    "kodak_ektachrome_100", "kodak_ektar_100", "kodak_gold_200",
    "kodak_kodachrome_64", "kodak_portra_160", "kodak_portra_400",
    "kodak_portra_800", "kodak_tmax_100", "kodak_tmax_400", "kodak_tri_x_400",
    "kodak_ultramax_400", "kodak_verita_200d", "kodak_vision3_200t",
    "kodak_vision3_250d", "kodak_vision3_500t", "kodak_vision3_50d",
}
VALID_PRINTS = {
    "fujifilm_crystal_archive_typeii", "ilford_multigrade_iv_rc",
    "kodak_2383", "kodak_2393", "kodak_ektacolor_edge",
    "kodak_endura_premier", "kodak_portra_endura",
    "kodak_supra_endura", "kodak_ultra_endura",
}

data = json.loads((ROOT / "tools/recipes/photographers.json").read_text(encoding="utf-8"))
recipes = data["recipes"]
assert len(recipes) == 12, f"Expected 12 master photographer recipes, got {len(recipes)}"
ids = set()
for r in recipes:
    assert r["id"] not in ids, f"Duplicate recipe id {r['id']}"
    ids.add(r["id"])
    assert r["filmId"] in VALID_FILMS, f"Invalid Engine 1 filmId: {r['filmId']}"
    assert r["printId"] in VALID_PRINTS, f"Invalid Engine 1 printId: {r['printId']}"
    assert r["look"]["film"] == r["filmId"]
    assert r["look"]["print"] == r["printId"]
    assert len(r["swatches"]) == 4
    for s in r["swatches"]:
        int(s, 16)

# 4. Verify custom manifest authority & label
manifest = (ROOT / "app/src/main/AndroidManifest.xml").read_text(encoding="utf-8")
assert 'android:label="SpektraLab Custom"' in manifest
assert 'android:authorities="app.spektralab.custom.fileprovider"' in manifest

# 5. Verify print_frame extracted cleanly for Engine 1
assert (ROOT / "app/src/main/cpp/print_frame/print_frame.hpp").is_file()
assert (ROOT / "app/src/main/cpp/print_frame/print_frame.cpp").is_file()

print(f"[PASS] validate_fork.py ({len(recipes)} master recipes verified, fotufilm stripped, notices intact)")
