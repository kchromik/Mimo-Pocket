#include <Arduino.h>
#include <ESP_I2S.h>
#include <FS.h>
#ifndef MIMO_POCKET_ROUND
#include <LittleFS.h>
#endif
#include <Preferences.h>
#include <SD_MMC.h>
#include <WebServer.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_random.h>
#include <esp_partition.h>
#include <algorithm>
#include <vector>

#include "DeviceClock.h"
#include "DeviceDisplay.h"
#include "HomeWiFi.h"
#include "WebPage.h"
#ifdef MIMO_POCKET_ROUND
#include "PocketTone.h"
#include "RoundMic.h"
#include "RoundRelease.h"
#include <esp_ota_ops.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#ifndef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error Round OTA requires rollback support
#endif
extern "C" bool verifyRollbackLater() { return true; }
#include <atomic>
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#else
#include "src/es8311/es8311.h"
#endif

#ifdef MIMO_POCKET_HEADLESS
#include "PocketPower.h"
#include "PocketTone.h"
#include "ChargeNotice.h"
PowerKey powerKeyEvent(bool init);
#endif
namespace {
constexpr uint32_t sampleRate = 16000;
constexpr uint32_t bytesPerSecond = sampleRate * sizeof(int16_t);
constexpr uint32_t reserveBytes = 128 * 1024;
constexpr size_t headerSize = 44;
constexpr uint32_t maxAudioBytes = 0xFFFFFF00;
constexpr char folder[] = "/recordings";

#ifdef MIMO_POCKET_ROUND
constexpr int sdaPin = 11, sclPin = 10;
constexpr int sdClock = 14, sdCommand = 17, sdData = 16;
#else
// Waveshare ESP32-S3-Touch-AMOLED-1.8, original and V2 audio and SD wiring.
constexpr int sdaPin = 15;
constexpr int sclPin = 14;
constexpr int mclkPin = 16;
constexpr int bclkPin = 9;
constexpr int wordPin = 45;
constexpr int dataInPin = 10;
constexpr int dataOutPin = 8;
constexpr int speakerEnablePin = 46;
constexpr int sdClock = 2;
constexpr int sdCommand = 1;
constexpr int sdData = 3;
#endif
constexpr int recordButtonPin = 0;

constexpr uint8_t minBrightness = 10;
constexpr uint32_t screenIdleMs = 20000;
constexpr uint32_t batteryAudioDimMs = 8000;
constexpr uint32_t batteryPowerOffIdleMs = 120000;
constexpr uint32_t savedScreenMs = 3200;
#ifdef MIMO_POCKET_ROUND
constexpr uint32_t tagSelectionMs = 8000;
#else
constexpr uint32_t tagSelectionMs = 5000;
#endif
constexpr uint32_t syncModeMs = 300000;
constexpr uint32_t wifiRetryMs = 3000;
constexpr uint32_t buttonDebounceMs = 45;
constexpr char outputKey[] = "output";
constexpr char webLoginKey[] = "webLogin";
constexpr char webLoginRealm[] = "Mimo Pocket";
struct WebLogin {
  char username[33] = {};
  char password[65] = {};
};
WebLogin webLogin;
struct OutputSettings {
  uint8_t brightness = 67;
  uint8_t volume = 62;
  uint8_t batteryStandby = 1;
};
static_assert(sizeof(OutputSettings) == 3);
OutputSettings outputSettings;
const char *outputMessage = "";

Preferences prefs;
HomeWiFi homeWiFi;
WebServer server(80);
I2SClass i2s;
SemaphoreHandle_t recorderMutex = nullptr;
struct RecorderLock {
  RecorderLock() { xSemaphoreTake(recorderMutex, portMAX_DELAY); }
  ~RecorderLock() { xSemaphoreGive(recorderMutex); }
};

#ifdef MIMO_POCKET_ROUND
// The round recorder never mounts or formats the internal recordings partition.
constexpr bool useSd = true;
constexpr char noCard[] = "microSD nicht erkannt. Gerät ausschalten und FAT32-Karte prüfen.";
constexpr char badCard[] = "microSD nicht lesbar. Karte und Dateisystem prüfen.";
constexpr char fullCard[] = "microSD voll. Bitte Platz schaffen.";
constexpr char noFolder[] = "Aufnahmeordner auf der microSD nicht verfügbar.";
#else
bool useSd = false;
bool flashReady = false;
#endif
bool micReady = false;
fs::FS *storage = nullptr;
File recording;
File playback;
DeviceClip playingClip;
uint32_t playbackLeft = 0;
uint32_t playbackSize = 0;
uint32_t playbackDrainAt = 0;
const char *playbackMessage = "";
String pendingPath;
String accessPoint;
String accessPassword;
char accessPointSuffix[5];
bool wifiReady = false;
String fault;
uint32_t audioBytes = 0;
uint32_t sinceSync = 0;
uint32_t recordingLimit = 0;
uint16_t peak = 0;
#ifdef MIMO_POCKET_ROUND
Waveform waveform;
RoundMic roundMic;
// The audio task can also complete a clip. Only loop() tears down peripherals.
std::atomic<bool> roundOffRequested{false};
#endif
bool sdReady = false;
bool restarting = false;
uint32_t restartAt = 0;
uint32_t savedAt = 0;
uint32_t tagShownAt = 0;
bool tagFinished = false;
DeviceTags deviceTags{4, {"Arbeit", "Privat", "Idee", "Aufgabe"}};
DeviceTags offeredTags;
char savedClipId[20] = {};
constexpr char tagsKey[] = "clipTags";
#ifdef MIMO_POCKET_HEADLESS
PocketPower pocket;
bool renewAfterAudio = false;  // Written by the audio task under RecorderLock.
#else
uint32_t syncStartedAt = 0;
#endif
DeviceClip clipToDelete;
uint32_t libraryRevision = 0;
DisplayPage devicePage = DisplayPage::Ready;
DisplayPage displayedPage = DisplayPage::Starting;
BatteryStatus deviceBattery;
bool displayDirty = true;
bool displaySleeping = false;
bool displayDimmed = false;
bool ignoreBootUntilRelease = false;
uint32_t lastScreenActivity;
uint32_t lastDeviceActivity;
uint32_t bootAnimationAt;
uint8_t bootFrame = 18;
std::vector<DeviceClip> deviceClips;
size_t clipPage = 0;
uint32_t cachedClipsRevision = UINT32_MAX;

void noteDeviceActivity(bool wakeDisplay = true) {
  lastDeviceActivity = millis();
#ifdef MIMO_POCKET_HEADLESS
  pocket.renew(lastDeviceActivity);
#endif
  if (!wakeDisplay) return;
  lastScreenActivity = lastDeviceActivity;
#ifdef MIMO_POCKET_HEADLESS
  displaySleeping = true;
  return;
#endif
  if (displaySleeping || displayDimmed) {
    if (displaySleeping) setDeviceDisplayAwake(true);
    setDeviceBrightness(outputSettings.brightness);
    displaySleeping = displayDimmed = false;
    displayDirty = true;
  }
}

void put16(uint8_t *dst, uint16_t value) {
  dst[0] = value;
  dst[1] = value >> 8;
}

void put32(uint8_t *dst, uint32_t value) {
  put16(dst, value);
  put16(dst + 2, value >> 16);
}

void fillWavHeader(uint8_t (&header)[headerSize], uint32_t size) {
  memset(header, 0, sizeof(header));
  // The on-device audio payload is always mono 16-bit PCM.
  memcpy(header, "RIFF", 4);
  put32(header + 4, size + 36);
  memcpy(header + 8, "WAVEfmt ", 8);
  put32(header + 16, 16);
  put16(header + 20, 1);
  put16(header + 22, 1);
  put32(header + 24, sampleRate);
  put32(header + 28, bytesPerSecond);
  put16(header + 32, 2);
  put16(header + 34, 16);
  memcpy(header + 36, "data", 4);
  put32(header + 40, size);
}

bool writeWavHeader(File &file, uint32_t size) {
  uint8_t header[headerSize];
  fillWavHeader(header, size);
  return file.seek(0) && file.write(header, sizeof(header)) == sizeof(header);
}

String clipPath(const String &id, const char *suffix) {
  return String(folder) + "/" + id + suffix;
}

bool validId(const String &id) {
  if (id.length() != 19 || id[10] != '-') return false;
  for (size_t i = 0; i < id.length(); ++i) {
    if (i == 10) continue;
    const char c = id[i];
    if (c >= '0' && c <= '9') continue;
    if (i > 10 && c >= 'a' && c <= 'f') continue;
    return false;
  }
  return true;
}

String entryId(const File &entry, const char *suffix) {
  String name = entry.name();
  const int slash = name.lastIndexOf('/');
  if (slash >= 0) name.remove(0, slash + 1);
  if (!name.endsWith(suffix)) return "";
  name.remove(name.length() - strlen(suffix));
  return validId(name) ? name : String();
}

bool validTag(const String &label) {
  if (!label.length() || label.length() > maxTagBytes) return false;
  size_t letters = 0;
  bool hasText = false;
  for (size_t index = 0; index < label.length(); ++index) {
    const unsigned char c = label[index];
    if (c == 0xc3 && index + 1 < label.length() && label[index + 1] &&
        strchr("\xa4\xb6\xbc\x84\x96\x9c\x9f", label[index + 1])) {
      ++index;
      hasText = true;
    } else if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
      hasText = true;
    } else if (c != ' ' && c != '-' && c != '_') return false;
    ++letters;
  }
  return hasText && letters <= 16;
}

String readClipTag(const String &id) {
  File file = storage->open(clipPath(id, ".tag"));
  if (!file || !file.size() || file.size() > maxTagBytes) return "";
  char tag[maxTagBytes + 1] = {};
  const size_t expected = file.size();
  if (file.read(reinterpret_cast<uint8_t *>(tag), expected) != expected) return "";
  return strlen(tag) == expected && validTag(tag) ? String(tag) : String();
}

bool saveClipTag(const char *id, const char *tag) {
  if (!storage || !storage->exists(clipPath(id, ".wav"))) return false;
  const String path = clipPath(id, ".tag");
  const String partial = clipPath(id, ".tagtmp");
  File file = storage->open(partial, FILE_WRITE);
  if (!file) return false;
  const size_t length = strlen(tag);
  const bool written = file.write(reinterpret_cast<const uint8_t *>(tag), length) == length;
  file.close();
  if (written && !storage->exists(path) && storage->rename(partial, path)) return true;
  storage->remove(partial);
  return false;
}

String publishedPath(const String &partPath) {
  return partPath.substring(0, partPath.length() - 5) + ".wav";
}

// Keep ID and timestamp intact. Only the monotonic counter lives in NVS.
// An unavailable counter or a full card must never prevent publishing the WAV.
void rememberOrder(const String &wav) {
  const uint32_t next = prefs.getUInt("clipSeq", 0) + 1;
  if (!next || prefs.putUInt("clipSeq", next) != sizeof(next)) return;
  File file = storage->open(wav.substring(0, wav.length() - 4) + ".ord", FILE_WRITE);
  if (file) file.write(reinterpret_cast<const uint8_t *>(&next), sizeof(next));
}

uint32_t clipOrder(const String &id) {
  const String path = clipPath(id, ".ord");
  if (!storage->exists(path)) return 0;
  File file = storage->open(path);
  uint32_t value = 0;
  if (!file || file.size() != sizeof(value) ||
      file.read(reinterpret_cast<uint8_t *>(&value), sizeof(value)) != sizeof(value)) return 0;
  return value;
}

