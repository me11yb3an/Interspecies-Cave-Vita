"""Build the extra Stage 3 clear rows from exact game art.

This developer helper now calls the converter's shared bake, so a clean
conversion writes the same seven rows as this script.
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
UI = ROOT / "dist" / "Interspecies Cave" / "ui"
DATA = ROOT / "UdonGame" / "UdonGame_Data"
sys.path.insert(0, str(ROOT / "tools"))
import udonge_pack  # noqa: E402
import UnityPy  # noqa: E402


def main():
    env = UnityPy.load(str(DATA))
    udonge_pack.write_stage3_clear_rows(env, str(DATA), str(UI))


if __name__ == "__main__":
    main()
