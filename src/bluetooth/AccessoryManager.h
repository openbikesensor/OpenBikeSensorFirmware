#ifndef OBS_BLUETOOTH_ACCESSORYMANAGER_H
#define OBS_BLUETOOTH_ACCESSORYMANAGER_H

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <array>
#include <atomic>
#include <functional>
#include <freertos/queue.h>
#include <vector>

#include "AccessoryStore.h"
#include "PassButtonProtocol.h"

/**
 * Connects to the paired wireless buttons as BLE central. Connecting,
 * discovery and writes block, so they run in a task of their own. The methods
 * for the main loop only exchange messages with it.
 */
class AccessoryManager : private NimBLEScanCallbacks {
  public:
    struct Press {
      uint8_t accessory;
      uint8_t sequence;
      uint8_t type; // remote::EventType
      uint32_t beganAt; // millis() when the button went down, as far as known
      uint32_t pressedAt; // millis() when the press was complete, can be some seconds ago
    };

    /** Start after the BLE server, which cannot register services while scanning. */
    bool begin(const String &obsName, const std::vector<Accessory> &accessories);

    /** Fetches the next press of any button. Never blocks. */
    bool takePress(Press &press);

    /**
     * Reports a confirmed pass to all buttons that can display it.
     * @param source the wireless press that confirmed it, nullptr for the wired button
     * @param distance to the left in cm without handlebar, MAX_SENSOR_VALUE for no reading
     */
    void passConfirmed(const Press *source, uint16_t distance);

    /** Reports any other result of a press. */
    void answer(const Press &press, remote::Result result);

    /** Tells the buttons that presses confirm a pass from now on. */
    void recordingStarted() { mState = remote::STATE_RECORDING; }

    /**
     * Tells the buttons that the OBS switches off or restarts in configuration
     * mode, so that they switch off as well. Waits until everything is
     * delivered, but not for long.
     */
    void leave();

    /** Tells if at least one button is connected and can send presses. */
    bool isAnyReady() const;

    /** Tells if a connected button reports that its battery should be replaced or charged. */
    bool isBatteryLow() const;

    /**
     * Pairs the closest device of the given kind and stores it. Blocks for up
     * to a minute and needs the BLE stack for itself.
     */
    static PairingResult pair(AccessoryKind kind, const String &obsName,
                              const std::function<bool()> &cancelled);

  private:
    struct Link {
      Accessory accessory{};
      NimBLEClient *client = nullptr;
      NimBLERemoteCharacteristic *feedback = nullptr;
      NimBLERemoteCharacteristic *state = nullptr; // optional
      std::atomic<uint16_t> sentState{0};
      std::atomic<bool> ready{false};
      uint32_t retryAt = 0;
      uint32_t savePowerAt = 0;
      uint8_t savePowerTries = 0;
      std::atomic<bool> seen{false};
      std::atomic<uint16_t> faults{0};
      HidPress hid;
      remote::RepeatFilter repeats;
      remote::Feedback lastFeedback{remote::Result::NoFunction, 0, remote::NO_DISTANCE};
    };
    struct Message {
      uint8_t accessory;
      bool repeat;
      remote::Feedback feedback;
    };

    void onResult(const NimBLEAdvertisedDevice *device) override;
    void run();
    void updateLinks();
    static void savePower(Link &link);
    bool connect(uint8_t index);
    bool subscribeShutter(uint8_t index);
    bool subscribeRemote(uint8_t index);
    void onRemoteStatus(uint8_t index, const uint8_t *data, size_t length);
    void onRemoteEvent(uint8_t index, const uint8_t *data, size_t length);
    void queueFeedback(uint8_t index, remote::Result result, uint8_t sequence,
                       uint16_t distance = remote::NO_DISTANCE, bool repeat = false);
    void sendState(Link &link);
    void sendFeedback(const Message &message);

    std::array<Link, AccessoryStore::MAX_ACCESSORIES> mLinks;
    uint8_t mCount = 0;
    QueueHandle_t mPresses = nullptr;
    QueueHandle_t mFeedback = nullptr;
    std::atomic<uint8_t> mUnsent{0};
    std::atomic<uint16_t> mState{0};
};

#endif
