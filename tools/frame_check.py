#!/usr/bin/env python3
"""Tiny reference generator for the currently reconstructed GAgent frames."""

def hx(b):
    return " ".join(f"{x:02X}" for x in b)

bind = bytes.fromhex("00 00 00 03 03 00 00 06")
off  = bytes.fromhex("00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 00")
on   = bytes.fromhex("00 00 00 03 0E 00 00 93 00 00 00 00 11 00 00 00 00 01 01")
print("bind", len(bind), hx(bind))
print("off ", len(off),  hx(off))
print("on  ", len(on),   hx(on))
