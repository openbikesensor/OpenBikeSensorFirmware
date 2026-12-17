#!/usr/bin/env python3
"""Generate disposable credentials in the legacy OBS SPIFFS format."""

import argparse
from datetime import datetime, timedelta, timezone
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.x509.oid import NameOID


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="new directory for key.der and cert.der")
    args = parser.parse_args()

    start = datetime(2026, 12, 17, 17, 22, 4, tzinfo=timezone.utc)
    subject = x509.Name([
        x509.NameAttribute(NameOID.COMMON_NAME, "obs.local"),
        x509.NameAttribute(NameOID.ORGANIZATION_NAME, "openbikesensor.org"),
        x509.NameAttribute(NameOID.ORGANIZATIONAL_UNIT_NAME, "000000000000"),
        x509.NameAttribute(NameOID.LOCALITY_NAME, start.strftime("%Y%m%d%H%M%S")),
        x509.NameAttribute(NameOID.COUNTRY_NAME, "DE"),
    ])
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    certificate = (
        x509.CertificateBuilder()
        .subject_name(subject)
        .issuer_name(subject)
        .public_key(key.public_key())
        .serial_number(1)
        .not_valid_before(start)
        .not_valid_after(start + timedelta(days=824))
        .add_extension(x509.SubjectAlternativeName([x509.DNSName("obs.local")]), critical=False)
        .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
        .sign(key, hashes.SHA256())
    )

    try:
        args.output.mkdir(mode=0o700)
    except OSError as error:
        parser.error(str(error))
    (args.output / "key.der").write_bytes(key.private_bytes(
        serialization.Encoding.DER,
        serialization.PrivateFormat.TraditionalOpenSSL,
        serialization.NoEncryption(),
    ))
    (args.output / "cert.der").write_bytes(certificate.public_bytes(serialization.Encoding.DER))


if __name__ == "__main__":
    main()
