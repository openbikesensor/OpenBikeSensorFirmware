#!/usr/bin/env python3
"""Verify the native OBS HTTPS probe with a disposable legacy RSA fixture."""

import argparse
from datetime import datetime, timezone
import hashlib
import http.client
from ipaddress import IPv4Address
import json
from pathlib import Path
import ssl
import statistics
import time

from cryptography import x509
from cryptography.hazmat.primitives.asymmetric import ec, rsa


def request(host, auth, method, path, *, leaf=None, body=None, expected_status=200):
    if leaf is None:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE
    else:
        context = ssl.create_default_context(cadata=ssl.DER_cert_to_PEM_cert(leaf))
        context.check_hostname = False
    context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_2
    context.set_ciphers(f"ECDHE-{auth}-AES128-GCM-SHA256")
    connection = http.client.HTTPSConnection(host, timeout=5, context=context)
    try:
        start = time.monotonic()
        connection.connect()
        elapsed_ms = (time.monotonic() - start) * 1000
        actual_leaf = connection.sock.getpeercert(binary_form=True)
        if leaf is not None and actual_leaf != leaf:
            raise ValueError(f"{auth} server presented a different certificate")
        protocol = connection.sock.version()
        cipher = connection.sock.cipher()[0]
        connection.request(method, path, body=body)
        response = connection.getresponse()
        payload = response.read()
        if response.status != expected_status:
            raise ValueError(f"{method} {path}: HTTP {response.status}")
        return elapsed_ms, actual_leaf, protocol, cipher, payload
    finally:
        connection.close()


def verify_identity(host, auth, leaf, kind):
    cert = x509.load_der_x509_certificate(leaf)
    cert.verify_directly_issued_by(cert)
    now = datetime.now(timezone.utc)
    if not cert.not_valid_before_utc <= now <= cert.not_valid_after_utc:
        raise ValueError(f"{kind} certificate is outside its validity window")
    public_key = cert.public_key()
    if auth == "ECDSA":
        correct_key = (
            isinstance(public_key, ec.EllipticCurvePublicKey)
            and public_key.curve.name == "secp256r1"
        )
    else:
        correct_key = isinstance(public_key, rsa.RSAPublicKey) and public_key.key_size == 2048
    if not correct_key or cert.signature_hash_algorithm.name != "sha256":
        raise ValueError(f"Unexpected {kind} key or certificate signature algorithm")

    if auth == "ECDSA":
        extensions = cert.extensions
        if cert.serial_number <= 0 or extensions.get_extension_for_class(x509.BasicConstraints).value.ca:
            raise ValueError("Invalid P-256 serial or CA flag")
        usage = extensions.get_extension_for_class(x509.KeyUsage).value
        if not usage.digital_signature or usage.key_cert_sign:
            raise ValueError("Unexpected P-256 key usage")
        if list(extensions.get_extension_for_class(x509.ExtendedKeyUsage).value) != [
            x509.oid.ExtendedKeyUsageOID.SERVER_AUTH
        ]:
            raise ValueError("Unexpected P-256 extended key usage")
        san = extensions.get_extension_for_class(x509.SubjectAlternativeName).value
        if list(san) != [x509.DNSName("obs.local"), x509.IPAddress(IPv4Address("192.168.4.1"))]:
            raise ValueError("Unexpected P-256 subject alternative names")

    samples = []
    for _ in range(5):
        elapsed, _, protocol, cipher, status = request(host, auth, "GET", "/", leaf=leaf)
        if status != kind.encode():
            raise ValueError(f"Unexpected response from the {kind} listener")
        samples.append(round(elapsed, 2))

    _, _, _, _, downloaded = request(host, auth, "GET", "/cert", leaf=leaf)
    if downloaded != leaf:
        raise ValueError(f"{kind} /cert differs from the TLS peer certificate")
    return {
        "leaf_sha256": hashlib.sha256(leaf).hexdigest(),
        "protocol": protocol,
        "cipher": cipher,
        "tcp_tls_samples_ms": samples,
        "tcp_tls_median_ms": statistics.median(samples),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", type=Path, help="directory with the disposable key.der and cert.der")
    parser.add_argument("--host", default="192.168.4.1")
    args = parser.parse_args()
    rsa_cert = (args.fixture / "cert.der").read_bytes()
    rsa_key = (args.fixture / "key.der").read_bytes()

    _, ec_leaf, _, _, _ = request(args.host, "ECDSA", "GET", "/cert")
    ec_report = verify_identity(args.host, "ECDSA", ec_leaf, "P-256")

    payload = len(rsa_cert).to_bytes(2, "big") + rsa_cert + rsa_key
    for invalid in (payload[:-1], payload + b"\0",
                    len(ec_leaf).to_bytes(2, "big") + ec_leaf + rsa_key):
        request(args.host, "ECDSA", "POST", "/legacy", leaf=ec_leaf,
                body=invalid, expected_status=400)
    request(args.host, "ECDSA", "POST", "/legacy", leaf=ec_leaf, body=payload)
    deadline = time.monotonic() + 10
    while True:
        try:
            rsa_report = verify_identity(args.host, "RSA", rsa_cert, "RSA")
            break
        except (ConnectionError, ssl.SSLError):
            if time.monotonic() >= deadline:
                raise
            time.sleep(0.25)

    print(json.dumps({"P-256": ec_report, "RSA": rsa_report}, indent=2))


if __name__ == "__main__":
    main()
