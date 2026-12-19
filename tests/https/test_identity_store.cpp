#include "httpsIdentityStore.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using Result = HttpsStoreResult;
using Type = HttpsIdentityType;

// Model matched pairs as an algorithm byte and an identity byte. DER and
// cryptographic validation are exercised separately by the shared backend probes.
int obs_tls_check_pair(const uint8_t *key, size_t keyLength, const uint8_t *cert,
                       size_t certLength, bool rsa) {
  return keyLength == 2 && certLength == 2 && key[0] == (rsa ? 'R' : 'E') &&
         std::memcmp(key, cert, keyLength) == 0 ? 0 : -1;
}

void obs_tls_clear_ec(obs_tls_ec_identity *identity) {
  std::memset(identity, 0, sizeof(*identity));
}

class FakeStorage : public HttpsIdentityStorage {
public:
  std::map<std::string, std::vector<uint8_t>> files;
  std::string readFailure;
  uint32_t generation = 0;
  bool hasGeneration = false;
  bool generationReadFailure = false;
  unsigned mutation = 0;
  unsigned failOnMutation = 0;
  bool failAfterMutation = false;

  Result read(const char *path, uint8_t *data, size_t capacity, size_t &length) override {
    if (path == readFailure) return Result::IoError;
    auto file = files.find(path);
    if (file == files.end()) return Result::Absent;
    if (file->second.size() > capacity) return Result::TooLarge;
    length = file->second.size();
    std::copy(file->second.begin(), file->second.end(), data);
    return Result::Ok;
  }

  Result write(const char *path, const uint8_t *data, size_t length) override {
    bool fail = ++mutation == failOnMutation;
    if (fail && !failAfterMutation) length /= 2;
    files[path] = {data, data + length};
    return fail ? Result::IoError : Result::Ok;
  }

  Result removeFile(const char *path) override {
    bool fail = ++mutation == failOnMutation;
    if (!fail || failAfterMutation) files.erase(path);
    return fail ? Result::IoError : Result::Ok;
  }

  Result readGeneration(uint32_t &value) override {
    if (generationReadFailure) return Result::IoError;
    if (!hasGeneration) return Result::Absent;
    value = generation;
    return Result::Ok;
  }

  Result commitGeneration(uint32_t value) override {
    bool fail = ++mutation == failOnMutation;
    if (fail && !failAfterMutation) return Result::IoError;
    generation = value;
    hasGeneration = true;
    return fail ? Result::IoError : Result::Ok;
  }
};

static obs_tls_ec_identity ec(uint8_t id) {
  obs_tls_ec_identity identity{};
  identity.key[0] = identity.cert[0] = 'E';
  identity.key[1] = identity.cert[1] = id;
  identity.key_len = identity.cert_len = 2;
  return identity;
}

static Result commit(FakeStorage &storage, uint8_t id) {
  obs_tls_ec_identity scratch = ec(255);
  auto result = commitHttpsIdentity(storage, ec(id), scratch);
  assert(scratch.key_len == 0 && scratch.cert_len == 0 && scratch.key[1] == 0);
  return result;
}

static void expect(FakeStorage &storage, Result status, Type type = Type::None, uint8_t id = 0) {
  uint8_t key[4] = {};
  uint8_t cert[4] = {};
  HttpsIdentityBuffers output{key, sizeof(key), cert, sizeof(cert)};
  output.type = Type::Rsa;
  output.keyLength = output.certLength = 1;
  assert(loadHttpsIdentity(storage, output) == status);
  assert(output.type == type);
  if (status == Result::Ok) {
    assert(output.keyLength == 2 && output.certLength == 2);
    assert(key[0] == (type == Type::Rsa ? 'R' : 'E'));
    assert(key[0] == cert[0] && key[1] == id && cert[1] == id);
  } else {
    assert(output.keyLength == 0 && output.certLength == 0);
  }
}

static void testLegacy() {
  FakeStorage storage;
  expect(storage, Result::Absent);
  storage.files["/key.der"] = {'R', 1};
  expect(storage, Result::Incomplete);
  storage.files["/cert.der"] = {'R', 2};
  expect(storage, Result::Invalid);
  storage.files["/cert.der"] = {};
  expect(storage, Result::Invalid);
  storage.files["/cert.der"] = std::vector<uint8_t>(5);
  expect(storage, Result::TooLarge);
  storage.files["/cert.der"] = {'R', 1};
  storage.readFailure = "/key.der";
  expect(storage, Result::IoError);
  storage.readFailure.clear();
  const auto original = storage.files;
  expect(storage, Result::Ok, Type::Rsa, 1);
  assert(storage.files == original);
}

