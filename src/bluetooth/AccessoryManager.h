#ifndef OBS_BLUETOOTH_ACCESSORYMANAGER_H
#define OBS_BLUETOOTH_ACCESSORYMANAGER_H

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <functional>
#include <vector>

#include "AccessoryStore.h"
#include "PassButtonProtocol.h"

/** Connects to wireless buttons as BLE central. */
class AccessoryManager {
  public:
    /**
     * Pairs the closest device of the given kind and stores it. Blocks for up
     * to a minute and needs the BLE stack for itself.
     */
    static PairingResult pair(AccessoryKind kind, const String &obsName,
                              const std::function<bool()> &cancelled);
};

#endif
