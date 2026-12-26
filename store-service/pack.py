"""Write a two-member ExeFS PFS0 in fixed order on every filesystem."""
from pathlib import Path
from struct import pack

npdm = Path("main.npdm").read_bytes()
main = Path("main").read_bytes()
if not npdm.startswith(b"META") or not main.startswith(b"NSO0"):
    raise SystemExit("Expected an NPDM descriptor and NSO executable")

names = b"main.npdm\0main\0".ljust(32, b"\0")
with Path("exefs.nsp").open("xb") as out:
    out.write(pack("<4sIII", b"PFS0", 2, len(names), 0))
    out.write(pack("<QQII", 0, len(npdm), 0, 0))
    out.write(pack("<QQII", len(npdm), len(main), len(b"main.npdm\0"), 0))
    out.write(names)
    out.write(npdm)
    out.write(main)
