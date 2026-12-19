#!/usr/bin/env python3
"""Build disposable OBS retirement snapshots offline. Never access a device."""

import argparse
import hashlib
import json
import subprocess
import sys
from datetime import datetime, timedelta, timezone
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID


def ec_pair(slot):
    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "obs.local")])
    start = datetime(2026, 1, 1, tzinfo=timezone.utc)
    cert = (x509.CertificateBuilder()
            .subject_name(name).issuer_name(name)
            .public_key(key.public_key())
            .serial_number(x509.random_serial_number())
            .not_valid_before(start).not_valid_after(start + timedelta(days=824))
            .sign(key, hashes.SHA256()))
    return {
        f"tls{slot}-key.der": key.private_bytes(
            serialization.Encoding.DER, serialization.PrivateFormat.TraditionalOpenSSL,
            serialization.NoEncryption()),
        f"tls{slot}-cert.der": cert.public_bytes(serialization.Encoding.DER),
    }


def snapshots(rsa):
    # Follow the deletion order in retireHttpsIdentity. Keep the same bytes
    # either side of each NVS commit to isolate the effect of the marker.
    slot0, slot1 = ec_pair(0), ec_pair(1)
    settings = {"cfg.obs": b'{"test":true}'}
    files = {**settings, **rsa, **slot0, **slot1}
    yield "active", 2, files.copy()
    yield "retired", 0, files.copy()
    for path in [*rsa, *slot0, *slot1]:
        del files[path]
        yield "removed-" + path[:-4], 0, files.copy()
    yield "formatted", 0, {}
    yield "downgrade", 0, rsa
    replacement = ec_pair(0)
    key = replacement["tls0-key.der"]
    yield "short-key", 0, {**settings, "tls0-key.der": key[:10]}
    yield "key-only", 0, {**settings, "tls0-key.der": key}
    yield "staged", 0, {**settings, **replacement}
    yield "recovered", 1, {**settings, **replacement}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="new private directory outside the repository")
    parser.add_argument("--mkspiffs", required=True, type=Path)
    parser.add_argument("--nvs-generator", required=True, type=Path)
    args = parser.parse_args()
    root = args.output
    root.mkdir(mode=0o700)
    legacy = root / "legacy"
    subprocess.run([sys.executable, Path(__file__).with_name("generate_legacy_https_fixture.py"),
                    legacy], check=True)
    rsa = {path: (legacy / path).read_bytes() for path in ("key.der", "cert.der")}
    for generation in range(3):
        csv = root / f"nvs-{generation}.csv"
        csv.write_text("key,type,encoding,value\nobs_tls,namespace,,\n"
                       f"generation,data,u32,{generation}\n")
        nvs = csv.with_suffix(".bin")
        subprocess.run([sys.executable, args.nvs_generator, "generate", csv, nvs, "0x5000"],
                       check=True)
        if nvs.stat().st_size != 0x5000:
            raise ValueError(f"Unexpected NVS image size: {nvs}")

    cases = []
    previous_files = None
    for name, generation, files in snapshots(rsa):
        source = root / name
        source.mkdir()
        for path, data in files.items():
            (source / path).write_bytes(data)
        image = root / f"{name}.bin"
        if files == previous_files:
            image.write_bytes((root / cases[-1]["spiffs"]).read_bytes())
        else:
            subprocess.run([args.mkspiffs, "-c", source, "-b", "4096", "-p", "256",
                            "-s", "196608", image], check=True)
        if image.stat().st_size != 0x30000:
            raise ValueError(f"Unexpected SPIFFS image size: {image}")
        previous_files = files
        expected = "identity retired, explicit recovery required"
        if generation:
            cert = files[f"tls{generation - 1}-cert.der"]
            expected = "P-256 certificate SHA-256 " + hashlib.sha256(cert).hexdigest()
        cases.append({"spiffs": image.name, "nvs": f"nvs-{generation}.bin",
                      "expected": "obs_tls: " + expected})
    (root / "cases.json").write_text(json.dumps(cases, indent=2) + "\n")


if __name__ == "__main__":
    main()