bool publishClip(const String &partPath) {
  const String finalPath = publishedPath(partPath);
  if (storage->exists(finalPath) || !storage->rename(partPath, finalPath)) return false;
  rememberOrder(finalPath);
  return true;
}

uint32_t wavAudioSize(File &file, bool allowPlaceholder = false) {
  uint8_t header[headerSize];
  if (!file || file.size() <= headerSize || file.read(header, sizeof(header)) != sizeof(header)) return 0;
  // Mimo Pocket recordings are PCM, mono, 16 kHz and 16-bit.
  constexpr uint8_t format[] = {16, 0, 0, 0, 1, 0, 1, 0, 0x80, 0x3e, 0, 0,
                                0x00, 0x7d, 0, 0, 2, 0, 16, 0};
  if (memcmp(header, "RIFF", 4) || memcmp(header + 8, "WAVEfmt ", 8) ||
      memcmp(header + 16, format, sizeof(format)) || memcmp(header + 36, "data", 4)) return 0;
  const uint32_t declared = uint32_t(header[40]) | (uint32_t(header[41]) << 8) |
                            (uint32_t(header[42]) << 16) | (uint32_t(header[43]) << 24);
  const size_t payload = (file.size() - headerSize) & ~size_t(1);
  if (payload > maxAudioBytes || (declared & 1) || declared > payload) return 0;
  if (allowPlaceholder && !declared) return payload;
  return declared;
}

void recoverClips() {
#ifdef MIMO_POCKET_ROUND
  // A removable card can contain unrelated or conflicting files. Only
  // repair our own WAV format, and leave unreadable files untouched.
  std::vector<String> pending;
  {
    File dir = storage->open(folder);
    for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      if (entry.isDirectory()) continue;
      String id = entryId(entry, ".part");
      if (id.length()) pending.push_back(clipPath(id, ".part"));
    }
  }
  for (const auto &path : pending) {
    if (storage->exists(publishedPath(path))) continue;
    File part = storage->open(path, "r+");
    if (!part || !wavAudioSize(part, true)) continue;
    size_t size = (part.size() - headerSize) & ~size_t(1);
    if (!writeWavHeader(part, size)) continue;
    part.flush();
    part.close();
    File check = storage->open(path, FILE_READ);
    if (!check || wavAudioSize(check) != size) continue;
    check.close();
    publishClip(path);
  }
#else
  for (;;) {
    String path;
    {
      File dir = storage->open(folder);
      for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        const String id = entryId(entry, ".part");
        if (id.length()) {
          path = clipPath(id, ".part");
          break;
        }
      }
    }
    if (!path.length()) return;
    File part = storage->open(path, useSd ? "r+" : FILE_READ);
    if (!part) {
      fault = "Eine angefangene Aufnahme konnte nicht geöffnet werden.";
      return;
    }
    const size_t size = part.size();
    if (size < headerSize + sizeof(int16_t)) {
      part.close();
      if (storage->remove(path)) continue;
    } else {
      const size_t dataSize = size - headerSize;
      // A partial sample can remain after loss of power. Playback obeys the WAV data size.
      const bool repaired = useSd
          ? dataSize <= maxAudioBytes && writeWavHeader(part, dataSize & ~size_t(1))
          : wavAudioSize(part, true) != 0;
      part.close();
      if (repaired && publishClip(path)) continue;
    }
    fault = "Eine angefangene Aufnahme konnte nicht wiederhergestellt werden.";
    return;
  }
#endif
}

uint64_t totalStorage() {
#ifndef MIMO_POCKET_ROUND
  if (!useSd) return LittleFS.totalBytes();
#endif
  return SD_MMC.totalBytes();
}

uint64_t usedStorage() {
#ifndef MIMO_POCKET_ROUND
  if (!useSd) return LittleFS.usedBytes();
#endif
  return SD_MMC.usedBytes();
}

bool hasRecordingSpace(uint64_t total, uint64_t used) {
  return total > used && total - used > reserveBytes + 512;
}

#ifdef MIMO_POCKET_ROUND
bool startAudio(bool input, uint8_t volume = outputSettings.volume) {
  i2s.setTimeout(45);
  if (input) {
    roundMic = {};
    i2s.setPins(15, 2, -1, 39);
    return i2s.begin(I2S_MODE_STD, sampleRate, I2S_DATA_BIT_WIDTH_32BIT,
                     I2S_SLOT_MODE_MONO, I2S_STD_SLOT_RIGHT);
  }
  i2s.setPins(48, 38, 47, -1);
  return i2s.begin(I2S_MODE_STD, sampleRate, I2S_DATA_BIT_WIDTH_16BIT,
                   I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH);
}
// Acoustic check with a second I2S peripheral. Only aggregate levels leave RAM.
void checkRoundAudio() {
  RecorderLock lock;
  if (recording || playback || restarting || !outputSettings.volume) {
    Serial.println("AudioCheck busy or muted");
    return;
  }
  noteDeviceActivity();
  showDevicePage({DisplayPage::Fault,"Mikrofontest"});
  displayDirty=true;
  I2SClass speaker;
  speaker.setPins(48,38,47,-1);
  bool ok = speaker.begin(I2S_MODE_STD,sampleRate,I2S_DATA_BIT_WIDTH_16BIT,
                          I2S_SLOT_MODE_STEREO,I2S_STD_SLOT_BOTH) && startAudio(true);
  int16_t out[512];
  int32_t in[256];
  Waveform meter;
  const int volume=min<int>(outputSettings.volume,55);
  // 16 ms blocks. Ignore DMA latency and settling at each transition.
  for (int phase=0;ok && phase<4;++phase) {
    int hz=phase==1 ? 1000 : phase==2 ? 1500 : 0;
    for (int i=0;i<256;++i) {
      auto v=PocketTone::scale(int16_t(4800*sinf(2*PI*hz*i/sampleRate)),volume);
      out[2*i]=out[2*i+1]=v;
    }
    double energy=0, p1=0, p2=0;
    int peakValue=0, clipped=0;
    for (int b=0;b<20;++b) {
      ok=speaker.write(reinterpret_cast<uint8_t*>(out),sizeof out)==sizeof out &&
         i2s.readBytes(reinterpret_cast<char*>(in),sizeof in)==sizeof in;
      if (!ok) break;
      float c1=0,s1=0,c2=0,s2=0;
      for (int i=0;i<256;++i) {
        int16_t v=roundMic.convert(in[i]);
        if (b<10) continue;
        meter.push(&v,1);
        peakValue=max(peakValue,abs(int(v)));
        clipped+=abs(int(v))>=32767;
        energy+=double(v)*v;
        float angle=2*PI*(i%32)/32;
        c1+=v*cosf(2*angle); s1+=v*sinf(2*angle);
        c2+=v*cosf(3*angle); s2+=v*sinf(3*angle);
      }
      p1+=c1*c1+s1*s1;
      p2+=c2*c2+s2*s2;
    }
    if (ok) Serial.printf("AudioCheck hz=%d rms=%.1f peak=%d clip=%d bin1000=%.1f bin1500=%.1f bar=%d\n",
      hz,sqrt(energy/2560),peakValue,clipped,sqrt(p1/10)/128,sqrt(p2/10)/128,
      meter.snapshot().bars[Waveform::width-1]);
  }
  i2s.end();
  speaker.end();
  Serial.println(ok?"AudioCheck done":"AudioCheck failed");
}

bool detectMic() {
  const bool ready = startAudio(true);
  i2s.end();
  return ready;
}
bool updateSpeakerVolume(uint8_t) { return true; } // software attenuation
void muteAmplifier() {} // PCM5101 has no enable GPIO
#else
void muteAmplifier() { digitalWrite(speakerEnablePin, LOW); }
bool detectMic() {
  Wire.beginTransmission(ES8311_ADDRRES_0);
  return Wire.endTransmission() == 0;
}

bool applySpeakerVolume(es8311_handle_t codec, uint8_t volume) {
#ifdef MIMO_POCKET_HEADLESS
  // The bundled driver maps 75 to ES8311 DAC register 0xBF (0 dB).
  const uint8_t dac = 75;
#else
  const uint8_t dac = volume;
#endif
  return es8311_voice_volume_set(codec, dac, nullptr) == ESP_OK &&
         es8311_voice_mute(codec, volume == 0) == ESP_OK;
}

bool updateSpeakerVolume(uint8_t volume) {
  es8311_handle_t codec = es8311_create(0, ES8311_ADDRRES_0);
  if (!codec) return false;
  const bool applied = applySpeakerVolume(codec, volume);
  es8311_delete(codec);
  return applied;
}

#endif

void loadOutputSettings() {
  OutputSettings saved;
  const size_t stored = prefs.getBytesLength(outputKey);
  if ((stored == 2 || stored == sizeof(saved)) &&
      prefs.getBytes(outputKey, &saved, stored) == stored &&
      saved.brightness >= minBrightness && saved.brightness <= 100 && saved.volume <= 100 &&
      saved.batteryStandby <= 1) {
    outputSettings = saved;
  }
  setDeviceBrightness(outputSettings.brightness);
}

bool setOutputSettings(const OutputSettings &settings) {
  const bool volumeChanged = settings.volume != outputSettings.volume;
  const bool brightnessChanged = settings.brightness != outputSettings.brightness;
  if (!volumeChanged && !brightnessChanged && settings.batteryStandby == outputSettings.batteryStandby) return true;
  {
    RecorderLock lock;
    const bool liveVolume = volumeChanged && playback;
    if ((liveVolume && !updateSpeakerVolume(settings.volume)) ||
        prefs.putBytes(outputKey, &settings, sizeof(settings)) != sizeof(settings)) {
      if (liveVolume) updateSpeakerVolume(outputSettings.volume);
      return false;
    }
    outputSettings = settings;
  }
  if (brightnessChanged && !displaySleeping && !displayDimmed) setDeviceBrightness(settings.brightness);
  displayDirty = true;
  return true;
}

