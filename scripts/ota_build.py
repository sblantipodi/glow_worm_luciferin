"""Configure mandatory OTA verification and build a signed companion binary."""

import sys
from pathlib import Path

Import("env")

sys.path.insert(0, str(Path(env.subst("$PROJECT_DIR")) / "scripts"))
from ota_signing import esp8266_ota_payload, public_key_der, signed_image, signing_key


def write_if_changed(path, content):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_bytes() != content:
        path.write_bytes(content)


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise RuntimeError(f"Recheck the signed OTA adaptation for this Arduino core: {old}")
    return source.replace(old, new)


def adapt_esp32(source):
    signature_hash = source.index("  // Add data to signature hash if signature verification is enabled")
    start = source.rindex("#ifdef UPDATE_SIGN", 0, signature_hash)
    end = source.index("#endif /* UPDATE_SIGN */", signature_hash) + len("#endif /* UPDATE_SIGN */")
    source = source[:start] + source[end:]
    source = replace_once(source, "bool UpdateClass::_writeBuffer() {", """/**
 * Writes a staged chunk while withholding the application header until verification.
 * @return true on success, or false if the flash operation or header check fails
 */
bool UpdateClass::_writeBuffer() {""")
    source = replace_once(source, "  (void)label;", """  (void)label;

  // Filesystem OTA writes directly to the live partition. Luciferin accepts
  // application images only, with an installed verifier and room for the header.
  if (!_sign || command != U_FLASH || size <= _signatureSize + ENCRYPTED_BLOCK_SIZE) {
    _error = UPDATE_ERROR_BAD_ARGUMENT;
    return false;
  }""")
    source = replace_once(source, "  if (evenIfRemaining) {\n    if (_bufferLen > 0) {\n      _writeBuffer();\n    }\n    _size = progress();", """  if (evenIfRemaining) {
    if (progress() + _bufferLen <= _signatureSize + ENCRYPTED_BLOCK_SIZE) {
      _abort(UPDATE_ERROR_SIGN);
      return false;
    }
    if (_bufferLen > 0) {
      if (!_writeBuffer()) {
        _abort(UPDATE_ERROR_WRITE);
        return false;
      }
    }
    _size = progress();""")
    source = replace_once(source, "    _hash->calculate();", """    // Multipart upload size is known only at EOF. Hash the exact staged
    // payload, including the header which Update withholds until activation.
    if (!_skipBuffer || _size <= _signatureSize + ENCRYPTED_BLOCK_SIZE) {
      _abort(UPDATE_ERROR_SIGN);
      return false;
    }
    const size_t payloadSize = _size - _signatureSize;
    _hash->add(_skipBuffer, ENCRYPTED_BLOCK_SIZE);
    uint32_t readBuffer[128];
    for (size_t offset = ENCRYPTED_BLOCK_SIZE; offset < payloadSize;) {
      const size_t count = std::min(sizeof(readBuffer), payloadSize - offset);
      if (!ESP.partitionRead(_partition, offset, readBuffer, count)) {
        _abort(UPDATE_ERROR_READ);
        return false;
      }
      _hash->add(reinterpret_cast<uint8_t *>(readBuffer), count);
      offset += count;
      yield();
    }
    _hash->calculate();""")
    return source


def adapt_esp8266(source):
    source = replace_once(source, "bool UpdaterClass::end(bool evenIfRemaining){", """/**
 * Reads the exact bytes of a staged image or signature trailer. The ESP8266
 * flash API reads whole aligned words, but gzip and its trailer can start or
 * end between word boundaries.
 * @param address flash address of the first requested byte
 * @param destination buffer with room for all requested bytes
 * @param size number of bytes to copy
 * @return true on success, or false if a flash read fails
 */
static bool readOtaFlash(uint32_t address, void *destination, size_t size) {
  constexpr size_t wordSize = sizeof(uint32_t);
  uint32_t words[32];
  auto *output = static_cast<uint8_t *>(destination);
  while (size > 0) {
    const size_t offset = address % wordSize;
    const size_t count = std::min(size, sizeof(words) - offset);
    const size_t alignedSize = (offset + count + wordSize - 1) & ~(wordSize - 1);
    if (!ESP.flashRead(address - offset, words, alignedSize)) {
      return false;
    }
    memcpy(output, reinterpret_cast<const uint8_t *>(words) + offset, count);
    address += count;
    output += count;
    size -= count;
  }
  return true;
}

bool UpdaterClass::end(bool evenIfRemaining){""")
    source = replace_once(source, "  if(size == 0) {", """  // Require a signed application and check the size before rounding it.
  // Non-atomic filesystem OTA would overwrite the live filesystem.
  if (!_hash || !_verify || command != U_FLASH || size <= _verify->length() + sizeof(uint32_t)
      || size > ESP.getFreeSketchSpace()) {""")
    source = replace_once(source, "    if(_bufferLen > 0) {\n      _writeBuffer();", """    if (_bufferLen > 0 && !_writeBuffer()) {
      _reset();
      return false;""")
    source = replace_once(source, "    const uint32_t sigLenAddr =", """    if (!expectedSigLen || _size <= expectedSigLen + SigSize) {
      _setError(UPDATE_ERROR_SIGN);
      _reset();
      return false;
    }
    const uint32_t sigLenAddr =""")
    for original_args, aligned_args in (
        ("sigLenAddr, &sigLen, SigSize", "sigLenAddr, &sigLen, SigSize"),
        ("_startAddress + offset, reinterpret_cast<uint32_t *>(&buff[0]), len", "_startAddress + offset, buff, len"),
        ("sigAddr, sig.get(), sigLen", "sigAddr, sig.get(), sigLen"),
    ):
        source = replace_once(source, f"      ESP.flashRead({original_args});", f"""      if (!readOtaFlash({aligned_args})) {{
        _setError(UPDATE_ERROR_READ);
        _reset();
        return false;
      }}""")
    return source


