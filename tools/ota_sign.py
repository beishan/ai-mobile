"""Generate a local P-256 signing key or sign a built reader application."""
import argparse
import os
from pathlib import Path
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, utils

root = Path(__file__).resolve().parents[1]
private = root / '.reader-keys' / 'ota.pem'
header = root / 'src/platform/ota_public_key.h'


def public_bytes(key):
    raw = key.public_key().public_bytes(serialization.Encoding.X962,
                                        serialization.PublicFormat.UncompressedPoint)
    return '#define READER_PUBLIC_KEY {' + ','.join(str(n) for n in raw) + '}\n'


def initialize():
    if header.exists():
        raise SystemExit('A public key is already installed. Keep the matching private key.')
    private.parent.mkdir(exist_ok=True, mode=0o700)
    if not private.exists():
        key = ec.generate_private_key(ec.SECP256R1())
        with os.fdopen(os.open(private, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as dest:
            dest.write(key.private_bytes(serialization.Encoding.PEM,
                                         serialization.PrivateFormat.PKCS8,
                                         serialization.NoEncryption()))
    key = serialization.load_pem_private_key(private.read_bytes(), password=None)
    header.write_text(public_bytes(key))
    print('Public key installed. Back up .reader-keys/ota.pem outside the checkout.')


def sign(path):
    key = serialization.load_pem_private_key(private.read_bytes(), password=None)
    if public_bytes(key) != header.read_text():
        raise SystemExit('Public key mismatch')
    image = path.read_bytes()
    if image[80:112].split(b'\0')[0] != b'ai_mobile_reader' or len(image) > 5 * 1024**2:
        raise SystemExit('Expected a reader application image')
    sig = key.sign(image, ec.ECDSA(hashes.SHA256()))
    key.public_key().verify(sig, image, ec.ECDSA(hashes.SHA256()))
    r, s = utils.decode_dss_signature(sig)
    output = path.with_suffix('.signed.bin')
    output.write_bytes(image + r.to_bytes(32, 'big') + s.to_bytes(32, 'big'))
    print(output)


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    args = cli.add_mutually_exclusive_group(required=True)
    args.add_argument('--init', action='store_true')
    args.add_argument('--sign', type=Path)
    options = cli.parse_args()
    initialize() if options.init else sign(options.sign)