#ifndef MIMO_POCKET_ROUND
bool startAudio(bool input, uint8_t volume = outputSettings.volume) {
  i2s.setTimeout(45);
  i2s.setPins(bclkPin, wordPin, input ? -1 : dataOutPin, input ? dataInPin : -1, mclkPin);
  if (!i2s.begin(I2S_MODE_STD, sampleRate, I2S_DATA_BIT_WIDTH_16BIT,
                 I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) return false;

  es8311_handle_t codec = es8311_create(0, ES8311_ADDRRES_0);
  if (!codec) return false;
  const es8311_clock_config_t clock = {
    .mclk_inverted = false,
    .sclk_inverted = false,
    .mclk_from_mclk_pin = true,
    .mclk_frequency = sampleRate * 256,
    .sample_frequency = sampleRate,
  };
  bool ready = es8311_init(codec, &clock, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16) == ESP_OK;
  if (ready && input) {
    ready = es8311_microphone_config(codec, false) == ESP_OK &&
            es8311_microphone_gain_set(codec, ES8311_MIC_GAIN_18DB) == ESP_OK;
  } else if (ready) {
    ready = applySpeakerVolume(codec, volume);
  }
  es8311_delete(codec);
  if (ready && !input) digitalWrite(speakerEnablePin, HIGH);
  return ready;
}
#endif

#if defined(MIMO_POCKET_HEADLESS) || defined(MIMO_POCKET_ROUND)
// Called only from the main loop, with the recorder locked and I2S idle.
bool signalTone(PocketTone::Cue cue, uint8_t volume = outputSettings.volume) {
  static_assert(sampleRate == PocketTone::rate, "Pocket tone sample rate");
  if (recording || playback || !volume) return false;
  const bool ready = startAudio(false, volume);
  const bool sent = ready && PocketTone::render(cue, [](const int16_t *block, size_t bytes) {
    return i2s.write(reinterpret_cast<const uint8_t *>(block), bytes) == bytes;
  }, volume);
  muteAmplifier();
  i2s.end();
  if (!sent) Serial.println("Pocket: Tonsignal fehlgeschlagen.");
  return sent;
}

// USB speaker check. Do not start the microphone or create a memo.
void testPocketTones() {
  RecorderLock lock;
  if (recording || playback || restarting || !outputSettings.volume) {
    Serial.println("Tontest: belegt oder stumm");
    return;
  }
  const bool first = signalTone(PocketTone::start);
  delay(500);
  const bool second = signalTone(PocketTone::saved);
  Serial.printf("Tontest: Start=%d Speichern=%d\n", first, second);
}
#endif

void finishPlayback() {
  muteAmplifier();
  i2s.end();
  playback.close();
#ifdef MIMO_POCKET_HEADLESS
  renewAfterAudio = true;
#endif
}

bool beginPlayback(const DeviceClip &clip) {
  RecorderLock lock;
  if (recording || playback || restarting || !storage) return false;
  File file = storage->open(clipPath(clip.id, ".wav"));
  const uint32_t size = wavAudioSize(file, !useSd);
  if (!size || !startAudio(false)) {
    muteAmplifier();
    i2s.end();
    playbackMessage = "Wiedergabefehler";
    return false;
  }
  playback = file;
  playingClip = clip;
  playbackSize = playbackLeft = size;
  playbackDrainAt = 0;
  playbackMessage = "";
  outputMessage = "";
  return true;
}

void playAudioBlock(int16_t *samples, int16_t *stereo, size_t sampleCapacity) {
  if (!playbackLeft) {
    if (static_cast<int32_t>(millis() - playbackDrainAt) >= 0) finishPlayback();
    return;
  }
  const size_t wanted = min<size_t>(playbackLeft, sampleCapacity * sizeof(samples[0]));
  if (playback.read(reinterpret_cast<uint8_t *>(samples), wanted) != wanted) {
    playbackMessage = "Lesefehler";
    finishPlayback();
    return;
  }
  const size_t count = wanted / sizeof(samples[0]);
  for (size_t i = 0; i < count; ++i) {
#if defined(MIMO_POCKET_HEADLESS) || defined(MIMO_POCKET_ROUND)
    const int16_t value = PocketTone::scale(samples[i], outputSettings.volume);
#else
    const int16_t value = samples[i];
#endif
    stereo[i * 2] = stereo[i * 2 + 1] = value;
  }
  const size_t outputBytes = 2 * wanted;
  if (i2s.write(reinterpret_cast<const uint8_t *>(stereo), outputBytes) != outputBytes) {
    playbackMessage = "Audiofehler";
    finishPlayback();
    return;
  }
  playbackLeft -= wanted;
  if (!playbackLeft) playbackDrainAt = millis() + 120;
}

bool finishRecording(bool completed = false) {
  i2s.end();
  const uint32_t length = audioBytes;
  // Rewriting the beginning of a LittleFS file can copy the entire recording.
  // Keep its placeholder there and produce the complete header while serving.
  const bool valid = length && (!useSd || writeWavHeader(recording, length));
#ifdef MIMO_POCKET_ROUND
  recording.flush();
#endif
  recording.close();
#ifdef MIMO_POCKET_HEADLESS
  renewAfterAudio = true;
#endif
  peak = 0;
  if (!length) {
    storage->remove(pendingPath);
    fault = "Das Mikrofon hat keine Audiodaten geliefert.";
    return false;
  }
#ifdef MIMO_POCKET_ROUND
  // Verify the closed file before publishing. Failed writes stay recoverable.
  File saved = storage->open(pendingPath, FILE_READ);
  const bool verified = saved && saved.size() == headerSize + length &&
                        wavAudioSize(saved, !useSd) == length;
  saved.close();
  if (!verified) {
    fault = "Aufnahme auf der microSD konnte nicht geprüft werden.";
    return false;
  }
#endif
  if (!valid || !publishClip(pendingPath)) {
    fault = "Aufnahme konnte nicht abgeschlossen werden. Ein Neustart versucht die Wiederherstellung.";
    return false;
  }
#ifdef MIMO_POCKET_ROUND
  // The audio task can hit the storage limit. Only the UI loop wakes the screen.
  savedAt = completed ? millis() : 0;
  if (completed && !savedAt) savedAt = UINT32_MAX;
  const bool canOffer = completed;
#else
  savedAt = millis();
  const bool canOffer = completed && !displaySleeping;
#endif
  tagShownAt = 0;
  tagFinished = false;
  offeredTags.count = 0;
  if (canOffer && deviceTouchAvailable() && deviceTags.count) {
    offeredTags = deviceTags;
    pendingPath.substring(strlen(folder) + 1, pendingPath.length() - 5).toCharArray(savedClipId, sizeof(savedClipId));
  }
#ifdef MIMO_POCKET_ROUND
  if (completed && !offeredTags.count) roundOffRequested = true;
#endif
  ++libraryRevision;
  return true;
}

void runAudio(void *) {
#ifdef MIMO_POCKET_ROUND
  int32_t micInput[256];
  int16_t stereo[512];
#else
  int16_t input[512];
#endif
  int16_t samples[256];
  uint8_t missed = 0;
  for (;;) {
    {
      RecorderLock lock;
      if (recording) {
#ifdef MIMO_POCKET_ROUND
        const size_t read = i2s.readBytes(reinterpret_cast<char *>(micInput), sizeof(micInput));
        const size_t count = read / sizeof(micInput[0]);
#else
        const size_t read = i2s.readBytes(reinterpret_cast<char *>(input), sizeof(input));
        const size_t count = read / (2 * sizeof(input[0]));
#endif
        if (count) {
          missed = 0;
          uint16_t largest = 0;
          for (size_t i = 0; i < count; ++i) {
#ifdef MIMO_POCKET_ROUND
            samples[i] = roundMic.convert(micInput[i]);
#else
            const int16_t left = input[i * 2];
            const int16_t right = input[i * 2 + 1];
            samples[i] = abs(static_cast<int>(left)) >= abs(static_cast<int>(right)) ? left : right;
#endif
            largest = max(largest, static_cast<uint16_t>(abs(static_cast<int>(samples[i]))));
          }
#ifdef MIMO_POCKET_ROUND
          waveform.push(samples,count);
#endif
          peak = max(largest, static_cast<uint16_t>(peak * 7 / 8));
          const size_t wanted = count * sizeof(samples[0]);
          const size_t saved = recording.write(reinterpret_cast<const uint8_t *>(samples), wanted);
          audioBytes += saved & ~size_t(1);
          sinceSync += saved;
          if (saved != wanted) {
            if (finishRecording()) fault = "Schreibfehler. Der aufgenommene Teil wurde gespeichert.";
          } else if (audioBytes >= recordingLimit) {
#ifdef MIMO_POCKET_ROUND
            finishRecording(true);
#else
            if (finishRecording()) fault = "Speichergrenze erreicht. Die Aufnahme wurde gespeichert.";
#endif
          } else if (sinceSync >= bytesPerSecond) {
            recording.flush();
            sinceSync = 0;
          }
        } else if (++missed >= 20) {
          if (finishRecording()) fault = "Mikrofonsignal unterbrochen. Der aufgenommene Teil wurde gespeichert.";
        }
      } else {
        missed = 0;
#ifdef MIMO_POCKET_ROUND
        if (playback) playAudioBlock(samples, stereo, sizeof(samples) / sizeof(samples[0]));
#else
        if (playback) playAudioBlock(samples, input, sizeof(samples) / sizeof(samples[0]));
#endif
      }
    }
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

void json(int status, const String &body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(status, "application/json; charset=utf-8", body);
}

void error(int status, const String &message) {
  // Messages are firmware literals without dynamic input.
  json(status, "{\"error\":\"" + message + "\"}");
}

bool onDeviceNetwork() {
  return server.client().localIP() == WiFi.softAPIP();
}

bool expectedHost(const String &actual, const String &name) {
  return actual.equalsIgnoreCase(name) || actual.equalsIgnoreCase(name + ":80");
}

bool allowRequest(bool mutation = false) {
  const String host = server.hostHeader();
  const bool ownName = expectedHost(host, homeWiFi.host() + ".local");
  if (onDeviceNetwork()) {
    // mDNS can resolve the recorder name to the access point address as well.
    if (!ownName && !expectedHost(host, WiFi.softAPIP().toString())) {
      error(403, "Öffne Mimo Pocket über 192.168.4.1.");
      return false;
    }
  } else {
    const bool homeHost = homeWiFi.connected() && server.client().localIP() == homeWiFi.address() &&
        (ownName || expectedHost(host, homeWiFi.address().toString()));
    if (!homeHost) {
      error(403, "Öffne Mimo Pocket über die auf dem Display gezeigte Adresse.");
      return false;
    }
  }
  if (webLogin.username[0] && !server.authenticate(
      [](HTTPAuthMethod mode, String username, String[]) -> String * {
        return mode == DIGEST_AUTH && username.equalsConstantTime(webLogin.username)
            ? new String(webLogin.password) : nullptr;
      })) {
    server.requestAuthentication(DIGEST_AUTH, webLoginRealm, "Melde dich mit deinem Mimo-Pocket-Webzugang an.");
    return false;
  }
  if (mutation && server.header("X-Mimo-Pocket-Request") != "1") {
    error(403, "Anfrage wurde abgewiesen.");
    return false;
  }
  // Studio clock sync and read-only status polling are not user activity.
  if (mutation && server.uri() != "/api/clock") noteDeviceActivity(false);
  return true;
}

bool parseNumber(const String &value, int64_t minValue, int64_t maxValue, int64_t &number) {
  if (!value.length() || value.length() > 12) return false;
  for (size_t i = value[0] == '-' ? 1 : 0; i < value.length(); ++i) {
    if (value[i] < '0' || value[i] > '9') return false;
  }
  char *end;
  number = strtoll(value.c_str(), &end, 10);
  return end != value.c_str() && *end == '\0' && number >= minValue && number <= maxValue;
}

void status() {
  if (!allowRequest()) return;
  String body;
  char numbers[640];
  {
    RecorderLock lock;
    // Avoid re-counting free clusters during capture.
    static uint64_t lastUsed = 0;
    const uint64_t total = storage ? totalStorage() : 0;
    if (storage && !recording) lastUsed = usedStorage();
    const uint64_t used = min(total, lastUsed + (recording ? audioBytes : 0));
    snprintf(numbers, sizeof(numbers),
             "{\"deviceId\":\"%012llx\",\"recording\":%s,\"ms\":%lu,\"peak\":%u,\"total\":%llu,\"used\":%llu,"
             "\"epoch\":%llu,\"storageReady\":%s,\"micReady\":%s,\"sd\":%s,\"revision\":%lu,"
             "\"playing\":%s,\"displaySleeping\":%s,\"tagging\":%s,\"syncMode\":%s,"
#ifdef MIMO_POCKET_ROUND
             "\"canRecord\":%s,\"battery\":{\"estimated\":true,"
#else
             "\"battery\":{"
#endif
             "\"percent\":%d,\"present\":%s,\"charging\":%s,\"usb\":%s,\"available\":%s,\"full\":%s},\"fault\":\"",
             static_cast<unsigned long long>(ESP.getEfuseMac() & UINT64_C(0xffffffffffff)),
             recording ? "true" : "false", static_cast<unsigned long>(recording ? audioBytes / 32 : 0),
             recording ? peak : 0, static_cast<unsigned long long>(total), static_cast<unsigned long long>(used),
             static_cast<unsigned long long>(validDeviceTime(time(nullptr)) ? time(nullptr) : 0),
             storage ? "true" : "false", micReady ? "true" : "false",
             useSd ? "true" : "false", static_cast<unsigned long>(libraryRevision),
             playback ? "true" : "false", displaySleeping ? "true" : "false",
             savedAt && offeredTags.count && !tagFinished ? "true" : "false",
#ifdef MIMO_POCKET_HEADLESS
             wifiReady ? "true" : "false",
#else
             syncStartedAt ? "true" : "false",
#endif
#ifdef MIMO_POCKET_ROUND
             micReady && !recording && !restarting && storage && hasRecordingSpace(total, used) ? "true" : "false",
#endif
             deviceBattery.percent, deviceBattery.present ? "true" : "false",
             deviceBattery.charging ? "true" : "false", deviceBattery.usb ? "true" : "false",
             deviceBattery.available ? "true" : "false", deviceBattery.full ? "true" : "false");
    body = String(numbers) + fault + "\"}";
  }
  json(200, body);
}

int beginRecording(int64_t epoch, String &message) {
  int code = 201;
  RecorderLock lock;
#ifdef MIMO_POCKET_ROUND
  if (savedAt && offeredTags.count) { message = "Bitte zuerst einen Tag wählen."; return 409; }
  if (roundOffRequested) { message = "Das Gerät schaltet sich aus."; return 409; }
#endif
  if (recording || restarting) { code = 409; message = "Das Gerät ist beschäftigt."; }
#ifdef MIMO_POCKET_ROUND
  else if (!storage) { code = 503; message = fault.length() ? fault : String(noCard); }
#else
  else if (!storage) { code = 503; message = "Der ausgewählte Speicher ist nicht verfügbar."; }
#endif
  else if (!micReady) { code = 503; message = "Das integrierte Mikrofon ist nicht erreichbar."; }
  else {
    const uint64_t total = totalStorage();
    const uint64_t used = usedStorage();
    if (!hasRecordingSpace(total, used)) {
#ifdef MIMO_POCKET_ROUND
      code = total ? 507 : 503;
      message = total ? fullCard : badCard;
#else
      code = 507;
      message = "Der Speicher ist voll.";
#endif
    } else {
      char id[20];
      snprintf(id, sizeof(id), "%010llu-%08lx", static_cast<unsigned long long>(epoch),
               static_cast<unsigned long>(esp_random()));
      pendingPath = clipPath(id, ".part");
      if (storage->exists(pendingPath) || storage->exists(clipPath(id, ".wav"))) {
        code = 409;
        message = "Dateiname belegt. Starte die Aufnahme erneut.";
      } else {
        if (playback) finishPlayback();
#if defined(MIMO_POCKET_HEADLESS) || defined(MIMO_POCKET_ROUND)
        // Speaker and microphone share I2S. Finish the cue before sampling.
        signalTone(PocketTone::start);
#endif
        if (!startAudio(true)) {
          i2s.end();
          code = 503;
          message = "Das Mikrofon ließ sich nicht starten. Prüfe Anschluss und Einstellungen.";
        } else {
          recording = storage->open(pendingPath, FILE_WRITE);
          if (!recording || !writeWavHeader(recording, 0)) {
            if (recording) recording.close();
            storage->remove(pendingPath);
            i2s.end();
            code = 507;
            message = "Die Aufnahmedatei konnte nicht angelegt werden.";
          } else {
            audioBytes = sinceSync = peak = 0;
#ifdef MIMO_POCKET_ROUND
            waveform = {};
#endif
            savedAt = 0;
            recordingLimit = min<uint64_t>(maxAudioBytes, total - used - reserveBytes - 512);
            fault = "";
          }
        }
      }
    }
  }
  if (code == 201) {
    devicePage = DisplayPage::Ready;
#ifdef MIMO_POCKET_ROUND
    noteDeviceActivity();
#endif
  }
  return code;
}

void setClockFromWeb() {
  if (!allowRequest(true)) return;
  int64_t epoch;
  if (!parseNumber(server.arg("epoch"), 1577836800, 4102444799, epoch)) {
    error(400, "Datum und Uhrzeit konnten nicht übernommen werden.");
    return;
  }
  const bool dedicatedRtc = updateDeviceClock(static_cast<time_t>(epoch));
  json(200, dedicatedRtc ? "{\"rtc\":true}" : "{\"rtc\":false}");
}

void startRecording() {
  if (!allowRequest(true)) return;
  int64_t supplied;
  if (parseNumber(server.arg("epoch"), 1577836800, 4102444799, supplied)) {
    const time_t delta = time(nullptr) - supplied;
    if (delta < -2 || delta > 2) updateDeviceClock(static_cast<time_t>(supplied));
  }
  const time_t epoch = time(nullptr);
  String message;
  const int code = beginRecording(validDeviceTime(epoch) ? epoch : 0, message);
  if (code != 201) error(code, message);
  else json(201, "{}");
}

void stopRecording() {
  if (!allowRequest(true)) return;
  String message;
  {
    RecorderLock lock;
    if (recording) {
      if (!finishRecording(true)) message = fault;
#ifdef MIMO_POCKET_HEADLESS
      else signalTone(PocketTone::saved);
#endif
    }
#ifdef MIMO_POCKET_ROUND
    else if (!roundOffRequested) {
      message = fault.length() ? fault : String("Keine laufende Aufnahme.");
    }
#endif
  }
  if (message.length()) error(500, message);
  else {
    json(200, "{}");
#ifdef MIMO_POCKET_ROUND
    // Allow the stop response to reach the browser before leaving Sync.
    if (roundOffRequested) delay(100);
#endif
  }
}

bool requireIdleStorage() {
  bool busy;
  bool tagging;
  {
    RecorderLock lock;
    busy = recording || restarting;
    tagging = savedAt && offeredTags.count && !tagFinished;
  }
  if (busy) error(409, "Beende zuerst die laufende Aufnahme.");
  else if (tagging) error(409, "Warte auf die Tag-Auswahl am Rekorder.");
  else if (!storage) error(503, "Der ausgewählte Speicher ist nicht verfügbar.");
  return !busy && !tagging && storage;
}

void listRecordings() {
  if (!allowRequest() || !requireIdleStorage()) return;
  File dir = storage->open(folder);
  if (!dir || !dir.isDirectory()) {
    error(500, "Der Aufnahmeordner konnte nicht geöffnet werden.");
    return;
  }
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", "");
  server.sendContent("[");
  String batch;
  bool first = true;
  for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (entry.isDirectory() || entry.size() <= headerSize) continue;
    const String id = entryId(entry, ".wav");
    if (!id.length()) continue;
    if (!first) batch += ',';
    first = false;
    const String tag = readClipTag(id);
    batch += "{\"id\":\"" + id + "\",\"ms\":" + String((entry.size() - headerSize) / 32);
    batch += ",\"sequence\":" + String(clipOrder(id));
    if (tag.length()) batch += ",\"tag\":\"" + tag + "\"";
    batch += '}';
    if (batch.length() >= 1024) {
      server.sendContent(batch);
      batch = "";
      if (!server.client().connected()) return;
    }
  }
  server.sendContent(batch + "]");
  server.sendContent("");
}

bool readRange(const String &range, uint32_t size, uint32_t &start, uint32_t &end) {
  if (!range.startsWith("bytes=") || range.indexOf(',') >= 0) return false;
  const int dash = range.indexOf('-', 6);
  if (dash < 6) return false;
  int64_t number;
  if (dash == 6) {
    if (!parseNumber(range.substring(7), 1, UINT32_MAX, number)) return false;
    start = number >= size ? 0 : size - number;
    return true;
  }
  if (!parseNumber(range.substring(6, dash), 0, size - 1, number)) return false;
  start = number;
  if (dash + 1 == range.length()) return true;
  if (!parseNumber(range.substring(dash + 1), start, UINT32_MAX, number)) return false;
  end = min<uint32_t>(end, number);
  return true;
}

void sendAudio() {
  if (!allowRequest() || !requireIdleStorage()) return;
  const String id = server.arg("id");
  if (!validId(id)) { error(400, "Ungültige Aufnahme-ID."); return; }
  File clip = storage->open(clipPath(id, ".wav"));
  const uint32_t audioSize = wavAudioSize(clip, !useSd);
  if (!audioSize) { error(404, "Aufnahme nicht gefunden."); return; }
  const uint32_t size = headerSize + audioSize;
  uint32_t start = 0;
  uint32_t end = size - 1;
  const String range = server.header("Range");
  if (range.length() && !readRange(range, size, start, end)) {
    server.sendHeader("Content-Range", "bytes */" + String(size));
    error(416, "Ungültiger Wiedergabebereich.");
    return;
  }
  // Short playback ranges leave time for other requests on the single HTTP server.
  if (range.length() && !server.hasArg("download")) end = start + min<uint32_t>(end - start, 256 * 1024 - 1);
  if (!clip.seek(max<uint32_t>(start, headerSize))) { error(500, "Datei konnte nicht gelesen werden."); return; }

  server.sendHeader("Accept-Ranges", "bytes");
  server.sendHeader("Cache-Control", "no-store");
  if (range.length()) {
    server.sendHeader("Content-Range", "bytes " + String(start) + "-" + String(end) + "/" + String(size));
  }
  if (server.hasArg("download")) {
    server.sendHeader("Content-Disposition", "attachment; filename=\"mimo-pocket-" + id + ".wav\"");
  }
  uint32_t remaining = end - start + 1;
  server.setContentLength(remaining);
  server.send(range.length() ? 206 : 200, "audio/wav", "");
  if (server.method() == HTTP_HEAD) return;
  noteDeviceActivity(false);

  auto client = server.client();
  if (start < headerSize) {
    uint8_t header[headerSize];
    fillWavHeader(header, audioSize);
    const size_t count = min<uint32_t>(remaining, headerSize - start);
    if (client.write(header + start, count) != count) return;
    remaining -= count;
  }
  uint8_t buffer[2048];
  while (remaining && client.connected()) {
    const size_t count = clip.read(buffer, min<uint32_t>(remaining, sizeof(buffer)));
    if (!count || client.write(buffer, count) != count) break;
    remaining -= count;
    delay(1);
  }
  noteDeviceActivity(false);
}

int removeClip(const String &id) {
  RecorderLock lock;
  if (!validId(id)) return 400;
  if (recording || playback || restarting) return 409;
  if (!storage) return 503;
  const String path = clipPath(id, ".wav");
  if (!storage->exists(path)) return 404;
  if (!storage->remove(path)) return 500;
  storage->remove(clipPath(id, ".tag"));
  storage->remove(clipPath(id, ".ord"));
#ifdef MIMO_POCKET_ROUND
  if (fault == fullCard && hasRecordingSpace(totalStorage(), usedStorage())) fault = "";
#endif
  ++libraryRevision;
  return 200;
}

void deleteAudio() {
  if (!allowRequest(true) || !requireIdleStorage()) return;
  if (server.hasArg("device")) {
    char id[13];
    snprintf(id, sizeof(id), "%012llx", static_cast<unsigned long long>(ESP.getEfuseMac() & UINT64_C(0xffffffffffff)));
    if (server.arg("device") != id || server.arg("rev") != String(libraryRevision) ||
        server.arg("sd") != (useSd ? "1" : "0")) {
      error(409,"Gerät oder Aufnahmeliste geändert.");
      return;
    }
  }
  const int code = removeClip(server.arg("id"));
  switch (code) {
    case 200: json(200, "{}"); break;
    case 400: error(400, "Ungültige Aufnahme-ID."); break;
    case 404: error(404, "Aufnahme nicht gefunden."); break;
    case 409: error(409, "Beende zuerst die Aufnahme oder Wiedergabe."); break;
    case 503: error(503, "Der Speicher ist nicht verfügbar."); break;
    default: error(500, "Aufnahme konnte nicht gelöscht werden."); break;
  }
}

void getSettings() {
  if (!allowRequest()) return;
  json(200, useSd ? "{\"useSd\":1}" : "{\"useSd\":0}");
}

void saveSettings() {
  if (!allowRequest(true)) return;
#ifdef MIMO_POCKET_ROUND
  // Older clients may still send a storage selection. Never persist it.
  if (server.arg("useSd") != "1") {
    error(400, "Mimo Pocket benötigt eine microSD-Karte.");
    return;
  }
  json(200, "{\"useSd\":1}");
#else
  bool busy;
  {
    RecorderLock lock;
    busy = recording || playback || restarting;
  }
  if (busy) { error(409, "Beende zuerst die Aufnahme oder Wiedergabe."); return; }
  int64_t next;
  if (!parseNumber(server.arg("useSd"), 0, 1, next)) {
    error(400, "Wähle einen Speicherort aus.");
    return;
  }
  if (prefs.putBool("useSd", next != 0) != sizeof(bool)) {
    error(500, "Einstellungen konnten nicht gespeichert werden.");
    return;
  }
  restarting = true;
  restartAt = millis();
  json(200, "{}");
#endif
}

void sendOutputSettings() {
  json(200,
#ifdef MIMO_POCKET_HEADLESS
      "{\"headless\":true,\"brightness\":" +
#elif defined(MIMO_POCKET_ROUND)
      "{\"round\":true,\"release\":" + String(MIMO_RELEASE) + ",\"brightness\":" +
#else
      "{\"brightness\":" +
#endif
      String(outputSettings.brightness) +
      ",\"volume\":" + String(outputSettings.volume) +
      ",\"batteryStandby\":" + String(outputSettings.batteryStandby) + "}");
}

void getOutputSettings() {
  if (allowRequest()) sendOutputSettings();
}

#if defined(MIMO_POCKET_HEADLESS) || defined(MIMO_POCKET_ROUND)
void previewVolume() {
  if (!allowRequest(true)) return;
  int64_t level = 0;
  if (!parseNumber(server.arg("volume"), 0, 100, level)) {
    error(400, "Ungültige Lautstärke.");
    return;
  }
  bool played = false;
  bool busy = false;
  {
    RecorderLock lock;
    busy = restarting || recording || playback;
    if (!busy && level) played = signalTone(PocketTone::start, uint8_t(level));
  }
  if (busy) error(409, "Testton erst nach Aufnahme oder Wiedergabe möglich.");
  else if (level && !played) error(500, "Der Lautsprecher konnte nicht gestartet werden.");
  else json(200, played ? "{\"played\":true}" : "{\"played\":false}");
}
#endif

void saveOutputSettings() {
  if (!allowRequest(true)) return;
  if (restarting) { error(409, "Mimo Pocket startet gerade neu."); return; }
  int64_t brightness = outputSettings.brightness;
  int64_t volume = outputSettings.volume;
  int64_t standby = outputSettings.batteryStandby;
  const bool changeStandby = server.hasArg("batteryStandby");
  const bool changeBrightness = server.hasArg("brightness");
  const bool changeVolume = server.hasArg("volume");
  if ((!changeBrightness && !changeVolume && !changeStandby) ||
      (changeBrightness && !parseNumber(server.arg("brightness"), minBrightness, 100, brightness)) ||
      (changeVolume && !parseNumber(server.arg("volume"), 0, 100, volume)) ||
      (changeStandby && !parseNumber(server.arg("batteryStandby"), 0, 1, standby))) {
    error(400, "Helligkeit und Lautstärke liegen außerhalb des Einstellbereichs.");
    return;
  }
  if (!setOutputSettings({static_cast<uint8_t>(brightness), static_cast<uint8_t>(volume), static_cast<uint8_t>(standby)})) {
    error(500, "Die Einstellungen konnten nicht übernommen werden.");
    return;
  }
  outputMessage = "";
  sendOutputSettings();
}

bool validWebUsername(const String &username) {
  if (!username.length() || username.length() > 32) return false;
  for (char c : username) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
  }
  return true;
}

bool validWebPassword(const String &password) {
  if (password.length() < 8 || password.length() > 64) return false;
  for (unsigned char c : password) {
    if (c < 32 || c > 126) return false;
  }
  return true;
}

void loadWebLogin() {
  WebLogin saved;
  if (prefs.getBytesLength(webLoginKey) == sizeof(saved) &&
      prefs.getBytes(webLoginKey, &saved, sizeof(saved)) == sizeof(saved) &&
      !saved.username[32] && !saved.password[64] &&
      validWebUsername(saved.username) && validWebPassword(saved.password)) webLogin = saved;
}

void sendWebLogin() {
  json(200, "{\"enabled\":" + String(webLogin.username[0] ? "true" : "false") +
      ",\"username\":\"" + webLogin.username + "\"}");
}

void getWebLogin() {
  if (allowRequest()) sendWebLogin();
}

void saveWebLogin() {
  if (!allowRequest(true)) return;
  if (restarting) { error(409, "Mimo Pocket startet gerade neu."); return; }
  const String enabled = server.arg("enabled");
  WebLogin next;
  if (enabled == "1") {
    const String username = server.arg("username");
    const String password = server.arg("password");
    if (!validWebUsername(username) || !validWebPassword(password)) {
      error(400, "Prüfe Benutzername und Passwort.");
      return;
    }
    username.toCharArray(next.username, sizeof(next.username));
    password.toCharArray(next.password, sizeof(next.password));
  } else if (enabled != "0") {
    error(400, "Wähle aus, ob die Anmeldung aktiv sein soll.");
    return;
  }
  if (prefs.putBytes(webLoginKey, &next, sizeof(next)) != sizeof(next)) {
    error(500, "Die Anmeldung konnte nicht gespeichert werden.");
    return;
  }
  webLogin = next;
  sendWebLogin();
}

void getNetworkSettings() {
  if (!allowRequest()) return;
  const String address = homeWiFi.connected() ? homeWiFi.address().toString() : String();
  const String hostname = homeWiFi.named() ? homeWiFi.host() + ".local" : String();
  json(200, "{\"state\":\"" + String(homeWiFi.state()) +
      "\",\"setup\":" + (onDeviceNetwork() ? "true" : "false") +
      ",\"saved\":" + (homeWiFi.configured() ? "true" : "false") +
      ",\"ip\":\"" + address + "\",\"hostname\":\"" + hostname +
      "\",\"message\":\"" + homeWiFi.message() + "\"}");
}

bool allowNetworkChange() {
  if (!allowRequest(true)) return false;
  if (!onDeviceNetwork()) {
    error(403, "Verbinde dich zur Einrichtung mit dem Geräte-WLAN.");
    return false;
  }
  bool busy;
  {
    RecorderLock lock;
    busy = recording || restarting;
  }
  if (busy || homeWiFi.changing()) {
    error(409, "Mimo Pocket ist gerade beschäftigt.");
    return false;
  }
  return true;
}

void saveNetworkSettings() {
  if (!allowNetworkChange()) return;
  if (!homeWiFi.configure(server.arg("ssid"), server.arg("password"))) {
    error(400, "Prüfe WLAN-Name und Passwort. Das Passwort muss 8 bis 63 Zeichen oder 64 Hex-Zeichen enthalten.");
    return;
  }
  json(202, "{}");
}

void removeNetworkSettings() {
  if (!allowNetworkChange()) return;
  if (!homeWiFi.forget()) {
    error(500, "Die WLAN-Einstellungen konnten nicht entfernt werden.");
    return;
  }
  json(200, "{}");
}

void loadDeviceTags() {
  DeviceTags saved;
  if (prefs.getBytesLength(tagsKey) != sizeof(saved) ||
      prefs.getBytes(tagsKey, &saved, sizeof(saved)) != sizeof(saved) || saved.count > maxDeviceTags) return;
  for (uint8_t index = 0; index < saved.count; ++index) {
    if (saved.names[index][maxTagBytes] || !validTag(saved.names[index])) return;
  }
  deviceTags = saved;
}

void sendDeviceTags() {
  String body = "[";
  for (uint8_t index = 0; index < deviceTags.count; ++index) {
    if (index) body += ',';
    body += String('"') + deviceTags.names[index] + '"';
  }
  json(200, body + ']');
}

void getDeviceTags() {
  if (allowRequest()) sendDeviceTags();
}

void saveDeviceTags() {
  if (!allowRequest(true)) return;
#ifdef MIMO_POCKET_HEADLESS
  error(409,"Kein Tag-Menü auf diesem Modell.");
  return;
#endif
  DeviceTags next;
  for (size_t index = 0; index < maxDeviceTags; ++index) {
    String name = server.arg("tag" + String(index));
    name.trim();
    if (!name.length()) continue;
    if (!validTag(name)) {
      error(400, "Tags brauchen 1 bis 16 Zeichen aus Buchstaben, Ziffern, Leerzeichen, Bindestrich oder Unterstrich.");
      return;
    }
    for (uint8_t previous = 0; previous < next.count; ++previous) {
      if (name.equalsIgnoreCase(next.names[previous])) {
        error(400, "Jeder Tag darf nur einmal vorkommen.");
        return;
      }
    }
    name.toCharArray(next.names[next.count++], maxTagBytes + 1);
  }
  if (!server.hasArg("tag0") || prefs.putBytes(tagsKey, &next, sizeof(next)) != sizeof(next)) {
    error(500, "Tags konnten nicht gespeichert werden.");
    return;
  }
  {
    RecorderLock lock;
    deviceTags = next;
  }
  sendDeviceTags();
}

#ifdef MIMO_POCKET_ROUND
#include "RoundUpdate.h"
#endif

void setupRoutes() {
#ifdef MIMO_POCKET_ROUND
  server.on("/api/firmware", HTTP_POST, finishUpdate, receiveUpdate);
#endif
  const char *headers[] = {"Range", "X-Mimo-Pocket-Request"};
  server.collectHeaders(headers, 2);
  server.on("/", HTTP_GET, [] {
    if (!allowRequest()) return;
    noteDeviceActivity(false);
    server.sendHeader("Content-Encoding", "gzip");
    server.sendHeader("Cache-Control", "no-cache");
    server.send_P(200, "text/html; charset=utf-8", reinterpret_cast<const char *>(webPage), sizeof(webPage));
  });
  server.on("/api/status", HTTP_GET, status);
  server.on("/api/clock", HTTP_POST, setClockFromWeb);
  server.on("/api/device-tags", HTTP_GET, getDeviceTags);
  server.on("/api/device-tags", HTTP_POST, saveDeviceTags);
  server.on("/api/web-login", HTTP_GET, getWebLogin);
  server.on("/api/web-login", HTTP_POST, saveWebLogin);
  server.on("/api/network", HTTP_GET, getNetworkSettings);
  server.on("/api/network", HTTP_POST, saveNetworkSettings);
  server.on("/api/network", HTTP_DELETE, removeNetworkSettings);
  server.on("/api/output", HTTP_GET, getOutputSettings);
  server.on("/api/output", HTTP_POST, saveOutputSettings);
#if defined(MIMO_POCKET_HEADLESS) || defined(MIMO_POCKET_ROUND)
  server.on("/api/output/test", HTTP_POST, previewVolume);
#endif
  server.on("/api/settings", HTTP_GET, getSettings);
  server.on("/api/settings", HTTP_POST, saveSettings);
  server.on("/api/recordings", HTTP_GET, listRecordings);
  server.on("/api/start", HTTP_POST, startRecording);
  server.on("/api/stop", HTTP_POST, stopRecording);
  server.on("/api/audio", HTTP_GET, sendAudio);
  server.on("/api/audio", HTTP_HEAD, sendAudio);
  server.on("/api/audio", HTTP_DELETE, deleteAudio);
  server.onNotFound([] { if (allowRequest()) error(404, "Seite nicht gefunden."); });
}

void mountStorage() {
#ifdef MIMO_POCKET_ROUND
  // CLK/CMD/D0 on the 1.46C. One-bit bus, no formatting on mount failure.
  sdReady = SD_MMC.setPins(sdClock, sdCommand, sdData) &&
            SD_MMC.begin("/sdcard", true, false, SDMMC_FREQ_DEFAULT);
  if (!sdReady || SD_MMC.cardType() == CARD_NONE) { fault = noCard; return; }
  const uint64_t capacity = SD_MMC.totalBytes();
  if (!capacity) { fault = badCard; return; }
  if (!SD_MMC.exists(folder) && !SD_MMC.mkdir(folder)) {
    fault = hasRecordingSpace(capacity, SD_MMC.usedBytes()) ? noFolder : fullCard;
    return;
  }
  File dir = SD_MMC.open(folder);
  if (!dir || !dir.isDirectory()) { fault = noFolder; return; }
  dir.close();
  storage = &SD_MMC;
  recoverClips();
  if (!fault.length() && !hasRecordingSpace(capacity, SD_MMC.usedBytes())) fault = fullCard;
#else
  // Only initialize an erased partition. Existing filesystems are never formatted.
  flashReady = LittleFS.begin(false);
  if (!flashReady && !prefs.getBool("flashInit")) {
    const esp_partition_t *partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "spiffs");
    uint8_t block[256];
    bool blank = partition != nullptr;
    for (size_t offset = 0; blank && offset < partition->size; offset += sizeof(block)) {
      blank = esp_partition_read(partition, offset, block, sizeof(block)) == ESP_OK;
      for (size_t i = 0; blank && i < sizeof(block); ++i) blank = block[i] == 0xff;
    }
    if (blank) flashReady = LittleFS.begin(true);
  }
  if (flashReady) prefs.putBool("flashInit", true);

  if (useSd) {
    sdReady = SD_MMC.setPins(sdClock, sdCommand, sdData) && SD_MMC.begin("/sdcard", true);
    if (sdReady) storage = &SD_MMC;
  } else if (flashReady) {
    storage = &LittleFS;
  }

  if (storage && !storage->exists(folder) && !storage->mkdir(folder)) storage = nullptr;
  if (storage) recoverClips();
  else if (useSd) fault = "microSD nicht verfügbar. Prüfe Karte und Anschlüsse.";
  else fault = "Interner Speicher konnte nicht eingebunden werden.";
#endif
}

