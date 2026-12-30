#include "AccessoryManager.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include "BleName.h"
#include "globals.h"

static const NimBLEUUID HID_SERVICE((uint16_t) 0x1812);
static const NimBLEUUID HID_REPORT((uint16_t) 0x2a4d);
static const NimBLEUUID HID_REPORT_REFERENCE((uint16_t) 0x2908);
static constexpr uint8_t HID_INPUT_REPORT = 1;

static const NimBLEUUID REMOTE_SERVICE("1FE7FAF9-CE63-4236-0005-000000000000");
static const NimBLEUUID REMOTE_INFO("1FE7FAF9-CE63-4236-0005-000000000001");
static const NimBLEUUID REMOTE_EVENT("1FE7FAF9-CE63-4236-0005-000000000002");
static const NimBLEUUID REMOTE_FEEDBACK("1FE7FAF9-CE63-4236-0005-000000000003");
static const NimBLEUUID REMOTE_STATUS("1FE7FAF9-CE63-4236-0005-000000000004");
static const NimBLEUUID REMOTE_OBS_STATE("1FE7FAF9-CE63-4236-0005-000000000005");

static constexpr uint32_t CONNECT_TIMEOUT_MS = 3000;
static constexpr uint32_t RETRY_MS = 2000;
static constexpr uint32_t RETRY_REJECTED_MS = 30000;
static constexpr uint32_t SCAN_MS = 5000;

static constexpr uint32_t FLUSH_TIMEOUT_MS = 1000;

static constexpr uint32_t PAIRING_TIMEOUT_MS = 60000;
static constexpr uint32_t PAIRING_COMPARE_MS = 3000;
static constexpr int PAIRING_MIN_RSSI = -70;
static constexpr uint16_t FAST_INTERVAL = 6; // 7.5 ms, the shortest one
static constexpr uint16_t SUPERVISION_TIMEOUT = 400; // 4 s
static constexpr uint8_t SAVE_POWER_TRIES = 5;
static constexpr uint32_t SAVE_POWER_RETRY_MS = 2000;

static bool isAddressOf(const NimBLEAddress &address, const Accessory &accessory) {
  // Resolved addresses use the types 2 and 3 instead of 0 and 1.
  return (address.getType() & 1) == accessory.addressType &&
         memcmp(address.getVal(), accessory.address, sizeof(accessory.address)) == 0;
}

static NimBLEAddress addressOf(const Accessory &accessory) {
  ble_addr_t address{};
  address.type = accessory.addressType;
  memcpy(address.val, accessory.address, sizeof(address.val));
  return NimBLEAddress(address);
}

static const NimBLEUUID &serviceOf(AccessoryKind kind) {
  return kind == AccessoryKind::Remote ? REMOTE_SERVICE : HID_SERVICE;
}

