#!/usr/bin/env python3
"""Rebuild stage2_shot.udp from the PC data without rebuilding the stage packs."""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import UnityPy
from udonge_pack import write_stage2_shots

DATA = "UdonGame/UdonGame_Data"
OUT = "dist/Interspecies Cave"

if __name__ == "__main__":
    env = UnityPy.load(DATA)
    write_stage2_shots(env, OUT)
