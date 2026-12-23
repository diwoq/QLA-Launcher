"""Offline QLA signing key setup. Never print or persist the plaintext seed."""
import argparse
import base64
import getpass
import os
from pathlib import Path
import sys
import warnings

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.argon2 import Argon2id

HOME = Path.home()/".qla-signing"
MAGIC = b"QLA-Ed25519-v1\0"


def prompt(label):
    if not sys.stdin.isatty():
        raise ValueError("Use an interactive terminal")
    with warnings.catch_warnings():
        warnings.simplefilter("error", getpass.GetPassWarning)
        return getpass.getpass(label).encode("utf-8")


def cipher(password, salt):
    derived = Argon2id(salt=salt, length=32, iterations=3, lanes=4,
                       memory_cost=256*1024).derive(password)
    return AESGCM(derived)


def decrypt(data, password):
    if not data.startswith(MAGIC) or len(data) != len(MAGIC)+16+12+48:
        raise ValueError("Invalid encrypted key file")
    body = data[len(MAGIC):]
    try:
        seed = cipher(password,body[:16]).decrypt(body[16:28],body[28:],MAGIC)
    except InvalidTag:
        raise ValueError("Incorrect password or damaged key file") from None
    return Ed25519PrivateKey.from_private_bytes(seed)


def public_hex(key):
    return key.public_key().public_bytes_raw().hex()


def create(directory, password):
    if len(password.decode("utf-8")) < 16:
        raise ValueError("Use a unique passphrase of at least 16 characters")
    key = Ed25519PrivateKey.generate()
    salt, nonce = os.urandom(16), os.urandom(12)
    encrypted = MAGIC+salt+nonce+cipher(password,salt).encrypt(nonce,key.private_bytes_raw(),MAGIC)
    if public_hex(decrypt(encrypted,password)) != public_hex(key):
        raise ValueError("Key verification failed")
    directory.mkdir(mode=0o700, exist_ok=False)
    with (directory/"private.qla.enc").open("xb") as file:
        file.write(encrypted)
    with (directory/"public.hex").open("x", encoding="ascii") as file:
        file.write(public_hex(key))
    return key


def unlock(directory=HOME):
    data = (directory/"private.qla.enc").read_bytes()
    key = decrypt(data,prompt("Signing password: "))
    if public_hex(key) != (directory/"public.hex").read_text("ascii").strip():
        raise ValueError("Public key mismatch")
    return key


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["init","check","ci-sign"])
    args = parser.parse_args()
    try:
        if args.action == "ci-sign":
            sys.path.insert(0, str(Path(__file__).resolve().parent))
            from release import sign_prepared
            folder = Path(os.environ.get("QLA_RELEASE_DIR", "release"))
            password = os.environ.get("QLA_SIGNING_PASSWORD", "").rstrip("\r\n")
            encoded = "".join(os.environ.get("QLA_SIGNING_KEY", "").split())
            public = os.environ.get("QLA_PUBLIC_KEY", "").strip()
            version = os.environ.get("QLA_LAUNCHER_VERSION", "").strip()
            serial = int(os.environ.get("QLA_LAUNCHER_SERIAL", "0"))
            if not password or not encoded or not public or not version or serial < 1:
                raise ValueError("QLA_SIGNING_PASSWORD, QLA_SIGNING_KEY, QLA_PUBLIC_KEY, QLA_LAUNCHER_VERSION and QLA_LAUNCHER_SERIAL are required")
            try:
                encrypted = base64.b64decode(encoded, validate=True)
            except ValueError:
                raise ValueError("QLA_SIGNING_KEY is not valid base64") from None
            key = decrypt(encrypted, password.encode("utf-8"))
            sign_prepared(folder, version, serial, public, lambda: key)
            print("Signed", folder / "manifest.json")
            sys.exit(0)
        if args.action == "init":
            if HOME.exists():
                raise ValueError(f"{HOME} already exists. Refusing to replace keys.")
            secret = prompt("New signing password (16+ characters): ")
            if secret != prompt("Repeat password: "):
                raise ValueError("Passwords differ")
            create(HOME,secret)
            print("Encrypted key saved. Verify it by entering the password again.")
        key = unlock()
        key.public_key().verify(key.sign(MAGIC), MAGIC)
        print("Verified:",HOME)
        print("QLA_PUBLIC_KEY =",public_hex(key))
    except (ValueError,OSError) as exc:
        sys.exit(str(exc))
