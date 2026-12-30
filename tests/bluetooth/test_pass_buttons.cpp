// g++ -std=c++17 -Isrc tests/bluetooth/test_pass_buttons.cpp -o /tmp/test_buttons && /tmp/test_buttons
#include "bluetooth/PassButtonProtocol.h"
#include "bluetooth/StartCondition.h"
#include <cassert>

static void testShutter() {
  const uint8_t up[] = {0, 0};
  const uint8_t volumeUp[] = {0xe9, 0};
  const uint8_t enter[] = {0, 0, 0x28, 0, 0, 0, 0, 0};
  const uint8_t noKeys[8] = {};

  HidPress button;
  assert(!button.report(0, up, sizeof(up), 0)); // initial state
  assert(!button.report(0, volumeUp, sizeof(volumeUp), 10));
  assert(!button.report(0, volumeUp, sizeof(volumeUp), 20)); // held
  assert(button.report(0, up, sizeof(up), 30)); // released
  assert(!button.report(0, up, sizeof(up), 40));

  // The same press repeated for another operating system counts once.
  assert(!button.report(1, enter, sizeof(enter), 50));
  assert(!button.report(1, noKeys, sizeof(noKeys), 60));
  // The next real press counts again.
  assert(!button.report(0, volumeUp, sizeof(volumeUp), 1000));
  assert(!button.report(1, enter, sizeof(enter), 1010)); // both at once
  assert(!button.report(0, up, sizeof(up), 1020));
  assert(button.report(1, noKeys, sizeof(noKeys), 1030));

  // Held as long as the long press of an OBS Remote
  assert(!button.report(0, volumeUp, sizeof(volumeUp), 10000));
  assert(button.report(0, up, sizeof(up), 11999));
  assert(!button.wasLong());
  assert(!button.report(0, volumeUp, sizeof(volumeUp), 20000));
  assert(!button.report(0, volumeUp, sizeof(volumeUp), 21000));
  assert(button.report(0, up, sizeof(up), 22000));
  assert(button.wasLong() && button.duration() == 2000);

  // A connection lost while pressed must not cause a press later.
  assert(!button.report(0, volumeUp, sizeof(volumeUp), 30000));
  button.disconnected();
  assert(!button.report(0, up, sizeof(up), 31000));

  assert(!button.report(HidPress::MAX_REPORTS, volumeUp, sizeof(volumeUp), 4000));
  assert(!button.report(HidPress::MAX_REPORTS, up, sizeof(up), 4010));

  // The millisecond counter wraps after 49 days.
  HidPress wrapping;
  assert(!wrapping.report(0, volumeUp, sizeof(volumeUp), UINT32_MAX - 20));
  assert(wrapping.report(0, up, sizeof(up), UINT32_MAX - 10));
  assert(!wrapping.report(0, volumeUp, sizeof(volumeUp), 400));
  assert(wrapping.report(0, up, sizeof(up), 410));
}

static void testRemote() {
  using namespace remote;
  Event event{};
  const uint8_t press[] = {0x01, 0x07, 0x34, 0x12, 0xff};
  assert(parseEvent(press, 4, event));
  assert(event.type == ShortPress && event.sequence == 7 && event.ageMs == 0x1234);
  assert(parseEvent(press, 5, event)); // appended fields are ignored
  assert(!parseEvent(press, 3, event));
  const uint8_t noSequence[] = {0x01, 0, 0, 0};
  assert(!parseEvent(noSequence, 4, event));

  // See docs/software/firmware/bluetooth_services.md
  const std::array<uint8_t, 6> confirmed{0x01, 0x07, 0x84, 0x00, 0x00, 0x00};
  assert(encodeFeedback({Result::PassConfirmed, 7, 132}) == confirmed);
  const std::array<uint8_t, 6> noReading{0x01, 0x00, 0xff, 0xff, 0x00, 0x00};
  assert(encodeFeedback({Result::PassConfirmed, 0, NO_DISTANCE}) == noReading);

  // Presses are valid for 5 s.
  assert(!isTooOld({ShortPress, 7, 0}));
  assert(!isTooOld({ShortPress, 7, 5000}));
  assert(isTooOld({ShortPress, 7, 5001}));

  RepeatFilter filter;
  assert(!filter.isRepeat({ShortPress, 7, 0}, 1000));
  assert(filter.isRepeat({ShortPress, 7, 800}, 1800));
  assert(!filter.isRepeat({LongPress, 7, 0}, 1900));
  assert(!filter.isRepeat({ShortPress, 8, 0}, 2000));
  // After a restart the remote may use the same sequence for a new press.
  assert(!filter.isRepeat({ShortPress, 8, 0}, 2000 + REPEAT_WINDOW_MS));
  // Repetitions are recognized for 10 s.
  assert(!filter.isRepeat({ShortPress, 9, 0}, 20000));
  assert(filter.isRepeat({ShortPress, 9, 4900}, 29999));
  assert(!filter.isRepeat({ShortPress, 9, 0}, 30000));

  assert(!isBatteryLow(0));
  assert(!isBatteryLow(0x000e)); // other faults
  assert(isBatteryLow(0x0010));
  assert(isBatteryLow(0x0011));
  assert(isBatteryLow(0x0001));
}

