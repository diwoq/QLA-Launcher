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
