#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

constexpr uint32_t LONG_PRESS_MS = 2000;

// Protocol logic of the wireless pass buttons, free of BLE and Arduino code.
// The OBS Remote messages are described in docs/software/firmware/bluetooth_services.md.

/**
 * Turns HID input reports into presses. Camera shutter buttons send volume,
 * Enter or pointer codes, so any report that is not all zero counts as "down".
 */
class HidPress {
  public:
    static constexpr size_t MAX_REPORTS = 8;
    // Some buttons send one report for Android and another for iOS per press.
    static constexpr uint32_t REPEAT_MS = 300;

    /** Returns true when the button was released, like the wired button. */
    bool report(size_t index, const uint8_t *data, size_t length, uint32_t now) {
      if (index >= MAX_REPORTS) {
        return false;
      }
      bool down = false;
      for (size_t i = 0; i < length; ++i) {
        down = down || data[i] != 0;
      }
      const auto bit = static_cast<uint8_t>(1U << index);
      const bool wasDown = mDown != 0;
      mDown = static_cast<uint8_t>(down ? mDown | bit : mDown & ~bit);
      if (!wasDown && mDown != 0) {
        mDownSince = now;
      }
      if (!wasDown || mDown != 0) {
        return false;
      }
      if (mPressed && now - mLastPress < REPEAT_MS) {
        return false;
      }
      mPressed = true;
      mLastPress = now;
      mDuration = now - mDownSince;
      return true;
    }

    /** How long the button was held for the last press. */
    uint32_t duration() const { return mDuration; }
    bool wasLong() const { return mDuration >= LONG_PRESS_MS; }

    void disconnected() { mDown = 0; }

  private:
    uint8_t mDown = 0;
    bool mPressed = false;
    uint32_t mDownSince = 0;
    uint32_t mDuration = 0;
    uint32_t mLastPress = 0;
};

namespace remote {

constexpr uint8_t PROTOCOL_MAJOR = 1;
constexpr uint16_t MAX_EVENT_AGE_MS = 5000;
constexpr uint32_t REPEAT_WINDOW_MS = 10000;
constexpr uint16_t NO_DISTANCE = 0xffff;

enum EventType : uint8_t { ShortPress = 0x01, LongPress = 0x02 };

enum class Result : uint8_t {
  PassConfirmed = 0x01,
  GpsSkipped = 0x02,
  ConfigMode = 0x03,
  NoFunction = 0x10,
  Failed = 0x11,
};

/** What a press does, which depends on the state of the OBS. */
constexpr Result actionOf(uint8_t type, bool waitingForGps) {
  if (type != ShortPress && type != LongPress) {
    return Result::NoFunction;
  }
  if (!waitingForGps) {
    return Result::PassConfirmed; // however long it was, like the wired button
  }
  return type == LongPress ? Result::ConfigMode : Result::GpsSkipped;
}

// The rider reacts to a display that lags behind the state of the OBS.
constexpr uint32_t STATE_TOLERANCE_MS = 500;

/** A press belongs to the state in which the rider began to press the button. */
constexpr bool beganBeforeRecording(uint32_t beganAt, uint32_t recordingStarted) {
  return static_cast<int32_t>(beganAt - recordingStarted - STATE_TOLERANCE_MS) < 0;
}

// Flags of the OBS State characteristic
constexpr uint16_t STATE_SWITCHING_OFF = 1U << 1;
constexpr uint16_t STATE_RECORDING = 1U << 2;

/** @param minimumDistance legal minimum passing distance in cm, 0 if unknown */
inline std::array<uint8_t, 4> encodeState(uint16_t flags, uint16_t minimumDistance) {
  return {static_cast<uint8_t>(flags & 0xff), static_cast<uint8_t>(flags >> 8),
          static_cast<uint8_t>(minimumDistance & 0xff), static_cast<uint8_t>(minimumDistance >> 8)};
}

// Bits of the Status characteristic
constexpr uint16_t FAULT_BATTERY_CRITICAL = 1U << 0;
constexpr uint16_t FAULT_BATTERY_LOW = 1U << 4;

constexpr bool isBatteryLow(uint16_t faults) {
  return (faults & (FAULT_BATTERY_CRITICAL | FAULT_BATTERY_LOW)) != 0;
}

struct Event {
  uint8_t type;
  uint8_t sequence;
  uint16_t ageMs;
};

struct Feedback {
  Result result;
  uint8_t sequence; // 0 if the remote did not cause it
  uint16_t distance;
};

inline uint16_t littleEndian16(const uint8_t *data) {
  return static_cast<uint16_t>(data[0] | data[1] << 8);
}

/** Age counts from the moment the press was recognized. */
constexpr uint32_t beganAt(const Event &event, uint32_t received) {
  return received - event.ageMs - (event.type == LongPress ? LONG_PRESS_MS : 0);
}

constexpr bool isTooOld(const Event &event) { return event.ageMs > MAX_EVENT_AGE_MS; }

/** Longer values are valid, later protocol versions may append fields. */
inline bool parseEvent(const uint8_t *data, size_t length, Event &event) {
  if (length < 4 || data[1] == 0) {
    return false;
  }
  event = {data[0], data[1], littleEndian16(data + 2)};
  return true;
}

inline std::array<uint8_t, 6> encodeFeedback(const Feedback &feedback) {
  return {static_cast<uint8_t>(feedback.result), feedback.sequence,
          static_cast<uint8_t>(feedback.distance & 0xff),
          static_cast<uint8_t>(feedback.distance >> 8), 0, 0};
}

/** Recognizes an event that was sent again after a lost connection. */
class RepeatFilter {
  public:
    bool isRepeat(const Event &event, uint32_t now) {
      if (mValid && event.type == mType && event.sequence == mSequence &&
          now - mReceived < REPEAT_WINDOW_MS) {
        return true;
      }
      mValid = true;
      mType = event.type;
      mSequence = event.sequence;
      mReceived = now;
      return false;
    }

  private:
    bool mValid = false;
    uint8_t mType = 0;
    uint8_t mSequence = 0;
    uint32_t mReceived = 0;
};

}
