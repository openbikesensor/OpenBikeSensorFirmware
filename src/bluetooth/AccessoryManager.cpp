#include "AccessoryManager.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include "BleName.h"
#include "globals.h"

static const NimBLEUUID HID_SERVICE((uint16_t) 0x1812);

static const NimBLEUUID REMOTE_SERVICE("1FE7FAF9-CE63-4236-0005-000000000000");
static const NimBLEUUID REMOTE_INFO("1FE7FAF9-CE63-4236-0005-000000000001");

static constexpr uint32_t CONNECT_TIMEOUT_MS = 3000;

static constexpr uint32_t PAIRING_TIMEOUT_MS = 60000;
static constexpr uint32_t PAIRING_COMPARE_MS = 3000;
static constexpr int PAIRING_MIN_RSSI = -70;
static constexpr uint16_t FAST_INTERVAL = 6; // 7.5 ms, the shortest one
static constexpr uint16_t SUPERVISION_TIMEOUT = 400; // 4 s

static bool isAddressOf(const NimBLEAddress &address, const Accessory &accessory) {
  // Resolved addresses use the types 2 and 3 instead of 0 and 1.
  return (address.getType() & 1) == accessory.addressType &&
         memcmp(address.getVal(), accessory.address, sizeof(accessory.address)) == 0;
}

static const NimBLEUUID &serviceOf(AccessoryKind kind) {
  return kind == AccessoryKind::Remote ? REMOTE_SERVICE : HID_SERVICE;
}

// An accessory can be removed while the BLE stack is off, so its keys are deleted here.
static void deleteUnusedBonds(const std::vector<Accessory> &accessories) {
  for (int i = NimBLEDevice::getNumBonds() - 1; i >= 0; --i) {
    const auto address = NimBLEDevice::getBondedAddress(i);
    if (std::none_of(accessories.begin(), accessories.end(),
                     [&](const Accessory &a) { return isAddressOf(address, a); })) {
      NimBLEDevice::deleteBond(address);
    }
  }
}

static NimBLEClient *createClient(const NimBLEAddress &address) {
  auto *client = NimBLEDevice::createClient(address);
  if (client) {
    client->setConnectTimeout(CONNECT_TIMEOUT_MS);
    client->setConnectRetries(1);
    // Connecting takes many round trips, so use the shortest interval.
    client->setConnectionParams(FAST_INTERVAL, FAST_INTERVAL, 0, SUPERVISION_TIMEOUT);
  }
  return client;
}

static bool isSupportedRemote(NimBLEClient *client) {
  const auto info = client->getValue(REMOTE_SERVICE, REMOTE_INFO);
  if (info.size() < 4 || info[0] != remote::PROTOCOL_MAJOR) {
    log_e("Unsupported OBS Remote, info has %u bytes, protocol %u",
          unsigned(info.size()), info.size() ? info[0] : 0);
    return false;
  }
  return true;
}

namespace {

/** Finds the device with the strongest signal, which should be right next to the OBS. */
class PairingScan : public NimBLEScanCallbacks {
  public:
    PairingScan(AccessoryKind kind, const std::vector<Accessory> &known) : mKind(kind), mKnown(known) {}

    void onResult(const NimBLEAdvertisedDevice *device) override {
      if (!device->isConnectable() || device->getRSSI() < PAIRING_MIN_RSSI ||
          !device->isAdvertisingService(serviceOf(mKind)) || !isReadyToPair(device)) {
        return;
      }
      const auto address = device->getAddress();
      for (const auto &accessory : mKnown) {
        if (isAddressOf(address, accessory)) return;
      }
      std::lock_guard<std::mutex> lock(mMutex);
      if (mFoundAt == 0) {
        mFoundAt = std::max<uint32_t>(millis(), 1);
      } else if (address != mAddress && device->getRSSI() <= mRssi) {
        return;
      }
      if (address != mAddress || device->haveName()) {
        mName = device->getName();
      }
      mAddress = address;
      mRssi = device->getRSSI();
    }

    bool found(NimBLEAddress &address, std::string &name) {
      std::lock_guard<std::mutex> lock(mMutex);
      if (mFoundAt == 0 || millis() - mFoundAt < PAIRING_COMPARE_MS) {
        return false;
      }
      address = mAddress;
      name = mName;
      return true;
    }

  private:
    bool isReadyToPair(const NimBLEAdvertisedDevice *device) const {
      if (mKind != AccessoryKind::Remote) {
        return true;
      }
      // An OBS Remote is discoverable in pairing mode only.
      const auto flags = device->getPayloadByType(BLE_HS_ADV_TYPE_FLAGS);
      return !flags.empty() && (flags[0] & BLE_HS_ADV_F_DISC_LTD);
    }

    const AccessoryKind mKind;
    const std::vector<Accessory> &mKnown;
    std::mutex mMutex;
    NimBLEAddress mAddress;
    std::string mName;
    int mRssi = 0;
    uint32_t mFoundAt = 0;
};

}

static bool pairWith(NimBLEClient *client, AccessoryKind kind, const std::string &name) {
  if (!client->connect() || !client->secureConnection()) {
    return false;
  }
  const auto connection = client->getConnInfo();
  if (!connection.isBonded() || !client->getService(serviceOf(kind)) ||
      (kind == AccessoryKind::Remote && !isSupportedRemote(client))) {
    return false;
  }
  const auto address = connection.getIdAddress();
  Accessory accessory{};
  accessory.kind = uint8_t(kind);
  accessory.addressType = address.getType() & 1;
  memcpy(accessory.address, address.getVal(), sizeof(accessory.address));
  strlcpy(accessory.name, name.c_str(), sizeof(accessory.name));
  return AccessoryStore::add(accessory);
}

PairingResult AccessoryManager::pair(AccessoryKind kind, const String &obsName,
                                     const std::function<bool()> &cancelled) {
  const auto known = AccessoryStore::load();
  if (known.size() >= AccessoryStore::MAX_ACCESSORIES ||
      !NimBLEDevice::init(bleName(obsName.c_str()))) {
    return PairingResult::Failed;
  }
  deleteUnusedBonds(known);
  NimBLEDevice::setSecurityAuth(true, false, true); // bonding, no PIN, secure connections

  PairingScan callbacks(kind, known);
  auto *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(&callbacks, true); // repeat, to follow the signal strength
  scan->setActiveScan(true); // names are usually in the scan response
  scan->setMaxResults(0);
  scan->setInterval(100);
  scan->setWindow(90);

  NimBLEAddress address;
  std::string name;
  auto result = PairingResult::NotFound;
  const uint32_t started = millis();
  if (!scan->start(0)) {
    result = PairingResult::Failed;
  }
  while (result == PairingResult::NotFound && millis() - started < PAIRING_TIMEOUT_MS) {
    if (cancelled()) {
      result = PairingResult::Cancelled;
    } else if (callbacks.found(address, name)) {
      scan->stop();
      log_i("Pairing with %s (%s)", name.c_str(), address.toString().c_str());
      auto *client = createClient(address);
      const bool paired = client && pairWith(client, kind, name);
      result = paired ? PairingResult::Paired : PairingResult::Failed;
      if (client) {
        client->disconnect();
        delay(200); // let the device see the disconnect before the restart
      }
    } else {
      delay(50);
    }
  }
  scan->stop();
  scan->setScanCallbacks(nullptr);
  return result;
}