def use_adapted_updater(build_env, node):
    if Path(node.srcnode().get_abspath()).resolve() != updater_source:
        return node
    return build_env.File(str(adapted_updater))


def sign_firmware(target, source, env):
    raw = Path(source[0].get_abspath()).read_bytes()
    if public_key_der(key) not in raw:
        raise ValueError("Build the firmware with the current OTA key before signing it")
    image = signed_image(raw, key, esp8266)
    if not esp8266 and len(image) > int(env.BoardConfig().get("upload.maximum_size")):
        raise ValueError("Signed OTA image exceeds the application partition")
    Path(target[0].get_abspath()).write_bytes(image)
    print(f"OTA: {len(raw)} bytes USB, {len(image)} bytes signed OTA")


def compress_legacy_firmware(target, source, env):
    """Prepare a gzip without a signature trailer for an ESP8266 still on legacy firmware."""
    raw = Path(source[0].get_abspath()).read_bytes()
    Path(target[0].get_abspath()).write_bytes(esp8266_ota_payload(raw))


def esp8266_restart_notice(target, source, env):
    """Tell the operator when it is safe to interrupt power after an ESP8266 OTA."""
    print("ESP8266: transfer complete. The bootloader is installing the firmware.")
    print("Keep power connected and avoid resetting the board until it comes back online. "
          "This can take a minute or more.")


platform = env.PioPlatform()
esp8266 = platform.name == "espressif8266"
full_firmware = any("TARGET_GLOWWORMLUCIFERINFULL" in flag for flag in env.get("BUILD_FLAGS", []))

if full_firmware and not env.IsIntegrationDump():
    build_dir = Path(env.subst("$BUILD_DIR"))
    # The pre phase must configure the build before PlatformIO resolves libraries.
    if env.get("LUCIFERIN_OTA_KEY") is None:
        key_dir = Path(env.subst("$PROJECT_WORKSPACE_DIR"))
        key_dir.mkdir(parents=True, exist_ok=True)
        key = signing_key(key_dir, Path(env.subst("$PROJECT_DIR")))
        env["LUCIFERIN_OTA_KEY"] = key
        public_der = public_key_der(key)
        header = "#pragma once\n#include <stdint.h>\n\ninline constexpr uint8_t otaPublicKey[] = {\n"
        for start in range(0, len(public_der), 12):
            header += "  " + "".join(f"0x{byte:02x}, " for byte in public_der[start:start + 12]).rstrip() + "\n"
        key_header_dir = build_dir / "ota"
        write_if_changed(key_header_dir / "OtaPublicKey.h", (header + "};\n").encode("ascii"))
        env.Append(CPPPATH=[str(key_header_dir)])
        if esp8266:
            framework_dir = Path(platform.get_package_dir("framework-arduinoespressif8266"))
            updater_source = (framework_dir / "cores" / "esp8266" / "Updater.cpp").resolve()
            adapted = adapt_esp8266(updater_source.read_text(encoding="utf-8"))
        else:
            env.Append(CPPDEFINES=["UPDATE_SIGN"])
            framework_dir = Path(platform.get_package_dir("framework-arduinoespressif32"))
            updater_source = (framework_dir / "libraries" / "Update" / "src" / "Updater.cpp").resolve()
            adapted = adapt_esp32(updater_source.read_text(encoding="utf-8"))
        adapted_updater = key_header_dir / updater_source.name
        write_if_changed(adapted_updater, adapted.encode("utf-8"))
        env.AddBuildMiddleware(use_adapted_updater, "*Updater.cpp")
    else:
        key = env["LUCIFERIN_OTA_KEY"]
        raw_bin = "$BUILD_DIR/${PROGNAME}.bin"
        ota_bin = "$BUILD_DIR/${PROGNAME}-ota.bin" + (".gz" if esp8266 else "")
        signed = env.Command(ota_bin, [raw_bin, "$PROJECT_DIR/scripts/ota_signing.py"], sign_firmware)
        env.Depends(signed, env.Value(public_key_der(key)))
        env.Depends("buildprog", signed)
        is_espota = Path(env.subst("$UPLOADER")).name == "espota.py"
        if esp8266 and is_espota:
            legacy_bin = "$BUILD_DIR/${PROGNAME}-legacy.bin.gz"
            legacy = env.Command(legacy_bin, [raw_bin, "$PROJECT_DIR/scripts/ota_signing.py"], compress_legacy_firmware)
            legacy_upload = env.AddCustomTarget(
                "upload-legacy", legacy,
                env.VerboseAction(env["UPLOADCMD"].replace("$SOURCE", f'"{legacy_bin}"'),
                                  "Uploading gzip for the first update from legacy firmware"),
                title="Upload to a legacy ESP8266",
            )
            env.AddPostAction(legacy_upload, esp8266_restart_notice)
            env.AddPostAction("upload", esp8266_restart_notice)
        if "upload" in COMMAND_LINE_TARGETS and is_espota:
            env.Depends("upload", signed)
            env.Replace(UPLOADCMD=env["UPLOADCMD"].replace("$SOURCE", f'"{ota_bin}"'))
