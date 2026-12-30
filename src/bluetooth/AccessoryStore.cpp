#include "AccessoryStore.h"

#include "utils/nvsstore.h"

static constexpr char NVS_NAMESPACE[] = "obs_ble";
static constexpr char NVS_KEY[] = "wirelessButton";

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
  return store.setBlob(NVS_KEY, nullptr, 0) && store.commit();
}
