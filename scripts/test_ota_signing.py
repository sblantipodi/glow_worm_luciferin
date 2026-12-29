"""Host checks for the native OTA wire formats and release key policy."""

import gzip
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa

from ota_signing import (KEY_ENV, PROJECT_KEY_FILENAME, RELEASE_ENV, esp8266_ota_payload,
                         public_key_der, signed_image, signing_key)


class OtaSigningTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
        cls.other_key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
        cls.image = b"\xe9" + bytes(range(256)) * 32

    def check_esp8266(self, wire):
        signature_size, = struct.unpack("<I", wire[-4:])
        if signature_size != 256 or len(wire) <= signature_size + 4:
            raise InvalidSignature
        payload = wire[:-signature_size - 4]
        signature = wire[-signature_size - 4:-4]
        self.key.public_key().verify(signature, payload, padding.PKCS1v15(), hashes.SHA256())
        return gzip.decompress(payload)

    def check_esp32(self, wire):
        payload, signature, zero_padding = wire[:-512], wire[-512:-256], wire[-256:]
        if not payload or any(zero_padding):
            raise InvalidSignature
        sha256 = hashes.SHA256()
        self.key.public_key().verify(signature, payload, padding.PSS(mgf=padding.MGF1(sha256),
                                                                    salt_length=padding.PSS.MAX_LENGTH), sha256)
        return payload

    def test_native_formats_accept_the_matching_signature(self):
        for esp8266, verify in ((True, self.check_esp8266), (False, self.check_esp32)):
            with self.subTest(esp8266=esp8266):
                self.assertEqual(self.image, verify(signed_image(self.image, self.key, esp8266)))

    def test_legacy_esp8266_payload_ends_with_the_gzip_size(self):
        payload = esp8266_ota_payload(self.image)
        self.assertEqual(self.image, gzip.decompress(payload))
        self.assertEqual(len(self.image), struct.unpack("<I", payload[-4:])[0])
        signed = signed_image(self.image, self.key, True)
        trailer_size = self.key.key_size // 8 + struct.calcsize("<I")
        self.assertEqual(payload, signed[:-trailer_size])

    def test_unsigned_modified_and_wrong_key_images_are_rejected(self):
        for esp8266, verify in ((True, self.check_esp8266), (False, self.check_esp32)):
            signed = signed_image(self.image, self.key, esp8266)
            modified = signed[:16] + bytes([signed[16] ^ 1]) + signed[17:]
            bad_trailer = signed[:-1] + bytes([signed[-1] ^ 1])
            unsigned = gzip.compress(self.image) if esp8266 else self.image
            wrong_key = signed_image(self.image, self.other_key, esp8266)
            for name, image in (("unsigned", unsigned), ("modified", modified),
                                ("bad trailer", bad_trailer), ("wrong key", wrong_key)):
                with self.subTest(esp8266=esp8266, scenario=name), self.assertRaises(InvalidSignature):
                    verify(image)

    def test_local_key_is_generated_once(self):
        with tempfile.TemporaryDirectory() as directory, patch.dict(os.environ, {KEY_ENV: "", RELEASE_ENV: "0"}):
            project = Path(directory)
            workspace = project / ".pio"
            workspace.mkdir()
            first = public_key_der(signing_key(workspace, project))
            self.assertEqual(first, public_key_der(signing_key(workspace, project)))

    def test_local_build_prefers_project_pem(self):
        project_pem = self.key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                             serialization.NoEncryption())
        env_pem = self.other_key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                               serialization.NoEncryption()).decode("ascii")
        with tempfile.TemporaryDirectory() as directory, patch.dict(os.environ, {KEY_ENV: env_pem, RELEASE_ENV: "0"}):
            project = Path(directory)
            (project / PROJECT_KEY_FILENAME).write_bytes(project_pem)
            self.assertEqual(public_key_der(self.key), public_key_der(signing_key(project / ".pio", project)))

    def test_invalid_project_pem_fails_local_build(self):
        with tempfile.TemporaryDirectory() as directory, patch.dict(os.environ, {KEY_ENV: "", RELEASE_ENV: "0"}):
            project = Path(directory)
            (project / PROJECT_KEY_FILENAME).write_bytes(b"")
            with self.assertRaisesRegex(ValueError, PROJECT_KEY_FILENAME):
                signing_key(project / ".pio", project)

    def test_release_requires_a_key_even_if_a_local_key_exists(self):
        with tempfile.TemporaryDirectory() as directory, patch.dict(os.environ, {KEY_ENV: "", RELEASE_ENV: "1"}):
            project = Path(directory)
            pem = self.key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                         serialization.NoEncryption())
            (project / PROJECT_KEY_FILENAME).write_bytes(pem)
            with self.assertRaisesRegex(ValueError, KEY_ENV):
                signing_key(project / ".pio", project)

    def test_release_uses_supplied_key_without_writing_it(self):
        pem = self.key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                     serialization.NoEncryption()).decode("ascii")
        with tempfile.TemporaryDirectory() as directory, patch.dict(os.environ, {KEY_ENV: pem, RELEASE_ENV: "1"}):
            project = Path(directory)
            (project / PROJECT_KEY_FILENAME).write_bytes(b"")
            workspace = project / ".pio"
            self.assertEqual(public_key_der(self.key), public_key_der(signing_key(workspace, project)))
            self.assertFalse(workspace.exists())
