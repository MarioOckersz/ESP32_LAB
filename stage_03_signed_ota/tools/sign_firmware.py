#!/usr/bin/env python3
"""
File Summary: Signs a compiled ESP32-S3 .bin image with an ECDSA P-256
private key over SHA-256 and appends an 80-byte verification footer for
Stage 3 signed OTA uploads.
"""

import argparse
import hashlib
import struct
import sys
from pathlib import Path
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

MAGIC = b"GCSSIG01"


def main() -> int:
    parser = argparse.ArgumentParser(description="Sign ESP32-S3 OTA firmware binary.")
    parser.add_argument("--input", required=True, type=Path, help="Compiled .bin input path")
    parser.add_argument("--output", required=True, type=Path, help="Signed .bin output path")
    parser.add_argument("--key", required=True, type=Path, help="ECDSA P-256 private PEM key")
    args = parser.parse_args()

    payload = args.input.read_bytes()
    if not payload:
        print("Error: input binary is empty.", file=sys.stderr)
        return 1

    key = serialization.load_pem_private_key(args.key.read_bytes(), password=None)
    if not isinstance(key, ec.EllipticCurvePrivateKey):
        print("Error: private key must use ECDSA.", file=sys.stderr)
        return 1

    der_sig = key.sign(payload, ec.ECDSA(hashes.SHA256()))
    r, s = decode_dss_signature(der_sig)
    raw_sig = r.to_bytes(32, "big") + s.to_bytes(32, "big")

    footer = MAGIC + raw_sig + struct.pack("<Q", len(payload))
    args.output.write_bytes(payload + footer)

    print(f"Signed {args.input.name} ({len(payload)} bytes) -> {args.output}")
    print(f"SHA-256: {hashlib.sha256(payload).hexdigest()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())