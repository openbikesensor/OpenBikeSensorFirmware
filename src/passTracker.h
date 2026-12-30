#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "variant.h"

/**
 * Finds the reading that a press confirms: the smallest left distance since
 * the last confirmation, as long as it is not older than the time window.
 *
 * A wireless press can arrive seconds late. With keepHistory() the tracker can
 * tell what the press would have confirmed when the button was pressed, and
 * readings taken since then stay available for the next press.
 */
template<class Set>
class PassTracker {
  public:
    struct Minimum {
      Set *set = nullptr; // nullptr if there is no reading to confirm
      uint32_t time = 0;
      uint16_t distance = MAX_SENSOR_VALUE;
      uint16_t index = 0;
    };

    void setWindow(uint32_t windowMs) { mWindowMs = windowMs; }

    /** Allows confirm() for presses that are up to maxAgeMs old. */
    void keepHistory(uint32_t maxAgeMs) {
      // Not longer than the data sets are kept before they are written.
      mHistoryMs = std::min<uint32_t>(mWindowMs + maxAgeMs, MAX_HISTORY_MS);
      mHistory.reserve(mHistoryMs / SLOT_MS + 2);
    }

    /** Tells if add() would have an effect, to skip preparing its arguments. */
    bool needs(uint16_t distance) const {
      return distance > 0 && distance < (mHistoryMs ? MAX_SENSOR_VALUE : mCurrent.distance);
    }

    void add(const Minimum &reading) {
      if (!needs(reading.distance)) {
        return;
      }
      if (mHistoryMs) {
        remember(reading);
      }
      if (reading.distance < mCurrent.distance) {
        mCurrent = reading;
        mChanged = reading.time;
      }
    }

    /** Drops readings that can no longer be confirmed. */
    void expire(uint32_t now) {
      if (mCurrent.set && isExpired(mCurrent, now)) {
        mCurrent = {};
        mChanged = now;
      }
      prune(now);
    }

    const Minimum &current() const { return mCurrent; }

    /** Confirms what is valid now. */
    Minimum confirm(uint32_t now) { return confirm(now, now); }

    /** Confirms what was valid when the button was pressed. */
    Minimum confirm(uint32_t pressedAt, uint32_t now) {
      const auto later = std::find_if(mHistory.begin(), mHistory.end(), [&](const Minimum &reading) {
        return isBefore(pressedAt, reading.time);
      });
      const bool unchanged = !mHistoryMs || !isBefore(pressedAt, mChanged);
      const Minimum confirmed = unchanged ? mCurrent : replay(mHistory.begin(), later, pressedAt);
      mHistory.erase(mHistory.begin(), later);
      mCurrent = replay(mHistory.begin(), mHistory.end(), now);
      mChanged = now;
      return confirmed;
    }

    /** Tells if the set must be kept, because a press may still confirm it. */
    bool holds(const Set *set) const {
      return mCurrent.set == set ||
             std::any_of(mHistory.begin(), mHistory.end(),
                         [set](const Minimum &reading) { return reading.set == set; });
    }

    /** Must be called before a set is deleted that is still held. */
    void forget(const Set *set) {
      if (mCurrent.set == set) {
        mCurrent = {};
      }
      mHistory.erase(std::remove_if(mHistory.begin(), mHistory.end(),
                                    [set](const Minimum &reading) { return reading.set == set; }),
                     mHistory.end());
    }

  private:
    using Iterator = typename std::vector<Minimum>::const_iterator;
    // One reading per slot is enough, a press is not more accurate than this.
    static constexpr uint32_t SLOT_MS = 100;
    static constexpr uint32_t MAX_HISTORY_MS = 11000;

    // The millisecond counter wraps after 49 days.
    static bool isBefore(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) < 0; }

    bool isExpired(const Minimum &reading, uint32_t now) const {
      return isBefore(reading.time + mWindowMs, now);
    }

    void prune(uint32_t now) {
      const auto keep = std::find_if(mHistory.begin(), mHistory.end(), [&](const Minimum &reading) {
        return !isBefore(reading.time + mHistoryMs, now);
      });
      mHistory.erase(mHistory.begin(), keep);
    }

    void remember(const Minimum &reading) {
      if (!mHistory.empty() && mHistory.back().set == reading.set &&
          mHistory.back().time / SLOT_MS == reading.time / SLOT_MS) {
        if (reading.distance < mHistory.back().distance) {
          mHistory.back() = reading;
        }
        return;
      }
      prune(reading.time);
      mHistory.push_back(reading);
    }

    Minimum replay(Iterator first, Iterator last, uint32_t until) const {
      Minimum minimum;
      for (; first != last; ++first) {
        if (minimum.set && isExpired(minimum, first->time)) {
          minimum = {};
        }
        if (first->distance < minimum.distance) {
          minimum = *first;
        }
      }
      return minimum.set && isExpired(minimum, until) ? Minimum{} : minimum;
    }

    uint32_t mWindowMs = 5000;
    uint32_t mHistoryMs = 0;
    uint32_t mChanged = 0;
    Minimum mCurrent;
    std::vector<Minimum> mHistory;
};
