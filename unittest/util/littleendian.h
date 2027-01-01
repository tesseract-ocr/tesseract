///////////////////////////////////////////////////////////////////////
// File:        littleendian.h
// Description: Helper to build serialized data for a unit test. Such
//              data is little endian, whatever the byte order of the
//              host is.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#ifndef TESSERACT_UNITTEST_UTIL_LITTLEENDIAN_H_
#define TESSERACT_UNITTEST_UTIL_LITTLEENDIAN_H_

#include "serialis.h" // for kHostIsBigEndian, ReverseN

#include <cstddef>
#include <cstring>
#include <vector>

namespace tesseract {

// Appends count values to data as the serialization code writes them.
template <typename T>
void AppendLittleEndian(std::vector<char> *data, const T *values, size_t count = 1) {
  static_assert(kIsSerializableValue<T>, "Append the members of a struct one by one");
  for (size_t i = 0; i < count; ++i) {
    T value = values[i];
    if (kHostIsBigEndian) {
      ReverseN(&value, sizeof(value));
    }
    const char *bytes = reinterpret_cast<const char *>(&value);
    data->insert(data->end(), bytes, bytes + sizeof(value));
  }
}

// Replaces the bytes at the given offset of data by a value as the
// serialization code writes it. The caller checks the offset.
template <typename T>
void PutLittleEndian(std::vector<char> *data, size_t offset, T value) {
  static_assert(kIsSerializableValue<T>, "Put the members of a struct one by one");
  if (kHostIsBigEndian) {
    ReverseN(&value, sizeof(value));
  }
  std::memcpy(data->data() + offset, &value, sizeof(value));
}

} // namespace tesseract

#endif // TESSERACT_UNITTEST_UTIL_LITTLEENDIAN_H_