static void testProvisionAndSelect() {
  FakeStorage storage;
  assert(commit(storage, 2) == Result::Ok);
  expect(storage, Result::Ok, Type::P256, 2);
  storage.files["/key.der"] = storage.files["/cert.der"] = {'R', 1};
  storage.files["/config.json"] = {1, 2, 3};
  expect(storage, Result::Ok, Type::P256, 2);
  obs_tls_ec_identity invalid = ec(3);
  invalid.cert[1] = 4;
  obs_tls_ec_identity scratch{};
  const auto original = storage.files;
  assert(commitHttpsIdentity(storage, invalid, scratch) == Result::Invalid);
  invalid.key_len = sizeof(invalid.key) + 1;
  assert(commitHttpsIdentity(storage, invalid, scratch) == Result::TooLarge);
  assert(storage.files == original);
  assert(commit(storage, 3) == Result::Ok);
  expect(storage, Result::Ok, Type::P256, 3);
  assert(commit(storage, 4) == Result::Ok);
  expect(storage, Result::Ok, Type::P256, 4);
  for (const char *path : {"/key.der", "/cert.der", "/config.json"}) {
    assert(storage.files.at(path) == original.at(path));
  }
  storage.generationReadFailure = true;
  expect(storage, Result::IoError);
  assert(commit(storage, 5) == Result::IoError);
  storage.generationReadFailure = false;
  storage.readFailure = "/tls0-key.der";
  expect(storage, Result::IoError);
  storage.readFailure.clear();
  storage.files["/tls0-cert.der"] = {'E', 3};
  expect(storage, Result::Invalid);
  storage.files.erase("/tls0-cert.der");
  storage.files.erase("/tls0-key.der");
  expect(storage, Result::Incomplete);
  storage.generation = 0;
  expect(storage, Result::Retired);
  assert(commit(storage, 5) == Result::Retired);
  storage.generation = UINT32_MAX;
  assert(commit(storage, 5) == Result::GenerationLimit);
}

static void expectBlocked(FakeStorage &storage, Result status) {
  const auto original = storage.files;
  const unsigned mutations = storage.mutation;
  expect(storage, status);
  assert(commit(storage, 9) == status);
  assert(storage.files == original && storage.mutation == mutations && !storage.hasGeneration);
}

static void testMissingGeneration() {
  for (bool legacy : {false, true}) {
    FakeStorage base;
    if (legacy) base.files["/key.der"] = base.files["/cert.der"] = {'R', 1};
    for (const char *prefix : {"/tls0-", "/tls1-"}) {
      FakeStorage storage = base;
      for (const char *suffix : {"key.der", "cert.der"}) {
        const std::string path = std::string(prefix) + suffix;
        FakeStorage single = base;
        single.readFailure = path;
        expectBlocked(single, Result::IoError);
        single.readFailure.clear();
        single.files[path] = {};
        expectBlocked(single, Result::MissingGeneration);
        single.files[path].resize(4096);
        expectBlocked(single, Result::MissingGeneration);
        storage.files[path] = {'E', 2};
      }
      expectBlocked(storage, Result::MissingGeneration);
    }
    assert(commit(base, 2) == Result::Ok);
    assert(commit(base, 3) == Result::Ok);
    base.hasGeneration = false;
    expectBlocked(base, Result::MissingGeneration);
    base.hasGeneration = true;
    expect(base, Result::Ok, Type::P256, 3);
  }
}

static void testInterruptedCommit(const FakeStorage &original, uint8_t previousId = 0) {
  FakeStorage successful = original;
  successful.mutation = 0;
  assert(commit(successful, 4) == Result::Ok);
  for (unsigned step = 1; step <= successful.mutation; ++step) {
    for (bool after : {false, true}) {
      FakeStorage interrupted = original;
      interrupted.mutation = 0;
      interrupted.failOnMutation = step;
      interrupted.failAfterMutation = after;
      assert(commit(interrupted, 4) == Result::IoError);
      if (step == successful.mutation && after) {
        expect(interrupted, Result::Ok, Type::P256, 4);
      } else if (!original.hasGeneration) {
        expectBlocked(interrupted, Result::MissingGeneration);
      } else {
        expect(interrupted, Result::Ok, Type::P256, previousId);
        assert(commit(interrupted, 4) == Result::Ok);
        expect(interrupted, Result::Ok, Type::P256, 4);
      }
    }
  }
}

static Result recover(FakeStorage &storage) {
  obs_tls_ec_identity scratch = ec(255);
  const auto status = recoverRetiredHttpsIdentity(storage, ec(9), scratch);
  assert(!scratch.key_len && !scratch.cert_len && !scratch.key[1]);
  return status;
}

