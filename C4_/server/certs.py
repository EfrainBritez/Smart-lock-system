"""Certificates for the Smart Lock server.

Design
------
* A long-lived private CA (`certs/ca.pem` + `ca.key`) is created once by
  `make_cert.py`. Only the public CA certificate goes to the Wio (pinned in
  `wio_smartlock/server_ca.h`), so the Wio only trusts this server.
* At every server start a leaf certificate signed by that CA is issued with
  the PC's *current* IP addresses as subject alternative names. The hotspot
  gives the PC a new IP on every session, and because the Wio trusts the CA
  (not a fixed leaf) nothing has to be re-flashed.
* The IP is written both as an IP SAN and as a DNS SAN with the same text,
  because some embedded TLS stacks only compare DNS entries when the "host
  name" is an IP string.
* Validity starts in 1970 and ends in 2099: the Wio has no real-time clock,
  and a clock stuck at 1970 would reject a certificate that starts "today".
"""
import datetime as dt
import ipaddress
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.x509.oid import NameOID

_NOT_BEFORE = dt.datetime(1970, 1, 2, tzinfo=dt.timezone.utc)
_NOT_AFTER = dt.datetime(2099, 12, 31, tzinfo=dt.timezone.utc)


def _new_key():
    return rsa.generate_private_key(public_exponent=65537, key_size=2048)


def _write_key(path: Path, key):
    path.write_bytes(
        key.private_bytes(
            serialization.Encoding.PEM,
            serialization.PrivateFormat.TraditionalOpenSSL,
            serialization.NoEncryption(),
        )
    )


def _load_key(path: Path):
    return serialization.load_pem_private_key(path.read_bytes(), password=None)


def ensure_ca(cert_dir: Path):
    """Create the CA once. Returns True if it was created now."""
    cert_dir.mkdir(parents=True, exist_ok=True)
    ca_pem, ca_key = cert_dir / "ca.pem", cert_dir / "ca.key"
    if ca_pem.exists() and ca_key.exists():
        return False
    key = _new_key()
    name = x509.Name(
        [
            x509.NameAttribute(NameOID.ORGANIZATION_NAME, "Smart Lock"),
            x509.NameAttribute(NameOID.COMMON_NAME, "Smart Lock local CA"),
        ]
    )
    cert = (
        x509.CertificateBuilder()
        .subject_name(name)
        .issuer_name(name)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(_NOT_BEFORE)
        .not_valid_after(_NOT_AFTER)
        .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
        .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
        .add_extension(
            x509.KeyUsage(
                digital_signature=True, key_cert_sign=True, crl_sign=True,
                content_commitment=False, key_encipherment=False,
                data_encipherment=False, key_agreement=False,
                encipher_only=False, decipher_only=False,
            ),
            critical=True,
        )
        .sign(key, hashes.SHA256())
    )
    _write_key(ca_key, key)
    ca_pem.write_bytes(cert.public_bytes(serialization.Encoding.PEM))
    return True


def _leaf_sans(cert_path: Path):
    """IP strings listed in an existing leaf certificate (empty if unreadable)."""
    try:
        cert = x509.load_pem_x509_certificate(cert_path.read_bytes())
        san = cert.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
        return {str(i) for i in san.get_values_for_type(x509.IPAddress)}
    except Exception:
        return set()


def issue_leaf(cert_dir: Path, ips):
    """(Re)issue the server certificate for the given IPv4 addresses.

    Returns (cert_path, key_path). The leaf is only rewritten when the set of
    addresses changed, so a restart on the same network is instant.
    """
    ca_key = _load_key(cert_dir / "ca.key")
    ca_cert = x509.load_pem_x509_certificate((cert_dir / "ca.pem").read_bytes())
    leaf_pem, leaf_key_path = cert_dir / "server.pem", cert_dir / "server.key"
    ips = sorted(set(ips) | {"127.0.0.1"})
    if leaf_pem.exists() and leaf_key_path.exists() and _leaf_sans(leaf_pem) == set(ips):
        return leaf_pem, leaf_key_path

    key = _load_key(leaf_key_path) if leaf_key_path.exists() else _new_key()
    if not leaf_key_path.exists():
        _write_key(leaf_key_path, key)

    sans = [x509.DNSName("localhost"), x509.DNSName("smartlock.local")]
    for ip in ips:
        sans.append(x509.IPAddress(ipaddress.ip_address(ip)))
        sans.append(x509.DNSName(ip))  # same text as DNS entry, see module docstring
    cert = (
        x509.CertificateBuilder()
        .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "Smart Lock server")]))
        .issuer_name(ca_cert.subject)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(_NOT_BEFORE)
        .not_valid_after(_NOT_AFTER)
        .add_extension(x509.SubjectAlternativeName(sans), critical=False)
        .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
        .add_extension(
            x509.AuthorityKeyIdentifier.from_issuer_public_key(ca_key.public_key()), critical=False
        )
        .add_extension(x509.ExtendedKeyUsage([x509.oid.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
        .sign(ca_key, hashes.SHA256())
    )
    leaf_pem.write_bytes(
        cert.public_bytes(serialization.Encoding.PEM)
        + ca_cert.public_bytes(serialization.Encoding.PEM)  # chain: leaf then CA
    )
    return leaf_pem, leaf_key_path


def ca_as_c_header(ca_pem: Path, out: Path):
    """Write the CA certificate as a C string for the Wio sketch."""
    lines = ca_pem.read_text().strip().splitlines()
    body = "\n".join('    "%s\\n"' % ln for ln in lines)
    out.write_text(
        "// Generated by server/make_cert.py - public CA certificate, safe to commit.\n"
        "// The Wio only trusts servers whose certificate is signed by this CA.\n"
        "#pragma once\n\n"
        "static const char SERVER_CA_PEM[] =\n%s;\n" % body
    )
