#include "httpsIdentityStore.h"

#include <cstring>
#include <initializer_list>

namespace {

struct Slot {
  const char *key;
  const char *cert;
};

constexpr Slot slots[] = {
    {"/tls0-key.der", "/tls0-cert.der"},
    {"/tls1-key.der", "/tls1-cert.der"},
};
constexpr Slot legacy = {"/key.der", "/cert.der"};

using Result = HttpsStoreResult;

const Slot &slotFor(uint32_t generation) {
  return slots[(generation - 1) % 2];
}

Result checkActivation(HttpsIdentityStorage &storage, uint32_t &generation) {
  Result result = storage.readGeneration(generation);
  if (result == Result::Ok && generation == 0) return Result::Invalid;
  if (result != Result::Absent) return result;

  // A lost marker and interrupted first provisioning are indistinguishable.
  // Zero capacity detects even empty files without copying private keys.
  for (const Slot &slot : slots) {
    for (const char *path : {slot.key, slot.cert}) {
      uint8_t unused;
      size_t length = 0;
      result = storage.read(path, &unused, 0, length);
      if (result == Result::Ok || result == Result::TooLarge) return Result::MissingGeneration;
      if (result != Result::Absent) return result;
    }
  }
  return Result::Absent;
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
  uint32_t generation = 0;
  Result result = checkActivation(storage, generation);
  if (result == Result::Absent) return readPair(storage, legacy, HttpsIdentityType::Rsa, output);
  if (result != Result::Ok) return result;
  result = readPair(storage, slotFor(generation), HttpsIdentityType::P256, output);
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

  uint32_t generation = 0;
  Result result = checkActivation(storage, generation);
  if (result == Result::Absent) {
    generation = 0;
  } else if (result != Result::Ok) {
    return result;
  }
  if (generation == UINT32_MAX) return Result::GenerationLimit;
  const uint32_t next = generation + 1;

  result = stagePair(storage, slotFor(next), identity, scratch);
  obs_tls_clear_ec(&scratch);
  if (result != Result::Ok) return result;
  return storage.commitGeneration(next);
}
