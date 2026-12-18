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

  Result remove(const char *path) override {
    bool fail = ++mutation == failOnMutation;
    if (fail && !failAfterMutation) return Result::IoError;
    bool removed = files.erase(path);
    if (fail) return Result::IoError;
    return removed ? Result::Ok : Result::Absent;
  }

  Result publish(const char *stagedPath, const char *path) override {
    bool fail = ++mutation == failOnMutation;
    if (fail && !failAfterMutation) return Result::IoError;
    assert(files.count(path) == 0);
    files[path] = files.at(stagedPath);
    files.erase(stagedPath);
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
  storage.readFailure = "/tls0.commit";
  expect(storage, Result::IoError);
  assert(commit(storage, 5) == Result::IoError);
  storage.readFailure = "/tls0-key.der";
  expect(storage, Result::IoError);
  storage.readFailure.clear();
  storage.files["/tls0-cert.der"] = {'E', 3};
  expect(storage, Result::Invalid);
  storage.files.erase("/tls0-cert.der");
  storage.files.erase("/tls0-key.der");
  expect(storage, Result::Incomplete);
  storage.files["/tls0.commit"].pop_back();
  expect(storage, Result::Invalid);
}

static void testInterruptedCommit(FakeStorage original, Type oldType, uint8_t oldId) {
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
      } else {
        expect(interrupted, oldType == Type::None ? Result::Absent : Result::Ok, oldType, oldId);
        assert(commit(interrupted, 4) == Result::Ok);
        expect(interrupted, Result::Ok, Type::P256, 4);
      }
    }
  }
}

int main() {
  testLegacy();
  testProvisionAndSelect();
  FakeStorage original;
  testInterruptedCommit(original, Type::None, 0);
  original.files["/key.der"] = original.files["/cert.der"] = {'R', 1};
  testInterruptedCommit(original, Type::Rsa, 1);
  assert(commit(original, 2) == Result::Ok);
  assert(commit(original, 3) == Result::Ok);
  testInterruptedCommit(original, Type::P256, 3);

  original.readFailure = "/tls0-cert.der";
  assert(commit(original, 4) == Result::IoError);
  expect(original, Result::Ok, Type::P256, 3);
  original.readFailure = "/tls.commit.tmp";
  assert(commit(original, 4) == Result::IoError);
  expect(original, Result::Ok, Type::P256, 3);
}
