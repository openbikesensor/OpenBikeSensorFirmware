#include "AccessoryStore.h"

#include <algorithm>
#include <cstring>
#include "utils/nvsstore.h"

static constexpr char NVS_NAMESPACE[] = "obs_ble";
static constexpr char NVS_KEY[] = "accessories";
static constexpr char NVS_KEY_WIRED[] = "wiredButton";

String Accessory::id() const {
  char text[13];
  snprintf(text, sizeof(text), "%02x%02x%02x%02x%02x%02x",
           address[5], address[4], address[3], address[2], address[1], address[0]);
  return text;
}

std::vector<Accessory> AccessoryStore::load() {
  Accessory stored[MAX_ACCESSORIES];
  const size_t size = NvsStore(NVS_NAMESPACE).getBlob(NVS_KEY, stored, sizeof(stored));
  if (size % sizeof(Accessory) != 0) {
    log_e("Ignoring invalid accessory list of %u bytes", unsigned(size));
    return {};
  }
  std::vector<Accessory> result(stored, stored + size / sizeof(Accessory));
  for (auto &accessory : result) {
    accessory.name[sizeof(accessory.name) - 1] = '\0';
  }
  return result;
}

bool AccessoryStore::add(const Accessory &accessory) {
  auto accessories = load();
  if (accessories.size() >= MAX_ACCESSORIES) {
    return false;
  }
  accessories.push_back(accessory);
  return save(accessories);
}

bool AccessoryStore::remove(const String &id) {
  auto accessories = load();
  const auto last = std::remove_if(accessories.begin(), accessories.end(),
                                   [&](const Accessory &a) { return a.id() == id; });
  if (last == accessories.end()) {
    return false;
  }
  accessories.erase(last, accessories.end());
  return save(accessories);
}

bool AccessoryStore::clear() {
  return save({});
}

AccessoryStore::WiredButton AccessoryStore::wiredButton() {
  const auto stored = NvsStore(NVS_NAMESPACE).getU8(NVS_KEY_WIRED, uint8_t(WiredButton::Unknown));
  if (stored > uint8_t(WiredButton::Connected) || load().empty()) {
    return WiredButton::Unknown;
  }
  return WiredButton(stored);
}

bool AccessoryStore::setWiredButton(bool connected) {
  if (load().empty()) {
    return false;
  }
  NvsStore store(NVS_NAMESPACE, false);
  return store.setU8(NVS_KEY_WIRED, uint8_t(connected ? WiredButton::Connected : WiredButton::Missing)) &&
         store.commit();
}

bool AccessoryStore::save(const std::vector<Accessory> &accessories) {
  NvsStore store(NVS_NAMESPACE, false);
  // The answer belongs to the paired buttons. Ask again when the first one is paired.
  if (accessories.empty() && !store.setU8(NVS_KEY_WIRED, uint8_t(WiredButton::Unknown))) {
    return false;
  }
  return store.setBlob(NVS_KEY, accessories.data(), accessories.size() * sizeof(Accessory)) &&
         store.commit();
}
