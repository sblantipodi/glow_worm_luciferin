"""Sign OTA binaries in the formats consumed by the two Arduino cores."""

import gzip
import os
import struct
import tempfile
from pathlib import Path

from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa


KEY_ENV = "GLOW_WORM_OTA_SIGNING_KEY"
RELEASE_ENV = "GLOW_WORM_OTA_RELEASE"
PROJECT_KEY_FILENAME = "luciferin-release.pem"
DEVELOPMENT_KEY_FILENAME = "ota-development.pem"
RSA_KEY_BITS = 2048
ESP32_TRAILER_SIZE = 512


def load_key(pem, source):
    try:
        key = serialization.load_pem_private_key(pem, password=None)
    except (ValueError, TypeError):
        raise ValueError(f"{source} must contain a valid unencrypted RSA private PEM") from None
    if not isinstance(key, rsa.RSAPrivateKey) or key.key_size != RSA_KEY_BITS:
        raise ValueError(f"{source} must contain an RSA-{RSA_KEY_BITS} key")
    return key


def signing_key(workspace_dir, project_dir=None):
    release = os.environ.get(RELEASE_ENV) == "1"
    if not release and project_dir is not None:
        project_key = project_dir / PROJECT_KEY_FILENAME
        try:
            pem = project_key.read_bytes()
        except FileNotFoundError:
            pass
        else:
            key = load_key(pem, PROJECT_KEY_FILENAME)
            print(f"OTA: using {PROJECT_KEY_FILENAME} from the project root")
            return key

    pem = os.environ.get(KEY_ENV)
    if pem and pem.strip():
        return load_key(pem.encode("ascii"), KEY_ENV)
    if release:
        raise ValueError(f"Official OTA release requires {KEY_ENV}")

    # SCons can start separate processes for separate environments. Publish a
    # complete key atomically and reuse the winning key if builds overlap.
    key_path = workspace_dir / DEVELOPMENT_KEY_FILENAME
    if not key_path.exists():
        key = rsa.generate_private_key(public_exponent=65537, key_size=RSA_KEY_BITS)
        pem = key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                serialization.NoEncryption())
        with tempfile.NamedTemporaryFile(dir=workspace_dir, delete=False) as pending:
            pending.write(pem)
        pending_path = Path(pending.name)
        try:
            if os.name == "nt":
                # Windows rename is atomic and refuses to replace the winner.
                pending_path.rename(key_path)
            else:
                os.link(pending_path, key_path)
        except FileExistsError:
            pass
        finally:
            pending_path.unlink(missing_ok=True)
    print("OTA: using the project's local development key")
    return load_key(key_path.read_bytes(), DEVELOPMENT_KEY_FILENAME)


def public_key_der(key):
    return key.public_key().public_bytes(serialization.Encoding.DER,
                                         serialization.PublicFormat.SubjectPublicKeyInfo)


def esp8266_ota_payload(image):
    """Compress an application in the gzip format the ESP8266 bootloader reads."""
    return gzip.compress(image, mtime=0)


def signed_image(image, key, esp8266):
    sha256 = hashes.SHA256()
    if esp8266:
        # eboot decompresses the authenticated payload. The length field is
        # read by the ESP8266 Arduino Updater before handing control to eboot.
        payload = esp8266_ota_payload(image)
        signature = key.sign(payload, padding.PKCS1v15(), sha256)
        return payload + signature + struct.pack("<I", len(signature))
    signature = key.sign(image, padding.PSS(mgf=padding.MGF1(sha256),
                                            salt_length=padding.PSS.MAX_LENGTH), sha256)
    return image + signature.ljust(ESP32_TRAILER_SIZE, b"\x00")


if __name__ == "__main__":
    # Release workflow preflight runs this before creating a draft release.
    os.environ[RELEASE_ENV] = "1"
    try:
        signing_key(None)
    except ValueError as error:
        raise SystemExit(str(error)) from None
