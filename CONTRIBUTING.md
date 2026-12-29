## Contribution to Luciferin

First, thank you for taking the time to contribute to this project.

You can submit changes via GitHub Pull Requests.

Please:

1. Unit test every change in behavior
2. Consider using the Continuous Integration (GitHub Actions is the preferred one)

## Build and upload with your own OTA signing key

Run `git submodule update --init --recursive` from the repository root. Create `secrets.ini` from `secrets.ini.template` if you do not already have it, and install the build dependencies in the Python environment that runs PlatformIO.

```sh
python -m pip install platformio cryptography intelhex
```

### Prepare a PEM signing key

OTA requires a firmware image signed with the private key that matches the public key trusted by the device. For local builds, place your unencrypted **RSA-2048 private key in PEM format** in **`luciferin-release.pem`** at the repository root, next to `platformio.ini`. Git ignores that path.

If you are starting with a new key, run this command from the repository root with OpenSSL installed. Keep any existing PEM you already use for your devices.

```sh
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out luciferin-release.pem
```

PlatformIO reads the PEM locally, embeds the public key in the firmware, and signs the OTA image automatically. Choose the **Full** environment for your board. The example uses the standard ESP32. For ESP8266, use `glowwormluciferinfull_esp8266`.

```sh
pio run -e glowwormluciferinfull_esp32
```

Without the root PEM, a local build uses the PEM contents supplied in `GLOW_WORM_OTA_SIGNING_KEY` if set. Otherwise, the first build generates `.pio/ota-development.pem`. You can copy that generated key to `luciferin-release.pem` to keep using it after deleting `.pio`. Keep a private backup. Official builds with `GLOW_WORM_OTA_RELEASE=1` take the key from the GitHub secret supplied through `GLOW_WORM_OTA_SIGNING_KEY`.

### Install your key on the device once

The official firmware trusts the project's release public key. The corresponding private key is kept by the release maintainers. A build signed with your own key is accepted only after the device trusts its public key.

**Force the first upload via USB** when moving from official firmware to a build signed with your own key, or when changing an existing development key. The USB flash installs the firmware that trusts your public key.

`glowwormluciferinfull_esp32_dev_usb` is a local environment you create before running the upload command. Append the following block to `secrets.ini` in the project root, after the existing `[secrets]` section. PlatformIO reads this Git-ignored file through `extra_configs`. The new environment inherits the standard ESP32 Full settings, selects the USB uploader, and clears the inherited OTA upload flags.

```ini
[env:glowwormluciferinfull_esp32_dev_usb]
extends = env:glowwormluciferinfull_esp32
upload_protocol = esptool
upload_flags =
```

After saving `secrets.ini`, run the command for your system with your board's USB serial port.

```text
# Windows example
pio run -e glowwormluciferinfull_esp32_dev_usb -t upload --upload-port COM5

# Linux example
pio run -e glowwormluciferinfull_esp32_dev_usb -t upload --upload-port /dev/ttyUSB0
```

For ESP8266 or another ESP32 variant, change the name of the local environment and its `extends` value to match your board.

### Migrate a legacy ESP8266 over OTA

If an ESP8266 Full controller still runs firmware from before OTA signature verification and supports ArduinoOTA, you can migrate it with a local build. PlatformIO sends the gzip format expected by the legacy bootloader.

```sh
pio run -e glowwormluciferinfull_esp8266 -t upload-legacy --upload-port 192.168.1.11
```

Use this target only for the first update from legacy firmware. After the controller reboots with signature verification enabled, use the standard `upload` target with the same signing key.

**Keep the ESP8266 powered after PlatformIO reports success.** Both OTA targets finish the transfer before the bootloader finishes installing the firmware. Wait for the controller to come back online before resetting it or starting another upload. This can take a minute or more.

### Upload subsequent builds over OTA

For a Full environment configured with `upload_protocol = espota`, use the device's IP address and the same development key. PlatformIO builds, signs and selects the OTA image for you.

```sh
pio run -e glowwormluciferinfull_esp32 -t upload --upload-port 192.168.1.204
```

You can also build with `pio run -e <full-environment>` and open `http://<device-ip>/setldr`. In the first row, above **Relay GPIO**, select the signed file from `.pio/build/<full-environment>/` and click **Update firmware**. Choose `firmware-ota.bin` on ESP32 or `firmware-ota.bin.gz` on ESP8266. Use the same key for later updates. Flash over USB to switch the device back to the official key or to a different development key.

See [Signed OTA builds](OTA_SIGNING.md) for the release signing workflow and supported image formats.

## Feature suggestions

If you want to suggest a new feature for Luciferin, please open a [Feature Requests](https://github.com/sblantipodi/glow_worm_luciferin/issues).
