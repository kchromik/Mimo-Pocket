#pragma once
// WebServer handles one multipart request at a time. Stage it in PSRAM so
// unauthenticated or corrupt data can never wear or modify the flash.
constexpr size_t maxImage = 0x290000;
static uint8_t *packageData = nullptr;
static size_t received = 0;
static bool otaReboot = false;
static bool uploadDenied = false;

void discardUpdate() {
  free(packageData);
  packageData = nullptr;
  received = 0;
}

void receiveUpdate() {
  auto &part = server.upload();
  if (part.status == UPLOAD_FILE_START) {
    discardUpdate();
    uploadDenied = !allowRequest(true);
    if (uploadDenied || part.name != "firmware" || !syncStartedAt || restarting) return;
    RecorderLock lock;
    if (recording || playback || savedAt || !sdReady || !storage ||
        (!deviceBattery.usb && deviceBattery.percent < 30)) return;
    packageData = static_cast<uint8_t *>(ps_malloc(maxImage + 96));
    syncStartedAt = millis();
  } else if (part.status == UPLOAD_FILE_WRITE && packageData) {
    if (part.currentSize > maxImage + 96 - received) return discardUpdate();
    memcpy(packageData + received, part.buf, part.currentSize);
    received += part.currentSize;
  } else if (part.status == UPLOAD_FILE_ABORTED) {
    uploadDenied = false;
    discardUpdate();
  }
}

bool validRelease(const uint8_t *p, size_t size, uint32_t &length) {
  if (!p || size < 96 || memcmp(p, "MIMO146C", 8)) return false;
  uint32_t version;
  memcpy(&version, p + 8, 4);
  memcpy(&length, p + 12, 4);
  if (version <= MIMO_RELEASE || length < 1024 || length > maxImage ||
      size <= length+16 || size > length+88 || p[16]!=0xe9 || p[28]!=9 || p[29]!=0) return false;
  uint8_t digest[32];
  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  bool ok = mbedtls_sha256(p, length+16, digest, 0)==0 &&
      mbedtls_pk_parse_public_key(&key, roundKey, sizeof(roundKey))==0 &&
      mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, digest, sizeof(digest),
                        p+length+16, size-length-16)==0;
  mbedtls_pk_free(&key);
  return ok;
}

void finishUpdate() {
  if (uploadDenied) { uploadDenied=false; return; }
  if (!packageData) { error(409,"Sync, microSD, Leerlauf und Akkustand (ab 30 %) prüfen."); return; }
  uint32_t length=0;
  if (!validRelease(packageData,received,length)) {
    discardUpdate();
    error(400,"Signatur, Modell oder Version ungültig.");
    return;
  }
  noteDeviceActivity();
  showDevicePage({DisplayPage::Fault,"Update läuft"});
  displayDirty = true;
  const auto *slot = esp_ota_get_next_update_partition(nullptr);
  esp_ota_handle_t handle;
  bool ok = slot && slot->size>=length && esp_ota_begin(slot,length,&handle)==ESP_OK;
  if (ok) {
    for (size_t pos=0; pos<length; pos+=4096) {
      if (esp_ota_write(handle,packageData+16+pos,std::min<size_t>(4096,length-pos))!=ESP_OK) {
        esp_ota_abort(handle);
        ok=false;
        break;
      }
      delay(1);
    }
    if (ok) ok=esp_ota_end(handle)==ESP_OK && esp_ota_set_boot_partition(slot)==ESP_OK;
  }
  discardUpdate();
  if (!ok) { error(500,"Installation fehlgeschlagen. Bisherige Version bleibt aktiv."); return; }
  otaReboot = true;
  json(200,"{}");
}
