#include "photo.h"

#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <mbedtls/base64.h>

namespace photo {
namespace {
class EspFlash {
 public:
  const esp_partition_t* part = nullptr;
  bool erase(uint32_t offset, uint32_t length) {
    return part && esp_partition_erase_range(part, offset, length) == ESP_OK;
  }
  bool write(uint32_t offset, const void* data, size_t length) {
    return part && esp_partition_write(part, offset, data, length) == ESP_OK;
  }
  bool read(uint32_t offset, void* data, size_t length) {
    return part && esp_partition_read(part, offset, data, length) == ESP_OK;
  }
};

EspFlash flash;
Store<EspFlash> store(flash);
uint16_t* photoPixels = nullptr;
bool loaded = false;
bool uploading = false;
uint8_t* staging = nullptr;
uint32_t expectedCrc = 0;
uint32_t received = 0;
uint32_t runningCrc = 0;

void releaseStaging() {
  if (staging) heap_caps_free(staging);
  staging = nullptr;
  uploading = false;
  received = 0;
  expectedCrc = 0;
  runningCrc = 0;
}

bool reloadPixels() {
  if (!photoPixels) {
    photoPixels = static_cast<uint16_t*>(
        heap_caps_malloc(payloadSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  loaded = photoPixels && store.load(reinterpret_cast<uint8_t*>(photoPixels), payloadSize);
  return loaded;
}
}  // namespace

bool begin() {
  flash.part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
                                        "spiffs");
  if (!flash.part) return false;
  if (!store.begin()) return false;
  return reloadPixels();
}

bool ready() { return loaded && photoPixels && store.present(); }
const uint16_t* pixels() { return ready() ? photoPixels : nullptr; }
uint32_t activeCrc() { return ready() ? store.payloadCrc() : 0; }

bool uploadBegin(uint32_t length, uint32_t crc) {
  uploadAbort();
  if (length != payloadSize) return false;
  staging = static_cast<uint8_t*>(
      heap_caps_malloc(payloadSize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!staging) return false;
  expectedCrc = crc;
  received = 0;
  runningCrc = crc32Start();
  uploading = true;
  return true;
}

bool uploadChunk(uint32_t offset, const uint8_t* data, size_t length) {
  if (!uploading || !staging || offset != received || !data ||
      length == 0 || uint32_t(length) > payloadSize - received) return false;
  memcpy(staging + offset, data, length);
  runningCrc = crc32Update(runningCrc, data, length);
  received += uint32_t(length);
  return true;
}

bool uploadBase64(uint32_t offset, const char* encoded, size_t length) {
  if (!uploading || !staging || offset != received || !encoded ||
      length == 0 || length > 22000) return false;
  uint8_t* decoded = static_cast<uint8_t*>(
      heap_caps_malloc(17000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!decoded) return false;
  size_t out = 0;
  const int result = mbedtls_base64_decode(decoded, 17000, &out,
      reinterpret_cast<const uint8_t*>(encoded), length);
  const bool ok = result == 0 && out > 0 && uploadChunk(offset, decoded, out);
  heap_caps_free(decoded);
  return ok;
}

bool uploadCommit() {
  if (!uploading || !staging || received != payloadSize) return false;
  const bool complete = crc32Finish(runningCrc) == expectedCrc;
  if (!complete) {
    uploadAbort();
    return false;
  }
  uint8_t* data = staging;
  staging = nullptr;  // Keep the verified buffer alive until the flash write returns.
  uploading = false;
  const bool saved = store.write(data);
  heap_caps_free(data);
  releaseStaging();
  if (!saved) return false;
  return reloadPixels();
}

void uploadAbort() { releaseStaging(); }
bool uploadActive() { return uploading; }
uint32_t uploadReceived() { return received; }

bool clear() {
  uploadAbort();
  loaded = false;
  return store.clear();
}
}  // namespace photo
