#include "AccessoryStore.h"

#include "utils/nvsstore.h"

static constexpr char NVS_NAMESPACE[] = "obs_ble";
static constexpr char NVS_KEY[] = "wirelessButton";
static constexpr char NVS_KEY_WIRED[] = "wiredButton";

std::optional<Accessory> AccessoryStore::load() {
  Accessory accessory{};
  if (NvsStore(NVS_NAMESPACE).getBlob(NVS_KEY, &accessory, sizeof(accessory)) != sizeof(accessory)) {
    return std::nullopt;
  }
  accessory.name[sizeof(accessory.name) - 1] = '\0';
  return accessory;
}

bool AccessoryStore::save(const Accessory &accessory) {
  NvsStore store(NVS_NAMESPACE, false);
  return store.setBlob(NVS_KEY, &accessory, sizeof(accessory)) && store.commit();
}

bool AccessoryStore::clear() {
  NvsStore store(NVS_NAMESPACE, false);
  // The answer belongs to the paired button. Ask again after pairing the next one.
  return store.setU8(NVS_KEY_WIRED, uint8_t(WiredButton::Unknown)) &&
         store.setBlob(NVS_KEY, nullptr, 0) && store.commit();
}

AccessoryStore::WiredButton AccessoryStore::wiredButton() {
  const auto stored = NvsStore(NVS_NAMESPACE).getU8(NVS_KEY_WIRED, uint8_t(WiredButton::Unknown));
  if (stored > uint8_t(WiredButton::Connected) || !load()) {
    return WiredButton::Unknown;
  }
  return WiredButton(stored);
}

bool AccessoryStore::setWiredButton(bool connected) {
  if (!load()) {
    return false;
  }
  NvsStore store(NVS_NAMESPACE, false);
  return store.setU8(NVS_KEY_WIRED, uint8_t(connected ? WiredButton::Connected : WiredButton::Missing)) &&
         store.commit();
}