void printAccessPoint() {
  if (!accessPassword.length()) return;
  Serial.printf("Display: %s\n", deviceDisplayDriver());
  Serial.printf("Touch: %s\n", deviceTouchAvailable() ? "bereit" : "nicht erkannt");
  Serial.printf("\nMimo Pocket\nWLAN: %s\nPasswort: %s\nBrowser: http://192.168.4.1\n",
                accessPoint.c_str(), accessPassword.c_str());
}

void prepareAccessPoint() {
  String password = prefs.getString("wifiKey");
  if (password.length() != 16) {
    char key[17];
    snprintf(key, sizeof(key), "%08lx%08lx", static_cast<unsigned long>(esp_random()),
             static_cast<unsigned long>(esp_random()));
    password = key;
    if (prefs.putString("wifiKey", password) != password.length()) {
      Serial.println("WLAN-Passwort konnte nicht gespeichert werden.");
      return;
    }
  }
  snprintf(accessPointSuffix, sizeof(accessPointSuffix), "%04llX",
           static_cast<unsigned long long>((ESP.getEfuseMac() >> 32) & 0xffff));
  accessPoint = String("Mimo-Pocket-") + accessPointSuffix;
  accessPassword = password;
}

void startAccessPoint() {
  WiFi.persistent(false);
  if (!WiFi.mode(WIFI_AP_STA) || !WiFi.softAP(accessPoint.c_str(), accessPassword.c_str(), 1, false, 3)) {
    WiFi.mode(WIFI_OFF);
    Serial.println("WLAN konnte nicht gestartet werden.");
    return;
  }
  server.begin();
  wifiReady = true;
  homeWiFi.begin(prefs, accessPointSuffix);
  printAccessPoint();
}

