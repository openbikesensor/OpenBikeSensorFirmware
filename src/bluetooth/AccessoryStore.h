#ifndef OBS_BLUETOOTH_ACCESSORYSTORE_H
#define OBS_BLUETOOTH_ACCESSORYSTORE_H

#include <Arduino.h>
#include <vector>

enum class AccessoryKind : uint8_t {
  Shutter = 1, // generic BLE camera shutter button (HID)
  Remote = 2,  // OBS Remote, see docs/software/firmware/bluetooth_remote.md
};

enum class PairingResult : uint8_t { None, Paired, NotFound, Failed, Cancelled };

/** A paired device that the OBS connects to. Stored as is in NVS. */
struct Accessory {
  uint8_t kind;
  uint8_t addressType;
  uint8_t address[6]; // least significant byte first
  char name[32];

  String id() const;
};

/**
 * Paired accessories. They are stored in NVS next to the BLE keys and not in
 * the configuration file, because a backup would not contain the keys.
 * Usable without a running BLE stack.
 */
class AccessoryStore {
  public:
    // The controller allows three connections. Keep one for a phone.
    static constexpr size_t MAX_ACCESSORIES = 2;

    static std::vector<Accessory> load();
    static bool add(const Accessory &accessory);
    static bool remove(const String &id);
    static bool clear();

  private:
    static bool save(const std::vector<Accessory> &accessories);
};

#endif
