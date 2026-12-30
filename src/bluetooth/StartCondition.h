#pragma once

#include <cstdint>

/**
 * Decides when the recording starts by itself after switching on. A press of any
 * button starts it as well, which is not handled here.
 *
 * Without a wired button, the OBS would be without any input until a wireless one is
 * connected, so it waits for that as well.
 */
class StartCondition {
  public:
    // Riding ends the wait: a ride without confirmed passes is better than none.
    static constexpr double RIDING_KMH = 10;
    static constexpr uint32_t RIDING_MS = 5000;

    explicit StartCondition(bool needsWirelessButton) : mNeedsWirelessButton(needsWirelessButton) {}

    /**
     * To be called again and again while waiting.
     * @param speed in km/h, negative if unknown
     * @param buttonConnected at least one wireless button can send presses
     * @return true if the recording can start
     */
    bool update(bool hasFix, double speed, bool buttonConnected, uint32_t now) {
      if (!hasFix || !(speed > RIDING_KMH)) {
        mFast = false;
      } else if (!mFast) {
        mFast = true;
        mFastSince = now;
      }
      mButtonMissing = mNeedsWirelessButton && !buttonConnected;
      return hasFix && (!mButtonMissing || (mFast && now - mFastSince >= RIDING_MS));
    }

    /** Tells if the OBS waits for a wireless button, with or without a fix. */
    bool isButtonMissing() const { return mButtonMissing; }

  private:
    const bool mNeedsWirelessButton;
    bool mButtonMissing = false;
    bool mFast = false;
    uint32_t mFastSince = 0;
};

/**
 * Tells if the OBS has no way to confirm a pass: the rider says that no wired button is
 * connected, and no wireless one is paired. It then starts in configuration mode until one of
 * them changes.
 */
constexpr bool hasNoButton(bool wiredButtonConnected, bool wirelessButtonPaired) {
  return !wiredButtonConnected && !wirelessButtonPaired;
}