bool stopWiFi() {
  if (wifiReady) {
#ifdef MIMO_POCKET_ROUND
    roundBatteryLoadChanged();
#endif
    homeWiFi.suspend();
    server.stop();
    wifiReady = false;
  }
  return WiFi.mode(WIFI_OFF);
}

bool batteryPowered() {
  return deviceBattery.available && deviceBattery.present && !deviceBattery.usb;
}

void updateWiFiPower(uint32_t now, bool busy = false) {
  static uint32_t lastStart = 0;
  static bool tried = false;
#ifdef MIMO_POCKET_HEADLESS
  if (!pocket.wantsRadio(now, busy)) {
#elif defined(MIMO_POCKET_ROUND)
  if (!syncStartedAt) {
#else
  if (batteryPowered() && !syncStartedAt) {
#endif
    tried = false;
    if (wifiReady) stopWiFi();
    return;
  }
  if (wifiReady || !accessPassword.length() || (tried && now - lastStart < wifiRetryMs)) return;
  tried = true;
  lastStart = now;
  startAccessPoint();
}
#ifdef MIMO_POCKET_HEADLESS
void openPocketWindow() {
  pocket.renew(millis());
  updateWiFiPower(millis());
  RecorderLock lock;
  if (recording || playback) return;
  if (storage && micReady && !fault.length() && wifiReady) signalTone(PocketTone::ready);
  else if (!fault.length()) signalTone(PocketTone::error);  // Other faults are announced in loop().
}

void shutDownPocket(bool manual) {
  if (digitalRead(recordButtonPin) == LOW) return;
  {
    RecorderLock lock;
    if (recording && (!manual || !finishRecording(false))) {
      if (manual) signalTone(PocketTone::error);
      return;
    }
    if (playback) finishPlayback();
    renewAfterAudio = false;
    signalTone(PocketTone::shutdown);
  }
  stopWiFi();
  pocket.parked = true;
  Serial.println("Pocket: WLAN aus, Abschaltung angefordert.");
}

void pollPowerKey() {
  static uint32_t last = 0;
  static bool startup = true;
  const uint32_t now = millis();
  if (now - last < 80) return;
  last = now;
  const PowerKey key = powerKeyEvent(false);
  if (startup && now < 1800) return;  // Ignore the key that turned the PMIC on.
  startup = false;
  if (restarting || key == PowerKey::None) return;
  if (key == PowerKey::Long) {
    if (!pocket.parked) shutDownPocket(true);
  } else {
    openPocketWindow();
  }
}
#endif

void toggleDeviceRecording() {
  {
    RecorderLock lock;
#ifdef MIMO_POCKET_ROUND
    if (roundOffRequested || (savedAt && offeredTags.count)) return;
#endif
    if (recording) {
#ifdef MIMO_POCKET_HEADLESS
      const bool saved=finishRecording(false);
      if (saved) signalTone(PocketTone::saved);
#else
      finishRecording(true);
#endif
      return;
    }
  }
#ifdef MIMO_POCKET_HEADLESS
  {
    RecorderLock lock;
    fault = "";
  }
#endif
#ifdef MIMO_POCKET_ROUND
  // Local recording leaves Sync. Keep a browser recording reachable in
  // its explicitly opened Sync session until the user can stop it.
  devicePage = DisplayPage::Ready;
  syncStartedAt = 0;
  updateWiFiPower(millis());
#endif
  const time_t epoch = time(nullptr);
  String message;
  if (beginRecording(validDeviceTime(epoch) ? epoch : 0, message) == 201) {
    devicePage = DisplayPage::Ready;
  } else {
    RecorderLock lock;
    fault = message;
  }
}

void handleRecordButton() {
  static bool lastRead = HIGH;
  static bool stable = HIGH;
  static bool pressed = false;
  static uint32_t changedAt = 0;
  const bool reading = digitalRead(recordButtonPin);
  const uint32_t now = millis();
  if (reading != lastRead) {
    lastRead = reading;
    changedAt = now;
  }
  if (now - changedAt < buttonDebounceMs) return;
  if (ignoreBootUntilRelease) {
    if (reading == HIGH) {
      ignoreBootUntilRelease = false;
      stable = HIGH;
      pressed = false;
    }
    return;
  }
  if (reading == stable) return;
  stable = reading;
  if (stable == LOW) {
#ifdef MIMO_POCKET_HEADLESS
    pressed = true;
#else
    pressed = !displaySleeping;
    if (displaySleeping) {
      RecorderLock lock;
      if (!recording && !playback) {
#ifdef MIMO_POCKET_ROUND
        syncStartedAt = 0;
#endif
        devicePage = DisplayPage::Ready;
        savedAt = 0;
      }
      displayedPage = DisplayPage::Starting;
    }
#endif
    noteDeviceActivity();
    return;
  }
  if (!pressed || restarting) return;
  pressed = false;
  toggleDeviceRecording();
}

size_t clipPageCount() {
  return (deviceClips.size() + clipsPerPage - 1) / clipsPerPage;
}

void refreshDeviceClips(uint32_t revision) {
  deviceClips.clear();
  if (storage) {
    File dir = storage->open(folder);
    for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      if (entry.isDirectory() || entry.size() <= headerSize) continue;
      const String id = entryId(entry, ".wav");
      if (!id.length()) continue;
      DeviceClip clip;
      id.toCharArray(clip.id, sizeof(clip.id));
      clip.ms = (entry.size() - headerSize) / 32;
      clip.sequence = clipOrder(id);
      deviceClips.push_back(clip);
    }
    // Legacy files without a clock have no exact timestamp. Preserve reverse directory
    // order for those batches instead of comparing their random ID suffixes.
    std::reverse(deviceClips.begin(), deviceClips.end());
    const bool dated = std::none_of(deviceClips.begin(), deviceClips.end(), [](const DeviceClip &c) {
      return !c.sequence && !strncmp(c.id, "0000000000", 10);
    });
    std::stable_sort(deviceClips.begin(), deviceClips.end(), [dated](const DeviceClip &a, const DeviceClip &b) {
      if (a.sequence != b.sequence) return a.sequence > b.sequence;
      return dated && !a.sequence && strncmp(a.id, b.id, 10) > 0;
    });
  }
  clipPage = clipPageCount() ? min(clipPage, clipPageCount() - 1) : 0;
  cachedClipsRevision = revision;
  displayDirty = true;
}

void adjustOutput(DeviceAction action) {
  OutputSettings next = outputSettings;
  switch (action) {
    case DeviceAction::Dim:
      next.brightness = max<int>(minBrightness, next.brightness - 10);
      break;
    case DeviceAction::Brighten:
      next.brightness = min<int>(100, next.brightness + 10);
      break;
    case DeviceAction::Quieter:
      next.volume = max<int>(0, next.volume - 10);
      break;
    case DeviceAction::Louder:
      next.volume = min<int>(100, next.volume + 10);
      break;
    default:
      return;
  }
  outputMessage = setOutputSettings(next) ? "" : "Speichern fehlgeschlagen";
}

#ifndef MIMO_POCKET_HEADLESS
void handleDeviceInput() {
  if (restarting) return;
  size_t row = 0;
  const DeviceAction action = readDeviceAction(displayedPage, row, displaySleeping);
  if (action == DeviceAction::Tag) {
    RecorderLock lock;
    if (!savedAt || tagFinished || !tagShownAt || millis() - tagShownAt >= tagSelectionMs ||
        row > maxDeviceTags) return;
#ifdef MIMO_POCKET_ROUND
    if (row == maxDeviceTags) {
      roundOffRequested = true;
      return;
    }
#endif
    if (row >= offeredTags.count) return;
    if (saveClipTag(savedClipId, offeredTags.names[row])) {
      tagFinished = true;
#ifdef MIMO_POCKET_ROUND
      roundOffRequested = true;
#endif
      ++libraryRevision;
    } else {
      fault = "Tag konnte nicht gespeichert werden.";
      savedAt = 0;
      displayDirty = true;
    }
    return;
  }
#ifdef MIMO_POCKET_ROUND
  // Ignore a stale release from the recording face after a remote stop.
  {
    RecorderLock lock;
    if (savedAt && offeredTags.count) return;
  }
#endif
  if (action != DeviceAction::None) {
    noteDeviceActivity();
    RecorderLock lock;
    savedAt = 0;
  }
  switch (action) {
    case DeviceAction::None:
    case DeviceAction::Tag:
      return;
#ifdef MIMO_POCKET_ROUND
    case DeviceAction::Wake:
      if (displayedPage == DisplayPage::Network || displayedPage == DisplayPage::ConfirmDelete)
        devicePage = DisplayPage::Ready;
      return;
    case DeviceAction::Record: toggleDeviceRecording(); return;
#endif
    case DeviceAction::Menu:
#ifdef MIMO_POCKET_ROUND
      syncStartedAt = 0;
#endif
      devicePage = DisplayPage::Menu;
      break;
    case DeviceAction::Network:
#ifndef MIMO_POCKET_ROUND
      devicePage = DisplayPage::Network;
#endif
      break;
    case DeviceAction::Clips:
      devicePage = DisplayPage::Clips;
      clipPage = 0;
      break;
    case DeviceAction::Sync:
      syncStartedAt = millis();
      devicePage = DisplayPage::Sync;
      break;
    case DeviceAction::Settings:
      devicePage = DisplayPage::Settings;
      outputMessage = "";
      break;
    case DeviceAction::Dim:
    case DeviceAction::Brighten:
    case DeviceAction::Quieter:
    case DeviceAction::Louder:
      adjustOutput(action);
      break;
    case DeviceAction::Back:
      if (displayedPage == DisplayPage::Sync) syncStartedAt = 0;
      devicePage = displayedPage == DisplayPage::ConfirmDelete ? DisplayPage::Clips :
          displayedPage == DisplayPage::Menu ? DisplayPage::Ready : DisplayPage::Menu;
      break;
    case DeviceAction::Earlier:
      if (clipPage) --clipPage;
      break;
    case DeviceAction::Later:
      if (clipPage + 1 < clipPageCount()) ++clipPage;
      break;
    case DeviceAction::Play: {
      const size_t index = clipPage * clipsPerPage + row;
      if (index < deviceClips.size()) beginPlayback(deviceClips[index]);
      break;
    }
    case DeviceAction::ConfirmDelete: {
      const size_t index = clipPage * clipsPerPage + row;
      if (index < deviceClips.size()) {
        clipToDelete = deviceClips[index];
        devicePage = DisplayPage::ConfirmDelete;
      }
      break;
    }
    case DeviceAction::Delete:
      playbackMessage = removeClip(clipToDelete.id) == 200 ? "" : "Loeschen fehlgeschlagen";
      devicePage = DisplayPage::Clips;
      break;
    case DeviceAction::Stop: {
      RecorderLock lock;
      if (playback) finishPlayback();
      break;
    }
  }
  displayDirty = true;
}

void updateDeviceDisplay() {
  static uint32_t refreshedAt = 0;
  static uint32_t batteryAt = 0;
  static const char *displayedMessage = "";
  static IPAddress displayedAddress;
  static bool displayedName = false;
  static bool displayedWiFi = false;
  const uint32_t now = millis();
  if (bootFrame < 18) {
    if (now - bootAnimationAt >= 39) {
      showDeviceBootFrame(bootFrame++);
      bootAnimationAt = now;
    }
    return;
  }
#ifdef MIMO_POCKET_ROUND
  if (now - refreshedAt < (displayDimmed ? 96 : 32)) return;
#else
  if (now - refreshedAt < (displayDimmed ? 160 : 65)) return;
#endif
  refreshedAt = now;
  bool batteryChanged = false;
  if (now - batteryAt >= 900) {
    batteryAt = now;
    const BatteryStatus next = readDeviceBattery();
#ifdef MIMO_POCKET_ROUND
    // Wake once on attachment, without keeping the screen or Wi-Fi on.
    if (next.usb && !deviceBattery.usb) noteDeviceActivity();
#endif
    batteryChanged = next != deviceBattery;
    deviceBattery = next;
  }

#ifdef MIMO_POCKET_ROUND
  if (displaySleeping || displayDimmed) {
    RecorderLock lock;
    if (savedAt && offeredTags.count) noteDeviceActivity();
  }
#endif
  if (displaySleeping) return;
  DeviceView view;
  view.page = devicePage;
  view.brightness = outputSettings.brightness;
  view.volume = outputSettings.volume;
  if (view.page == DisplayPage::Settings) view.message = outputMessage;
  if (view.page == DisplayPage::ConfirmDelete) view.clips = &clipToDelete;
  uint32_t seconds = 0;
  uint32_t duration = 0;
  uint32_t tagSeconds = 0;
  uint32_t revision = 0;
#ifdef MIMO_POCKET_ROUND
  Waveform::Frame level;
#else
  uint16_t level = 0;
#endif
  {
    RecorderLock lock;
    revision = libraryRevision;
    if (recording) {
      view.page = DisplayPage::Recording;
      seconds = audioBytes / bytesPerSecond;
#ifdef MIMO_POCKET_ROUND
      level = waveform.snapshot();
#else
      level = peak;
#endif
    } else if (playback) {
      view.page = DisplayPage::Playing;
      view.message = outputMessage;
      view.clips = &playingClip;
      seconds = (playbackSize - playbackLeft) / bytesPerSecond;
      duration = 1 + (playbackSize - 1) / bytesPerSecond;
    } else if (view.page == DisplayPage::Clips) {
#ifdef MIMO_POCKET_ROUND
      view.message = storage ? playbackMessage : "microSD prüfen";
#else
      view.message = playbackMessage;
#endif
    } else if (view.page == DisplayPage::Ready) {
      if (!micReady || !storage || fault.length()) {
        view.page = DisplayPage::Fault;
#ifdef MIMO_POCKET_ROUND
        if (!micReady) view.message = "Mikrofon fehlt";
        else if (fault.startsWith("Tag konnte")) {
          view.message = "Tag fehlt";
          view.hint = "Memo gespeichert";
        } else if (fault == fullCard) {
          view.message = "microSD voll";
          view.hint = "Platz schaffen unter Aufnahmen";
        } else if (fault == noCard) {
          view.message = "microSD fehlt";
          view.hint = "Ausschalten und Karte prüfen";
        } else if (!storage || fault == badCard) {
          view.message = "microSD prüfen";
          view.hint = "FAT32-Karte erforderlich";
        } else if (fault.startsWith("Das Mikrofon") || fault.startsWith("Mikrofonsignal")) {
          view.message = "Mikrofonfehler";
        } else {
          view.message = "Aufnahmefehler";
          view.hint = "Schreibzugriff auf microSD prüfen";
        }
#else
        view.message = !micReady ? "Mikrofon fehlt" : !storage ? "Speicher fehlt" : "Aufnahmefehler";
#endif
      } else if (savedAt && offeredTags.count) {
        view.page = DisplayPage::TagMemo;
        view.tags = &offeredTags;
        if (!tagShownAt) {
          tagShownAt = now;
          if (displayDimmed) {
            setDeviceBrightness(outputSettings.brightness);
            displayDimmed = false;
          }
        }
        const uint32_t elapsed = now - tagShownAt;
        if (elapsed < tagSelectionMs) tagSeconds = (tagSelectionMs - elapsed + 999) / 1000;
      } else if (savedAt && now - savedAt < savedScreenMs) {
        view.page = DisplayPage::Saved;
      }
    }
  }
  if (view.page == DisplayPage::Clips) {
    if (cachedClipsRevision != revision) refreshDeviceClips(revision);
    const size_t first = clipPage * clipsPerPage;
    view.clipCount = min(clipsPerPage, deviceClips.size() - first);
    if (view.clipCount) view.clips = deviceClips.data() + first;
    view.pageIndex = clipPage;
    view.pageCount = clipPageCount();
  }

  const IPAddress homeAddress = homeWiFi.address();
  const bool named = homeWiFi.named();
  const bool networkPage = view.page == DisplayPage::Network || view.page == DisplayPage::Sync;
  if (displayDirty || view.page != displayedPage || view.message != displayedMessage ||
      (networkPage && (homeAddress != displayedAddress || named != displayedName || wifiReady != displayedWiFi))) {
    const String address = homeWiFi.connected() ? homeAddress.toString() : String();
    const String host = named ? homeWiFi.host() + ".local" : String();
    view.network = accessPoint.c_str();
    view.password = accessPassword.c_str();
    view.homeAddress = address.c_str();
    view.homeHost = host.c_str();
    view.wifiReady = wifiReady;
#ifdef MIMO_POCKET_ROUND
    // Read sidecars only for the visible rows, never for the whole library.
    String labels[clipsPerPage];
    if (view.page == DisplayPage::Clips && storage) {
      for (size_t i = 0; i < view.clipCount; ++i) {
        labels[i] = readClipTag(view.clips[i].id);
        view.clipTags[i] = labels[i].c_str();
      }
    }
#endif
    showDevicePage(view);
    displayedPage = view.page;
    displayedMessage = view.message;
    displayedAddress = homeAddress;
    displayedName = named;
    displayedWiFi = wifiReady;
    displayDirty = false;
#ifdef MIMO_POCKET_ROUND
    batteryChanged = false;  // Included in the full framebuffer.
#else
    batteryChanged = true;
#endif
  }
#ifdef MIMO_POCKET_ROUND
  if (batteryChanged) showDeviceBattery(deviceBattery);
#else
  if (batteryChanged && view.page != DisplayPage::Saved && view.page != DisplayPage::TagMemo) showDeviceBattery(deviceBattery);
#endif
  if (view.page == DisplayPage::TagMemo && tagSeconds) showTagCountdown(tagSeconds);
  if (view.page == DisplayPage::Recording) showRecordingTime(seconds, level);
  if (view.page == DisplayPage::Playing) showPlaybackTime(seconds, duration);
}
#endif
#ifdef MIMO_POCKET_HEADLESS
void managePower() {
  static uint32_t evaluatedAt = 0;
  if (millis() - evaluatedAt < 110 || restarting) return;
  evaluatedAt = millis();
  bool busy;
  {
    RecorderLock lock;
    busy = recording || playback;
    pocket.update(millis(), busy, renewAfterAudio);
    renewAfterAudio = false;
  }
  const uint32_t now = millis();
  if (pocket.shouldStop(now, busy, outputSettings.batteryStandby)) {
    shutDownPocket(false);
  }
  if (!pocket.parked) {
    updateWiFiPower(now, busy);
    return;
  }
  // With VBUS present a PMIC shutdown can cause a restart. Stay quiet and
  // listen for a short PWR event until the cable is removed.
  static uint32_t checked = 0;
  if (now - checked < 500) return;
  checked = now;
  const BatteryStatus power = readDeviceBattery();
  if (!power.available || !power.present || power.usb || digitalRead(recordButtonPin) == LOW) return;
  if (requestDevicePowerOff()) delay(1000);
  Serial.println("Pocket: Abschaltung fehlgeschlagen.");
  pocket.renew(millis());
  RecorderLock lock;
  signalTone(PocketTone::error);
}
#else
#ifdef MIMO_POCKET_ROUND
void shutDownRound() {
  stopWiFi();
  {
    RecorderLock lock;
    if (playback) finishPlayback();
    if (sdReady) SD_MMC.end();
  }
  requestDevicePowerOff();  // Drop the battery latch on GPIO7.
  // External power can keep the MCU alive. Wait for key release to avoid
  // waking immediately when the user requested shutdown with a long press.
  while (digitalRead(6) == LOW) delay(20);
  delay(50);
  rtc_gpio_pullup_en(GPIO_NUM_6);
  rtc_gpio_pulldown_dis(GPIO_NUM_6);
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_6, 0);
  esp_deep_sleep_start();
}
#else
void powerOffOnBattery() {
  const BatteryStatus power = readDeviceBattery();
  if (!power.available || !power.present || power.usb || digitalRead(recordButtonPin) == LOW) {
    noteDeviceActivity(false);
    return;
  }
  Serial.println("Automatische Abschaltung. PWR schaltet Mimo Pocket wieder ein.");
  if (requestDevicePowerOff()) delay(250);
  Serial.println("Power-Chip hat Mimo Pocket nicht abgeschaltet.");
  noteDeviceActivity(false);
}
#endif

