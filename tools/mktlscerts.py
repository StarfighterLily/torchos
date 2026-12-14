#!/usr/bin/env python3
"""mktlscerts.py: the certificates of the TLS tests (tests/tls/), made once and kept.

    python tools/mktlscerts.py          make them again (every key new)

A root (ca.pem), which the tests give Torch as its roots, and the
servers' certificates netpeer.py's TLS services show (docs/build.md,
"Network tests"), each with its key:

    host        ECDSA P-256 for host.torch.test, from an intermediate (its file has both)
    rsa         RSA 2048 for host.torch.test, from the root
    old         host.torch.test's, expired in 2021
    self        host.torch.test's, signed by itself

They're for tests only: their keys are here for anyone to see. Needs
Python's cryptography package (pip install cryptography).
"""
import datetime
import os

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, rsa
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tests", "tls")
NAME = "host.torch.test"


def day(y, m=1, d=1):
    return datetime.datetime(y, m, d, tzinfo=datetime.timezone.utc)


def name(cn):
    return x509.Name([x509.NameAttribute(NameOID.ORGANIZATION_NAME, "Torch's tests"),
                      x509.NameAttribute(NameOID.COMMON_NAME, cn)])


def cert(subject, key, issuer, ikey, start, end, ca):
    b = (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer)
         .public_key(key.public_key()).serial_number(x509.random_serial_number())
         .not_valid_before(start).not_valid_after(end)
         .add_extension(x509.BasicConstraints(ca=ca, path_length=None), critical=True)
         .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
         .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(ikey.public_key()), critical=False))
    if ca:
        b = b.add_extension(x509.KeyUsage(digital_signature=False, content_commitment=False, key_encipherment=False,
                                          data_encipherment=False, key_agreement=False, key_cert_sign=True,
                                          crl_sign=True, encipher_only=False, decipher_only=False), critical=True)
    else:
        b = (b.add_extension(x509.SubjectAlternativeName([x509.DNSName(NAME)]), critical=False)
             .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False))
    return b.sign(ikey, hashes.SHA256())


def pem(c):
    return c.public_bytes(serialization.Encoding.PEM)


def keypem(k):
    return k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                           serialization.NoEncryption())


def write(file, data):
    with open(os.path.join(OUT, file), "wb") as f:
        f.write(data)


def main():
    os.makedirs(OUT, exist_ok=True)
    root = ec.generate_private_key(ec.SECP256R1())
    rootname = name("Torch's test root")
    rootcert = cert(rootname, root, rootname, root, day(2026), day(2076), True)
    write("ca.pem", pem(rootcert))

    inter = ec.generate_private_key(ec.SECP256R1())
    intername = name("Torch's test intermediate")
    intercert = cert(intername, inter, rootname, root, day(2026), day(2066), True)

    host = ec.generate_private_key(ec.SECP256R1())
    write("host.pem", pem(cert(name(NAME), host, intername, inter, day(2026), day(2056), False)) + pem(intercert))
    write("host.key", keypem(host))

    r = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    write("rsa.pem", pem(cert(name(NAME), r, rootname, root, day(2026), day(2056), False)))
    write("rsa.key", keypem(r))

    old = ec.generate_private_key(ec.SECP256R1())
    write("old.pem", pem(cert(name(NAME), old, rootname, root, day(2020), day(2021), False)))
    write("old.key", keypem(old))

    s = ec.generate_private_key(ec.SECP256R1())
    write("self.pem", pem(cert(name(NAME), s, name(NAME), s, day(2026), day(2056), False)))
    write("self.key", keypem(s))


if __name__ == "__main__":
    main()
