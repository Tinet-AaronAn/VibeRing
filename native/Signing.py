"""Provision the local, non-exportable VibeRing Send signing identity once."""
import datetime as dt
import re
import subprocess
import sys
import tempfile
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

LABEL = "VibeRing Send Local Code Signing"
APP = Path(__file__).resolve().parent / ".build/VibeRing Send.app"


def identities():
    listing = subprocess.check_output(
        ["/usr/bin/security", "find-identity", "-p", "codesigning"], text=True)
    return set(re.findall(r'\b([0-9A-Fa-f]{40}) "' + re.escape(LABEL) + '"', listing))


def provision():
    if identities():
        return
    key = rsa.generate_private_key(public_exponent=65537, key_size=3072)
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, LABEL)])
    now = dt.datetime.now(dt.timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
            .serial_number(x509.random_serial_number()).public_key(key.public_key())
            .not_valid_before(now - dt.timedelta(minutes=5))
            .not_valid_after(now + dt.timedelta(days=3650))
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
            .add_extension(x509.KeyUsage(True, False, False, False, False, False, False,
                                         None, None), critical=True)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.CODE_SIGNING]), critical=True)
            .sign(key, hashes.SHA256()))
    # Unlinked, owner-only descriptor. No password in argv, no persistent
    # private-key file, and no changes to system or user trust settings.
    with tempfile.TemporaryFile() as source:
        source.write(cert.public_bytes(serialization.Encoding.PEM))
        source.write(key.private_bytes(serialization.Encoding.PEM,
                                       serialization.PrivateFormat.TraditionalOpenSSL,
                                       serialization.NoEncryption()))
        source.seek(0)
        subprocess.run(["/usr/bin/security", "import", f"/dev/fd/{source.fileno()}",
                        "-f", "pemseq", "-x", "-T", "/usr/bin/codesign"],
                       pass_fds=(source.fileno(),), check=True)


def sign():
    found = identities()
    if len(found) != 1:
        raise SystemExit("需要唯一的 VibeRing Send 签名身份；请先执行 make send-setup")
    fingerprint, = found
    requirement = f'identifier "local.vibering.send" and certificate leaf = H"{fingerprint}"'
    subprocess.run(["/usr/bin/codesign", "--force", "--sign", fingerprint,
                    "--timestamp=none", "-r", "=designated => " + requirement, APP], check=True)
    subprocess.run(["/usr/bin/codesign", "--verify", "--strict", "-R", "=" + requirement, APP],
                   check=True)


if __name__ == "__main__":
    if sys.argv[1:] == ["setup"]:
        provision()
        if len(identities()) != 1:
            raise SystemExit("本机签名身份不可用")
    elif sys.argv[1:] == ["sign"]:
        sign()
    else:
        raise SystemExit("usage: Signing.py setup|sign")