void managePower() {
  static uint32_t evaluatedAt = 0;
  const uint32_t now = millis();
  if (now - evaluatedAt < 110) return;
  evaluatedAt = now;
  bool active;
  uint32_t lastSave;
  bool tagWindow;
  bool tagComplete;
  {
    RecorderLock lock;
    active = recording || playback;
    lastSave = fault.length() ? 0 : savedAt;
    tagWindow = lastSave && offeredTags.count;
    tagComplete = tagFinished || (tagShownAt && now - tagShownAt >= tagSelectionMs);
  }
#ifdef MIMO_POCKET_ROUND
  if (tagWindow && tagComplete) {
    roundOffRequested = true;
    return;
  }
  if (syncStartedAt && active) syncStartedAt = now ? now : UINT32_MAX;
#endif
  if (syncStartedAt && now - syncStartedAt >= syncModeMs) {
    syncStartedAt = 0;
    if (devicePage == DisplayPage::Sync) devicePage = DisplayPage::Ready;
  }
  updateWiFiPower(now, active && wifiReady);
  if (active) lastDeviceActivity = now;

  const bool saved = lastSave && devicePage == DisplayPage::Ready &&
      (tagWindow ? tagComplete : (static_cast<int32_t>(now - lastSave) >= static_cast<int32_t>(savedScreenMs) &&
                                  now - lastDeviceActivity >= savedScreenMs));
  if (saved) {
    RecorderLock lock;
    savedAt = 0;
  }
  const uint32_t displayIdleMs = active && batteryPowered() ? batteryAudioDimMs : screenIdleMs;
  if (saved || (!tagWindow && now - lastScreenActivity >= displayIdleMs)) {
    if (active && !displaySleeping && !displayDimmed) {
      setDeviceBrightness(minBrightness);
      displayDimmed = true;
    } else if (!active && !displaySleeping) {
      setDeviceDisplayAwake(false);
      displaySleeping = true;
    }
  }
  if (outputSettings.batteryStandby && !active && !tagWindow && !restarting && !syncStartedAt &&
      batteryPowered() &&
      (saved || now - lastDeviceActivity >= batteryPowerOffIdleMs)) {
#ifdef MIMO_POCKET_ROUND
    if (digitalRead(recordButtonPin) == HIGH) roundOffRequested = true;
#else
    powerOffOnBattery();
#endif
  }
}
#endif
}  // namespace