static void testRetirement(FakeStorage original, Type type, uint8_t id) {
  original.files["/cfg.obs"] = {42};
  original.mutation = 0;
  assert(recover(original) == Result::Invalid);
  assert(original.mutation == 0);
  FakeStorage done = original;
  assert(retireHttpsIdentity(done) == Result::Ok);
  assert(done.mutation == 7); // Marker and all six paths, including missing files.
  assert(done.files.size() == 1 && done.files.at("/cfg.obs") == original.files.at("/cfg.obs"));
  expect(done, Result::Retired);
  for (unsigned step = 1; step <= done.mutation; ++step) {
    for (bool after : {false, true}) {
      FakeStorage interrupted = original;
      interrupted.failOnMutation = step;
      interrupted.failAfterMutation = after;
      assert(retireHttpsIdentity(interrupted) == Result::IoError);
      if (step == 1 && !after) {
        expect(interrupted, Result::Ok, type, id);
        assert(interrupted.files == original.files);
      } else {
        expect(interrupted, Result::Retired);
        const auto count = interrupted.mutation;
        assert(commit(interrupted, 8) == Result::Retired);
        if (interrupted.files != done.files) assert(recover(interrupted) == Result::Retired);
        assert(interrupted.mutation == count);
      }
      assert(retireHttpsIdentity(interrupted) == Result::Ok);
      assert(interrupted.files == done.files);
      expect(interrupted, Result::Retired);
      assert(recover(interrupted) == Result::Ok);
      expect(interrupted, Result::Ok, Type::P256, 9);
    }
  }

  // Formatting SPIFFS leaves NVS intact. Even a downgrade creating RSA
  // credentials must not override retirement in the native listener.
  done.files.clear();
  expect(done, Result::Retired);
  done.files["/key.der"] = done.files["/cert.der"] = {'R', 7};
  expect(done, Result::Retired);
  assert(recover(done) == Result::Retired);
  assert(retireHttpsIdentity(done) == Result::Ok);
  done.mutation = 0;
  for (unsigned step = 1; step <= 3; ++step) {
    for (bool after : {false, true}) {
      FakeStorage interrupted = done;
      interrupted.failOnMutation = step;
      interrupted.failAfterMutation = after;
      assert(recover(interrupted) == Result::IoError);
      if (step == 3 && after) {
        expect(interrupted, Result::Ok, Type::P256, 9);
        assert(recover(interrupted) == Result::Invalid);
      } else {
        expect(interrupted, Result::Retired);
        assert(recover(interrupted) == Result::Retired);
        assert(retireHttpsIdentity(interrupted) == Result::Ok);
        assert(recover(interrupted) == Result::Ok);
        expect(interrupted, Result::Ok, Type::P256, 9);
      }
    }
  }
}

static void testRetirementErrors() {
  FakeStorage storage;
  storage.files["/key.der"] = storage.files["/cert.der"] = {'R', 1};
  storage.files["/tls1-key.der"] = {'E'};
  storage.generationReadFailure = true;
  assert(retireHttpsIdentity(storage) == Result::IoError);
  assert(recover(storage) == Result::IoError);
  assert(storage.mutation == 0);
  storage.generationReadFailure = false;
  expectBlocked(storage, Result::MissingGeneration);
  assert(recover(storage) == Result::MissingGeneration);
  assert(storage.mutation == 0);

  // Only an explicit discard can retire an unpublished slot.
  assert(retireHttpsIdentity(storage) == Result::Ok);
  assert(storage.files.empty());
  expect(storage, Result::Retired);
  const auto count = storage.mutation;
  for (const char *path : {"/key.der", "/cert.der", "/tls0-key.der", "/tls0-cert.der",
                           "/tls1-key.der", "/tls1-cert.der"}) {
    storage.readFailure = path;
    assert(recover(storage) == Result::IoError);
    storage.readFailure.clear();
    storage.files[path] = {};
    assert(recover(storage) == Result::Retired);
    storage.files.clear();
    assert(storage.mutation == count);
  }
  assert(recover(storage) == Result::Ok);
  expect(storage, Result::Ok, Type::P256, 9);
}

int main() {
  testLegacy();
  testRetirementErrors();
  testMissingGeneration();
  testProvisionAndSelect();
  FakeStorage original;
  testInterruptedCommit(original);
  original.files["/key.der"] = original.files["/cert.der"] = {'R', 1};
  testInterruptedCommit(original);
  testRetirement(original, Type::Rsa, 1);
  assert(commit(original, 2) == Result::Ok);
  testInterruptedCommit(original, 2);
  testRetirement(original, Type::P256, 2);
  assert(commit(original, 3) == Result::Ok);
  testInterruptedCommit(original, 3);
  testRetirement(original, Type::P256, 3);

  original.readFailure = "/tls0-cert.der";
  assert(commit(original, 4) == Result::IoError);
  expect(original, Result::Ok, Type::P256, 3);
}
