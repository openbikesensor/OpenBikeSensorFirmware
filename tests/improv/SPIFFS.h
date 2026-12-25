#pragma once
#include "FS.h"
#include <map>
constexpr bool FILE_WRITE = true;
struct Storage {
  std::map<String, std::string> files;
  bool full = false;
  int writes = 0;
  String failRename;
  bool exists(const String &path) { return files.count(path); }
  bool remove(const String &path) { return files.erase(path); }
  bool rename(const String &src, const String &dst) {
    if (src == failRename || !exists(src) || exists(dst)) return false;
    files[dst] = files[src];
    return remove(src);
  }
  File open(const String &path, bool write = false) {
    if (write) {
      ++writes;
      files[path].clear();
    }
    return {exists(path) ? &files[path] : nullptr, full};
  }
};
inline Storage SPIFFS;