void setup() {
  Serial.begin(115200);
  pinMode(recordButtonPin, INPUT_PULLUP);
  ignoreBootUntilRelease = true;
#ifdef MIMO_POCKET_ROUND
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) rtc_gpio_deinit(GPIO_NUM_6);
  pinMode(6, INPUT_PULLUP);
  pinMode(7, OUTPUT);
  digitalWrite(7, HIGH);
#else
  pinMode(speakerEnablePin, OUTPUT);
  muteAmplifier();
#endif
  const bool busReady = Wire.begin(sdaPin, sclPin);
  if (busReady) {
    loadDeviceClock();
    deviceBattery = readDeviceBattery();
  }
#ifdef MIMO_POCKET_HEADLESS
  if (busReady) powerKeyEvent(true);
#else
  if (busReady && beginDeviceDisplay()) bootFrame = 0;
#endif
  recorderMutex = xSemaphoreCreateMutex();
  // Keep the existing NVS namespace so installed devices retain credentials and settings.
  if (!recorderMutex || !prefs.begin("mimo", false)) {
    Serial.println("Mimo Pocket konnte nicht initialisiert werden.");
    showDevicePage({DisplayPage::Fault, "Startfehler"});
    recorderMutex = nullptr;
    return;
  }
  loadOutputSettings();
  loadWebLogin();