static NimBLEClient *createClient(const NimBLEAddress &address) {
  auto *client = NimBLEDevice::createClient(address);
  if (client) {
    client->setConnectTimeout(CONNECT_TIMEOUT_MS);
    client->setConnectRetries(1);
    // Connecting takes many round trips, so it starts fast. See savePower().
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

bool AccessoryManager::begin(const String &obsName, const Accessory &accessory) {
  if (!NimBLEDevice::init(bleName(obsName.c_str()))) {
    log_e("BLE initialization failed");
    return false;
  }
  mPresses = xQueueCreate(4, sizeof(Press));
  mMessages = xQueueCreate(8, sizeof(Message));
  if (!mPresses || !mMessages) {
    return false;
  }
  mAccessory = accessory;
  mClient = createClient(addressOf(accessory));
  if (!mClient) {
    log_e("BLE client creation failed");
    return false;
  }

  auto *scan = NimBLEDevice::getScan();
  scan->setScanCallbacks(this);
  scan->setActiveScan(false);
  scan->setMaxResults(0); // only use the callback
  scan->setInterval(160);
  scan->setWindow(40); // leave radio time for advertising and connections

  return xTaskCreate([](void *self) { static_cast<AccessoryManager *>(self)->run(); },
                     "accessory", 5120, this, 1, nullptr) == pdPASS;
}

bool AccessoryManager::takePress(Press &press) {
  return mPresses && xQueueReceive(mPresses, &press, 0) == pdTRUE;
}

void AccessoryManager::passConfirmed(const Press *source, uint16_t distance) {
  queueFeedback(remote::Result::PassConfirmed, source ? source->sequence : 0,
                distance == MAX_SENSOR_VALUE ? remote::NO_DISTANCE : distance);
}

void AccessoryManager::answer(const Press &press, remote::Result result) {
  queueFeedback(result, press.sequence);
}

void AccessoryManager::leave() {
  mState = mState | remote::STATE_SWITCHING_OFF;
  const uint32_t started = millis();
  while ((mUnsent != 0 || (mReady && mSentState != mState)) && millis() - started < FLUSH_TIMEOUT_MS) {
    delay(10);
  }
}

void AccessoryManager::queueFeedback(remote::Result result, uint8_t sequence,
                                     uint16_t distance, bool repeat) {
  if (!mMessages || AccessoryKind(mAccessory.kind) != AccessoryKind::Remote) {
    return;
  }
  const Message message{repeat, {result, sequence, distance}};
  ++mUnsent;
  if (xQueueSend(mMessages, &message, 0) != pdTRUE) {
    --mUnsent;
    log_w("Feedback queue full");
  }
}

void AccessoryManager::onResult(const NimBLEAdvertisedDevice *device) {
  if (device->isConnectable() && isAddressOf(device->getAddress(), mAccessory)) {
    mSeen = true;
  }
}

void AccessoryManager::run() {
  while (true) {
    Message message;
    if (xQueueReceive(mMessages, &message, pdMS_TO_TICKS(100)) == pdTRUE) {
      sendFeedback(message);
      --mUnsent;
      continue;
    }
    updateLink();
  }
}

void AccessoryManager::updateLink() {
  if (mReady && mClient->isConnected()) {
    if (mSentState != mState) {
      sendState();
    }
    savePower();
    return;
  }
  if (mReady) {
    log_i("Accessory %s disconnected", mAccessory.name);
    mReady = false;
    mFaults = 0;
  }
  auto *scan = NimBLEDevice::getScan();
  if (mSeen.exchange(false) && int32_t(millis() - mRetryAt) >= 0) {
    scan->stop();
    mReady = connect();
    if (mReady) {
      return;
    }
    if (mClient->isConnected()) {
      // It answered but cannot be used, for example because it lost its key.
      mClient->disconnect();
      mRetryAt = millis() + RETRY_REJECTED_MS;
    } else {
      mRetryAt = millis() + RETRY_MS;
    }
  }
  // Short scans, because each one reports a device only once.
  if (!scan->isScanning()) {
    scan->start(SCAN_MS);
  }
}

// Changes to the parameters for the ride: 30-50 ms interval, and the accessory may skip 4
// of 5 connection events. Called again and again, because the change can fail later.
void AccessoryManager::savePower() {
  if (mSavePowerTries > SAVE_POWER_TRIES || int32_t(millis() - mSavePowerAt) < 0 ||
      // Also different if the accessory has asked for other parameters.
      mClient->getConnInfo().getConnInterval() != FAST_INTERVAL) {
    return;
  }
  if (++mSavePowerTries > SAVE_POWER_TRIES) {
    log_w("The connection to %s stays fast, which needs more power", mAccessory.name);
    return;
  }
  mSavePowerAt = millis() + SAVE_POWER_RETRY_MS;
  mClient->updateConnParams(24, 40, 4, SUPERVISION_TIMEOUT);
}

bool AccessoryManager::connect() {
  mFeedback = nullptr;
  mObsState = nullptr;
  mHid.disconnected();
  if (!mClient->connect()) {
    return false;
  }
  // Bonding is off while riding. A device that asks to pair again, or that only
  // pretends to have this address, therefore ends up without a bond here.
  if (!mClient->secureConnection() || !mClient->getConnInfo().isBonded()) {
    log_w("Accessory %s has no valid key, pair it again", mAccessory.name);
    return false;
  }
  const bool subscribed = AccessoryKind(mAccessory.kind) == AccessoryKind::Remote
                          ? subscribeRemote() : subscribeShutter();
  if (subscribed) {
    mSavePowerTries = 0;
    mSavePowerAt = millis();
    log_i("Accessory %s connected, free heap %u bytes", mAccessory.name, ESP.getFreeHeap());
  } else {
    log_e("Accessory %s has no usable button", mAccessory.name);
  }
  return subscribed;
}

bool AccessoryManager::subscribeShutter() {
  auto *service = mClient->getService(HID_SERVICE);
  if (!service) {
    return false;
  }
  size_t report = 0;
  for (auto *characteristic : service->getCharacteristics(true)) {
    if (report == HidPress::MAX_REPORTS) {
      break;
    }
    if (characteristic->getUUID() != HID_REPORT || !characteristic->canNotify()) {
      continue;
    }
    if (auto *descriptor = characteristic->getDescriptor(HID_REPORT_REFERENCE)) {
      const auto reference = descriptor->readValue();
      if (reference.size() >= 2 && reference[1] != HID_INPUT_REPORT) {
        continue;
      }
    }
    const auto onReport = [this, report](NimBLERemoteCharacteristic *, uint8_t *data,
                                         size_t length, bool) {
      const uint32_t now = millis();
      if (mHid.report(report, data, length, now)) {
        const Press press{0, mHid.wasLong() ? remote::LongPress : remote::ShortPress,
                          now - mHid.duration()};
        xQueueSend(mPresses, &press, 0);
      }
    };
    if (characteristic->subscribe(true, onReport)) {
      ++report;
    }
  }
  return report > 0;
}

bool AccessoryManager::subscribeRemote() {
  if (!isSupportedRemote(mClient)) {
    return false;
  }
  auto *service = mClient->getService(REMOTE_SERVICE);
  auto *event = service->getCharacteristic(REMOTE_EVENT);
  mFeedback = service->getCharacteristic(REMOTE_FEEDBACK);
  if (!event || !mFeedback) {
    return false;
  }
  if (auto *status = service->getCharacteristic(REMOTE_STATUS)) {
    const auto value = status->readValue();
    onRemoteStatus(value.data(), value.size());
    status->subscribe(true, [this](NimBLERemoteCharacteristic *, uint8_t *data,
                                   size_t length, bool) { onRemoteStatus(data, length); });
  }
  // Before the button, because the remote decides by it whether to send a kept press.
  mObsState = service->getCharacteristic(REMOTE_OBS_STATE);
  sendState();
  // The optional Battery service is not used.

  // Last, because the remote sends a pending press as soon as it is subscribed.
  return event->subscribe(true, [this](NimBLERemoteCharacteristic *, uint8_t *data,
                                       size_t length, bool) {
    onRemoteEvent(data, length);
  });
}

void AccessoryManager::onRemoteStatus(const uint8_t *data, size_t length) {
  if (length < 2) {
    return;
  }
  const auto faults = remote::littleEndian16(data);
  if (mFaults.exchange(faults) != faults) {
    log_w("Accessory %s reports faults 0x%04x%s", mAccessory.name, faults,
          remote::isBatteryLow(faults) ? ", battery low" : "");
  }
}

void AccessoryManager::onRemoteEvent(const uint8_t *data, size_t length) {
  const uint32_t now = millis();
  remote::Event event{};
  if (!remote::parseEvent(data, length, event)) {
    return;
  }
  if (mRepeats.isRepeat(event, now)) {
    queueFeedback(remote::Result::NoFunction, event.sequence, remote::NO_DISTANCE, true);
  } else if (remote::isTooOld(event)) {
    queueFeedback(remote::Result::Failed, event.sequence);
  } else {
    const Press press{event.sequence, event.type, remote::beganAt(event, now)};
    if (xQueueSend(mPresses, &press, 0) != pdTRUE) {
      queueFeedback(remote::Result::Failed, event.sequence);
    }
  }
}

void AccessoryManager::sendState() {
  const uint16_t state = mState;
  if (mObsState) {
    // Night and minimum distance are not supported yet.
    const auto value = remote::encodeState(state, 0);
    if (!mObsState->writeValue(value.data(), value.size(), true)) {
      log_w("OBS state to %s failed", mAccessory.name);
    }
  }
  mSentState = state;
}

void AccessoryManager::sendFeedback(const Message &message) {
  auto feedback = message.feedback;
  if (message.repeat) {
    if (mLastFeedback.sequence != feedback.sequence) {
      return; // The first event is still being processed and will be answered.
    }
    feedback = mLastFeedback;
  } else if (feedback.sequence != 0) {
    mLastFeedback = feedback;
  }
  if (!mFeedback || !mClient->isConnected()) {
    return;
  }
  const auto value = remote::encodeFeedback(feedback);
  if (!mFeedback->writeValue(value.data(), value.size(), true)) {
    log_w("Feedback to %s failed", mAccessory.name);
  }
}

namespace {

/** Finds the device with the strongest signal, which should be right next to the OBS. */
class PairingScan : public NimBLEScanCallbacks {
  public:
    explicit PairingScan(AccessoryKind kind) : mKind(kind) {}

    void onResult(const NimBLEAdvertisedDevice *device) override {
      if (!device->isConnectable() || device->getRSSI() < PAIRING_MIN_RSSI ||
          !device->isAdvertisingService(serviceOf(mKind)) || !isReadyToPair(device)) {
        return;
      }
      const auto address = device->getAddress();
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
  return AccessoryStore::save(accessory);
}

PairingResult AccessoryManager::pair(AccessoryKind kind, const String &obsName,
                                     const std::function<bool()> &cancelled) {
  if (AccessoryStore::load() || !NimBLEDevice::init(bleName(obsName.c_str()))) {
    return PairingResult::Failed;
  }
  // The previous accessory was removed while the BLE stack was off, so its key is still there.
  NimBLEDevice::deleteAllBonds();
  NimBLEDevice::setSecurityAuth(true, false, true); // bonding, no PIN, secure connections

  PairingScan callbacks(kind);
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
