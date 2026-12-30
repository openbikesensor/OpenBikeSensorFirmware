#ifndef OBS_BLUETOOTH_ACCESSORYMANAGER_H
#define OBS_BLUETOOTH_ACCESSORYMANAGER_H

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <atomic>
#include <functional>
#include <freertos/queue.h>

#include "AccessoryStore.h"
#include "PassButtonProtocol.h"

/**
 * Connects to the paired wireless button as BLE central. Connecting,
 * discovery and writes block, so they run in a task of their own. The methods
 * for the main loop only exchange messages with it.
 */
class AccessoryManager : private NimBLEScanCallbacks {
  public:
    struct Press {
      uint8_t sequence;
      uint8_t type; // remote::EventType
      uint32_t beganAt; // millis() when the button went down, as far as known
    };

    /** Start after the BLE server, which cannot register services while scanning. */
    bool begin(const String &obsName, const Accessory &accessory);

    /** Fetches the next press. Never blocks. */
    bool takePress(Press &press);

    /**
     * Reports a confirmed pass, if the button can display it.
     * @param source the wireless press that confirmed it, nullptr for the wired button
     * @param distance to the left in cm without handlebar, MAX_SENSOR_VALUE for no reading
     */
    void passConfirmed(const Press *source, uint16_t distance);

    /** Reports any other result of a press. */
    void answer(const Press &press, remote::Result result);

    /** Tells the button that presses confirm a pass from now on. */
    void recordingStarted() { mState = remote::STATE_RECORDING; }

    /**
     * Tells the button that the OBS switches off or restarts in configuration
     * mode, so that it switches off as well. Waits until everything is
     * delivered, but not for long.
     */
    void leave();

    /** Tells if the button is connected and can send presses. */
    bool isReady() const { return mReady; }

    /** Tells if the button reports that its battery should be replaced or charged. */
    bool isBatteryLow() const { return remote::isBatteryLow(mFaults); }

    /**
     * Pairs the closest device of the given kind and stores it. Blocks for up
     * to a minute and needs the BLE stack for itself.
     */
    static PairingResult pair(AccessoryKind kind, const String &obsName,
                              const std::function<bool()> &cancelled);

  private:
    struct Message {
      bool repeat;
      remote::Feedback feedback;
    };

    void onResult(const NimBLEAdvertisedDevice *device) override;
    void run();
    void updateLink();
    void savePower();
    bool connect();
    bool subscribeShutter();
    bool subscribeRemote();
    void onRemoteStatus(const uint8_t *data, size_t length);
    void onRemoteEvent(const uint8_t *data, size_t length);
    void queueFeedback(remote::Result result, uint8_t sequence,
                       uint16_t distance = remote::NO_DISTANCE, bool repeat = false);
    void sendState();
    void sendFeedback(const Message &message);

    Accessory mAccessory{};
    NimBLEClient *mClient = nullptr;
    NimBLERemoteCharacteristic *mFeedback = nullptr;
    NimBLERemoteCharacteristic *mObsState = nullptr; // optional
    std::atomic<bool> mReady{false};
    std::atomic<bool> mSeen{false};
    std::atomic<uint16_t> mFaults{0};
    std::atomic<uint16_t> mState{0};
    std::atomic<uint16_t> mSentState{0};
    uint32_t mRetryAt = 0;
    uint32_t mSavePowerAt = 0;
    uint8_t mSavePowerTries = 0;
    HidPress mHid;
    remote::RepeatFilter mRepeats;
    remote::Feedback mLastFeedback{remote::Result::NoFunction, 0, remote::NO_DISTANCE};

    QueueHandle_t mPresses = nullptr;
    QueueHandle_t mMessages = nullptr;
    std::atomic<uint8_t> mUnsent{0};
};

#endif