#ifndef MIMO_POCKET_HEADLESS
  loadDeviceTags();
#else
  deviceTags.count=0;
#endif
#ifndef MIMO_POCKET_ROUND
  useSd = prefs.getBool("useSd");
#endif
  micReady = busReady && detectMic();
  Serial.printf("I2S: %s\n", micReady ? "bereit" : "nicht gefunden");
  mountStorage();
  setupRoutes();
  if (xTaskCreatePinnedToCore(runAudio, "audio", 8192, nullptr, 2, nullptr, 1) != pdPASS) {
    fault = "Aufnahme-Task konnte nicht gestartet werden.";
    micReady = false;
  }
#ifdef MIMO_POCKET_HEADLESS
  if (!micReady && !fault.length()) fault="Mikrofon fehlt.";
#endif
  prepareAccessPoint();
#ifdef MIMO_POCKET_HEADLESS
  openPocketWindow();
#else
  updateWiFiPower(millis());
#endif
  noteDeviceActivity();
}

void loop() {
#ifdef MIMO_POCKET_ROUND
  static bool checked = false;
  if (!checked && millis() >= 5000) {
    checked = true;
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
      if (!recorderMutex || !micReady || !deviceTouchAvailable() || !sdReady || !storage || bootFrame < 18 ||
          esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) {
        esp_ota_mark_app_invalid_rollback_and_reboot();
        ESP.restart();
      }
    }
  }
#endif
  if (!recorderMutex) {
    delay(100);
    return;
  }
#ifdef MIMO_POCKET_HEADLESS
  pollPowerKey();
  if (pocket.parked) {
    ignoreBootUntilRelease = true;
    managePower();
    delay(45);
    return;
  }
#endif
#ifdef MIMO_POCKET_ROUND
  static bool released = false;
  static uint32_t down = 0;
  if (digitalRead(6)) {
    if (down && millis() - down >= 45) noteDeviceActivity();
    released = true;
    down = 0;
  } else if (released) {
    if (!down) down = millis();
    if (millis() - down >= 1800) {
      released = false;
      down = 0;
      RecorderLock lock;
      if (playback) finishPlayback();
      if (!recording || finishRecording(false)) roundOffRequested = true;
      else noteDeviceActivity();
    }
  }
  if (roundOffRequested) return shutDownRound();
#endif
  if (wifiReady) server.handleClient();
#ifdef MIMO_POCKET_ROUND
  if (otaReboot) { delay(600); ESP.restart(); return; }
#endif
  if (bootFrame == 18) {
    handleRecordButton();
#ifndef MIMO_POCKET_HEADLESS
    handleDeviceInput();
#endif
  }
#ifdef MIMO_POCKET_ROUND
  if (roundOffRequested) return shutDownRound();
  if (wifiReady && !syncStartedAt) stopWiFi();
#endif
  if (wifiReady) homeWiFi.tick();
  syncDeviceClock(wifiReady && homeWiFi.connected());
#ifdef MIMO_POCKET_HEADLESS
  static uint32_t sampled=0;
  static String announced;
  static ChargeNotice chargeNotice;
  bool justCharging = false;
  if (millis()-sampled>=900) {
    sampled=millis();
    deviceBattery=readDeviceBattery();
    justCharging = chargeNotice.update(deviceBattery.available, deviceBattery.usb,
                                       deviceBattery.present, deviceBattery.charging);
  }
  {
    RecorderLock lock;
    if (fault != announced && !recording && !playback) {
      announced=fault;
      if (fault.length()) signalTone(PocketTone::error);
    }
    if (justCharging && !fault.length() && !restarting && !recording && !playback) {
      signalTone(PocketTone::charging);
    }
    if (recording) announced="";
  }
#else
  updateDeviceDisplay();
#endif
  managePower();
  if (Serial.available()) {
    const int command = Serial.read();
#ifdef MIMO_POCKET_ROUND
    if (command == 'A' && displayedPage==DisplayPage::Ready) checkRoundAudio();
    if (command == 'V' && displayedPage==DisplayPage::Ready) {
      noteDeviceActivity();
      sendReadyFrame();
    }
    if (command>='1' && command<='4' && displayedPage==DisplayPage::Ready) {
      const DisplayPage pages[]={DisplayPage::Ready,DisplayPage::Recording,DisplayPage::Menu,DisplayPage::Settings};
      noteDeviceActivity();
      previewRoundPage(pages[command-'1'],true);
      displayDirty=true;
    }
    if ((command == 'W' || command == 'M') && displayedPage==DisplayPage::Ready) {
      previewRoundPage(command=='W' ? DisplayPage::Recording : DisplayPage::Menu);
      displayDirty=true;
    }
    if (command == 'D') {
      RecorderLock lock;
      Wire.beginTransmission(0x6b);
      Wire.write(uint8_t(0));
      int who = -1;
      if (!Wire.endTransmission(false) && Wire.requestFrom(0x6b,1)==1) who=Wire.read();
      Serial.printf("QMI8658 id=%d\n",who);
      const bool idle = !recording && !playback;
      const uint64_t total = idle && storage ? totalStorage() : 0;
      const uint64_t used = idle && storage ? usedStorage() : 0;
      Serial.printf("Mimo Pocket %s touch=%d mic=%d storage=%d wifi=%d page=%d battery=%d usb=%d mv=%d chargeHint=%d "
                    "release=%u sdOnly=1 sdMounted=%d total=%llu used=%llu idle=%d fault=%s\n",
        deviceDisplayDriver(), deviceTouchAvailable(), micReady, storage != nullptr, wifiReady,
        int(displayedPage), deviceBattery.percent, deviceBattery.usb, roundBatteryMillivolts(), deviceBattery.charging,
        MIMO_RELEASE, sdReady, (unsigned long long)total, (unsigned long long)used, idle, fault.c_str());
    }
#endif
    if (command == '?') printAccessPoint();
#if defined(MIMO_POCKET_HEADLESS) || defined(MIMO_POCKET_ROUND)
    if (command == 'T') testPocketTones();
#endif
  }
  if (restarting && millis() - restartAt >= 700) {
#ifdef MIMO_POCKET_HEADLESS
    RecorderLock lock;
    signalTone(PocketTone::shutdown);
#endif
    ESP.restart();
  }
  delay(1);
}