static void testActions() {
  using namespace remote;
  assert(actionOf(ShortPress, true) == Result::GpsSkipped);
  assert(actionOf(LongPress, true) == Result::ConfigMode);
  assert(actionOf(ShortPress, false) == Result::PassConfirmed);
  assert(actionOf(LongPress, false) == Result::PassConfirmed);
  assert(actionOf(0x03, true) == Result::NoFunction); // unknown type
  assert(actionOf(0x03, false) == Result::NoFunction);

  const std::array<uint8_t, 6> skipped{0x02, 0x09, 0xff, 0xff, 0x00, 0x00};
  assert(encodeFeedback({Result::GpsSkipped, 9, NO_DISTANCE}) == skipped);
  const std::array<uint8_t, 6> restart{0x03, 0x08, 0xff, 0xff, 0x00, 0x00};
  assert(encodeFeedback({Result::ConfigMode, 8, NO_DISTANCE}) == restart);
}

static void testStateChange() {
  using namespace remote;
  // Short presses count from their release, long ones began 2 s before that.
  assert(beganAt({ShortPress, 1, 300}, 10000) == 9700);
  assert(beganAt({LongPress, 1, 300}, 10000) == 7700);

  const uint32_t recording = 20000;
  assert(beganBeforeRecording(19000, recording));
  assert(beganBeforeRecording(20499, recording)); // the rider could not know yet
  assert(!beganBeforeRecording(20500, recording));
  // Held since before the recording, recognized during it
  assert(beganBeforeRecording(beganAt({LongPress, 1, 100}, 21900), recording));
  assert(!beganBeforeRecording(beganAt({LongPress, 1, 100}, 22600), recording));
  // The millisecond counter wraps after 49 days.
  assert(beganBeforeRecording(UINT32_MAX - 5, UINT32_MAX - 3));
  assert(!beganBeforeRecording(600, UINT32_MAX - 3));

  const std::array<uint8_t, 4> recordingState{0x04, 0x00, 0x00, 0x00};
  assert(encodeState(STATE_RECORDING, 0) == recordingState);
  const std::array<uint8_t, 4> off{0x06, 0x00, 0x2c, 0x01};
  assert(encodeState(STATE_RECORDING | STATE_SWITCHING_OFF, 300) == off);
}

static void testStart() {
  // With a wired button only the fix counts.
  StartCondition wired(false);
  assert(!wired.update(false, -1, false, 0));
  assert(!wired.isButtonMissing());
  assert(wired.update(true, -1, false, 10));

  // Without one, a wireless button is needed as well, in any order.
  StartCondition wireless(true);
  assert(!wireless.update(true, 0, false, 0));
  assert(wireless.isButtonMissing());
  assert(!wireless.update(false, -1, true, 10));
  assert(!wireless.isButtonMissing());
  assert(!wireless.update(true, 0, false, 20)); // connection lost again
  assert(wireless.update(true, 0, true, 30));
}

static void testStartWhileRiding() {
  // Faster than 10 km/h for 5 s, across the overflow of millis()
  const uint32_t begin = UINT32_MAX - 1000;
  StartCondition start(true);
  assert(!start.update(true, 10.1, false, begin));
  assert(!start.update(true, 25, false, begin + 4999));
  assert(start.update(true, 25, false, begin + 5000));

  // Too slow, an unknown speed or a lost fix begins anew.
  for (int reason = 0; reason < 3; ++reason) {
    StartCondition again(true);
    assert(!again.update(true, 20, false, 1000));
    assert(!again.update(reason != 2, reason == 0 ? 10 : reason == 1 ? -1 : 20, false, 5000));
    assert(!again.update(true, 20, false, 5500));
    assert(!again.update(true, 20, false, 10499));
    assert(again.update(true, 20, false, 10500));
  }

  // Speed does not replace the fix.
  StartCondition noFix(true);
  assert(!noFix.update(false, 20, false, 0));
  assert(!noFix.update(false, 20, false, 60000));
}

static void testNoButton() {
  assert(!hasNoButton(true, false)); // the default: a wired button
  assert(!hasNoButton(true, true));
  assert(!hasNoButton(false, true)); // wireless only
  assert(hasNoButton(false, false)); // nothing to confirm a pass with
}

int main() {
  testNoButton();
  testShutter();
  testRemote();
  testActions();
  testStateChange();
  testStart();
  testStartWhileRiding();
}
