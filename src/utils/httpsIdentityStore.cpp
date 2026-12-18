#include "httpsIdentityStore.h"

#include <cstring>

namespace {

struct Slot {
  const char *key;
  const char *cert;
  const char *marker;
};

constexpr Slot slots[] = {
    {"/tls0-key.der", "/tls0-cert.der", "/tls0.commit"},
    {"/tls1-key.der", "/tls1-cert.der", "/tls1.commit"},
};
constexpr Slot legacy = {"/key.der", "/cert.der", nullptr};
constexpr char stagedMarker[] = "/tls.commit.tmp";

using Result = HttpsStoreResult;

// Each marker contains a little-endian generation and its bitwise complement.
struct Marker {
  uint8_t bytes[8];

  explicit Marker(uint32_t generation = 0) : bytes{} {
    for (unsigned i = 0; i < 4; ++i) {
      bytes[i] = static_cast<uint8_t>(generation >> (8 * i));
      bytes[i + 4] = static_cast<uint8_t>(~bytes[i]);
    }
  }

  uint32_t generation() const {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) {
      if ((bytes[i] ^ bytes[i + 4]) != 0xff) return 0;
      value |= static_cast<uint32_t>(bytes[i]) << (8 * i);
    }
    return value;
  }
};

struct Selection {
  unsigned slot = 0;
  uint32_t generation = 0;
};

Result readMarker(HttpsIdentityStorage &storage, const char *path, Marker &marker) {
  size_t length = 0;
  Result result = storage.read(path, marker.bytes, sizeof(marker.bytes), length);
  if (result == Result::TooLarge ||
      (result == Result::Ok && (length != sizeof(marker.bytes) || marker.generation() == 0))) {
    return Result::Invalid;
  }
  return result;
}

Result selectSlot(HttpsIdentityStorage &storage, Selection &selection) {
  for (unsigned i = 0; i < 2; ++i) {
    Marker marker;
    Result result = readMarker(storage, slots[i].marker, marker);
    if (result == Result::Absent) continue;
    if (result != Result::Ok) return result;
    uint32_t generation = marker.generation();
    if (generation == selection.generation) return Result::Invalid;
    if (generation > selection.generation) {
      selection.slot = i;
      selection.generation = generation;
    }
  }
  return Result::Ok;
}

Result readPair(HttpsIdentityStorage &storage, const Slot &slot, HttpsIdentityType type,
                HttpsIdentityBuffers &output) {
  size_t keyLength = 0;
  size_t certLength = 0;
  Result key = storage.read(slot.key, output.key, output.keyCapacity, keyLength);
  if (key != Result::Ok && key != Result::Absent) return key;
  Result cert = storage.read(slot.cert, output.cert, output.certCapacity, certLength);
  if (cert != Result::Ok && cert != Result::Absent) return cert;
  if (key == Result::Absent && cert == Result::Absent) return Result::Absent;
  if (key == Result::Absent || cert == Result::Absent) return Result::Incomplete;
  if (obs_tls_check_pair(output.key, keyLength, output.cert, certLength,
                         type == HttpsIdentityType::Rsa) != 0) {
    return Result::Invalid;
  }
  output.keyLength = keyLength;
  output.certLength = certLength;
  output.type = type;
  return Result::Ok;
}

Result stagePair(HttpsIdentityStorage &storage, const Slot &slot, const obs_tls_ec_identity &identity,
                 obs_tls_ec_identity &scratch) {
  Result result = storage.write(slot.key, identity.key, identity.key_len);
  if (result != Result::Ok) return result;
  result = storage.write(slot.cert, identity.cert, identity.cert_len);
  if (result != Result::Ok) return result;
  HttpsIdentityBuffers output{scratch.key, sizeof(scratch.key), scratch.cert, sizeof(scratch.cert)};
  result = readPair(storage, slot, HttpsIdentityType::P256, output);
  if (result != Result::Ok) return result == Result::Absent ? Result::Incomplete : result;
  if (output.keyLength != identity.key_len || output.certLength != identity.cert_len ||
      std::memcmp(output.key, identity.key, identity.key_len) != 0 ||
      std::memcmp(output.cert, identity.cert, identity.cert_len) != 0) {
    return Result::Invalid;
  }
  return Result::Ok;
}

} // namespace

HttpsStoreResult loadHttpsIdentity(HttpsIdentityStorage &storage, HttpsIdentityBuffers &output) {
  output.keyLength = output.certLength = 0;
  output.type = HttpsIdentityType::None;
  Selection selection;
  Result result = selectSlot(storage, selection);
  if (result != Result::Ok) return result;
  if (selection.generation == 0) return readPair(storage, legacy, HttpsIdentityType::Rsa, output);
  result = readPair(storage, slots[selection.slot], HttpsIdentityType::P256, output);
  return result == Result::Absent ? Result::Incomplete : result;
}

HttpsStoreResult commitHttpsIdentity(HttpsIdentityStorage &storage, const obs_tls_ec_identity &identity,
                                     obs_tls_ec_identity &scratch) {
  if (&identity == &scratch) return Result::Invalid;
  obs_tls_clear_ec(&scratch);
  if (identity.key_len > sizeof(identity.key) || identity.cert_len > sizeof(identity.cert)) {
    return Result::TooLarge;
  }
  if (obs_tls_check_pair(identity.key, identity.key_len, identity.cert, identity.cert_len, false) != 0) {
    return Result::Invalid;
  }

  Selection selection;
  Result result = selectSlot(storage, selection);
  if (result != Result::Ok) return result;
  if (selection.generation == UINT32_MAX) return Result::GenerationLimit;
  const Slot &target = slots[selection.generation == 0 ? 0 : 1 - selection.slot];

  // Remove only the inactive slot's marker. Its files can now be overwritten
  // without affecting the identity selected after a reset.
  result = storage.remove(target.marker);
  if (result != Result::Ok && result != Result::Absent) return result;
  result = stagePair(storage, target, identity, scratch);
  obs_tls_clear_ec(&scratch);
  if (result != Result::Ok) return result;

  const Marker marker(selection.generation + 1);
  result = storage.write(stagedMarker, marker.bytes, sizeof(marker.bytes));
  if (result != Result::Ok) return result;
  Marker reloaded;
  result = readMarker(storage, stagedMarker, reloaded);
  if (result != Result::Ok) return result == Result::Absent ? Result::Incomplete : result;
  if (reloaded.generation() != marker.generation()) return Result::Invalid;
  return storage.publish(stagedMarker, target.marker);
}
