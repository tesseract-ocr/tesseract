/**********************************************************************
 * File:        serialis.h  (Formerly serialmac.h)
 * Description: Inline routines and macros for serialisation functions
 * Author:      Phil Cheatle
 *
 * (C) Copyright 1990, Hewlett-Packard Ltd.
 ** Licensed under the Apache License, Version 2.0 (the "License");
 ** you may not use this file except in compliance with the License.
 ** You may obtain a copy of the License at
 ** http://www.apache.org/licenses/LICENSE-2.0
 ** Unless required by applicable law or agreed to in writing, software
 ** distributed under the License is distributed on an "AS IS" BASIS,
 ** WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 ** See the License for the specific language governing permissions and
 ** limitations under the License.
 *
 **********************************************************************/

#ifndef SERIALIS_H
#define SERIALIS_H

#include <tesseract/baseapi.h> // FileReader
#include <cassert>             // for assert
#include <cstddef>             // for size_t
#include <cstdint>             // uint8_t
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>
#include <vector> // std::vector

namespace tesseract {

// Return number of elements of an array.
template <typename T, size_t N>
constexpr size_t countof(T const (&)[N]) noexcept {
  return N;
}

// Function to write a std::vector<char> to a whole file.
// Returns false on failure.
using FileWriter = bool (*)(const std::vector<char> &data, const char *filename);

TESS_API
bool LoadDataFromFile(const char *filename, std::vector<char> *data);
TESS_API
bool SaveDataToFile(const std::vector<char> &data, const char *filename);

// All serialized binary data (traineddata files and their components, lstmf
// files, checkpoints, ...) is little endian, whatever the byte order of the
// host is. kHostIsBigEndian is true if the bytes of each value therefore have
// to be reversed when the value is read or written.
#if (defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && \
     __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__) || \
    defined(__BIG_ENDIAN__)
constexpr bool kHostIsBigEndian = true;
#else
constexpr bool kHostIsBigEndian = false;
#endif

// Reverse the order of bytes in a n byte quantity for big/little-endian switch.
inline void ReverseN(void *ptr, int num_bytes) {
  assert(num_bytes == 1 || num_bytes == 2 || num_bytes == 4 || num_bytes == 8);
  char *cptr = static_cast<char *>(ptr);
  int halfsize = num_bytes / 2;
  for (int i = 0; i < halfsize; ++i) {
    char tmp = cptr[i];
    cptr[i] = cptr[num_bytes - 1 - i];
    cptr[num_bytes - 1 - i] = tmp;
  }
}

// True for the types which can be serialized as they are: the bytes of a
// value are reversed as a whole on a big-endian host, which is wrong for
// a struct or a class.
template <typename T>
constexpr bool kIsSerializableValue = std::is_arithmetic<T>::value || std::is_enum<T>::value;

// Deserialize little-endian data from file.
template <typename T>
bool DeSerialize(FILE *fp, T *data, size_t n = 1) {
  static_assert(kIsSerializableValue<T>, "Serialize the members of a struct one by one");
  if (fread(data, sizeof(T), n, fp) != n) {
    return false;
  }
  if constexpr (kHostIsBigEndian && sizeof(T) > 1) {
    for (size_t i = 0; i < n; ++i) {
      ReverseN(&data[i], sizeof(T));
    }
  }
  return true;
}

// Serialize data to file as little-endian data.
template <typename T>
bool Serialize(FILE *fp, const T *data, size_t n = 1) {
  static_assert(kIsSerializableValue<T>, "Serialize the members of a struct one by one");
  if constexpr (kHostIsBigEndian && sizeof(T) > 1) {
    for (size_t i = 0; i < n; ++i) {
      T value = data[i];
      ReverseN(&value, sizeof(T));
      if (fwrite(&value, sizeof(T), 1, fp) != 1) {
        return false;
      }
    }
    return true;
  } else {
    return fwrite(data, sizeof(T), n, fp) == n;
  }
}

// Simple file class.
// Allows for portable file input from memory and from foreign file systems.
class TESS_API TFile {
public:
  // The class owns memory or other resources and cannot be copied.
  TFile(const TFile &) = delete;
  TFile &operator=(const TFile &) = delete;

  TFile();
  ~TFile();

  // All the Open methods load the whole file into memory for reading.
  // Opens a file with a supplied reader, or nullptr to use the default.
  // Note that mixed read/write is not supported.
  bool Open(const char *filename, FileReader reader);
  // From an existing memory buffer.
  bool Open(const char *data, size_t size);
  // From an open file and an end offset.
  bool Open(FILE *fp, int64_t end_offset);
  // Returns the number of bytes remaining to be read.
  size_t RemainingBytes() const {
    return data_ != nullptr && offset_ < data_->size() ? data_->size() - offset_ : 0;
  }

  // Deserialize data.
  bool DeSerializeSkip(size_t size = 1);
  bool DeSerialize(std::string &data);
  bool DeSerialize(std::vector<char> &data);
  //bool DeSerialize(std::vector<std::string> &data);
  template <typename T>
  bool DeSerialize(T *data, size_t count = 1) {
    static_assert(kIsSerializableValue<T>, "Deserialize the members of a struct one by one");
    return FReadEndian(data, sizeof(T), count) == count;
  }
  template <typename T>
  bool DeSerialize(std::vector<T> &data) {
    uint32_t size;
    if (!DeSerialize(&size)) {
      return false;
    } else if (size == 0) {
      data.clear();
      return true;
    } else if (size > 50000000) {
      // Arbitrarily limit the number of elements to protect against bad data.
      return false;
    } else {
      // The numeric cap alone is not enough: a crafted file could declare
      // tens of millions of elements while carrying only a few trailing
      // bytes, forcing a huge allocation (denial of service) from a tiny
      // input. The declared size must be backed by the bytes that actually
      // remain in the stream. The bound must use the *minimum serialized*
      // size per element, not sizeof(T): a class like RecodedCharID
      // serializes to fewer bytes than its sizeof (5 to 41 vs 44), and a
      // null pointer serializes to a single byte, so a sizeof-based check
      // would reject valid models. The minimum per element is 4 for a
      // string (the uint32 length prefix is present even when empty), 1 for
      // a class or a pointer (a field, or the non-null flag), and exactly
      // sizeof(T) for a plain type.
      constexpr size_t kMinBytesPerElement =
          std::is_same<T, std::string>::value
              ? static_cast<size_t>(4)
              : (std::is_class<T>::value || std::is_pointer<T>::value)
                    ? static_cast<size_t>(1)
                    : sizeof(T);
      if (static_cast<uint64_t>(size) * kMinBytesPerElement >
          RemainingBytes()) {
        return false;
      }
      if constexpr (std::is_same<T, std::string>::value) {
        // Deserialize a string.
        // TODO: optimize.
        data.resize(size);
        for (auto &item : data) {
          if (!DeSerialize(item)) {
            return false;
          }
        }
      } else if constexpr (std::is_class<T>::value) {
        // Deserialize a tesseract class.
        // TODO: optimize.
        data.resize(size);
        for (auto &item : data) {
          if (!item.DeSerialize(this)) {
            return false;
          }
        }
      } else if constexpr (std::is_pointer<T>::value) {
        // Deserialize pointers.
        // TODO: optimize.
        data.resize(size);
        for (uint32_t i = 0; i < size; i++) {
          uint8_t non_null;
          if (!DeSerialize(&non_null)) {
            return false;
          }
          if (non_null) {
            typedef typename std::remove_pointer<T>::type ST;
            auto item = new ST;
            if (!item->DeSerialize(this)) {
              delete item;
              return false;
            }
            data[i] = item;
          }
        }
      } else {
        // Deserialize a non-class.
        // TODO: optimize.
        data.resize(size);
        return DeSerialize(&data[0], size);
      }
      return true;
    }
  }

  // Serialize data.
  bool Serialize(const std::string &data);
  bool Serialize(const std::vector<char> &data);
  template <typename T>
  bool Serialize(const T *data, size_t count = 1) {
    static_assert(kIsSerializableValue<T>, "Serialize the members of a struct one by one");
    return FWriteEndian(data, sizeof(T), count) == count;
  }
  template <typename T>
  bool Serialize(const std::vector<T> &data) {
    // Serialize number of elements first.
    uint32_t size = data.size();
    if (!Serialize(&size)) {
      return false;
    } else if constexpr (std::is_same<T, std::string>::value) {
      // Serialize strings.
      for (auto &&string : data) {
        if (!Serialize(string)) {
          return false;
        }
      }
    } else if constexpr (std::is_class<T>::value) {
      // Serialize a tesseract class.
      for (auto &item : data) {
        if (!item.Serialize(this)) {
          return false;
        }
      }
    } else if constexpr (std::is_pointer<T>::value) {
      // Serialize pointers.
      for (auto &item : data) {
        uint8_t non_null = (item != nullptr);
	if (!Serialize(&non_null)) {
          return false;
	}
        if (non_null) {
          if (!item->Serialize(this)) {
            return false;
	  }
	}
      }
    } else if (size > 0) {
      // Serialize a non-class.
      return Serialize(&data[0], size);
    }
    return true;
  }

  // Skip data.
  bool Skip(size_t count);

  // Reads a line like fgets. Returns nullptr on EOF, otherwise buffer.
  // Reads at most buffer_size bytes, including '\0' terminator, even if
  // the line is longer. Does nothing if buffer_size <= 0.
  char *FGets(char *buffer, int buffer_size);
  // Replicates fread for count little-endian items of size bytes each,
  // returning the number of items read. The bytes of each item are reversed
  // on a big-endian host.
  size_t FReadEndian(void *buffer, size_t size, size_t count);
  // Replicates fread, returning the number of items read. The bytes are
  // copied as they are, so use it only for single bytes.
  size_t FRead(void *buffer, size_t size, size_t count);
  // Resets the TFile as if it has been Opened, but nothing read.
  // Only allowed while reading!
  void Rewind();

  // Open for writing. Either supply a non-nullptr data with OpenWrite before
  // calling FWrite, (no close required), or supply a nullptr data to OpenWrite
  // and call CloseWrite to write to a file after the FWrites.
  void OpenWrite(std::vector<char> *data);
  bool CloseWrite(const char *filename, FileWriter writer);

  // Replicates fwrite, returning the number of items written. The bytes are
  // copied as they are, so use it only for single bytes.
  // To use fprintf, use snprintf and FWrite.
  size_t FWrite(const void *buffer, size_t size, size_t count);
  // Replicates fwrite for count items of size bytes each, which are written
  // as little-endian data, returning the number of items written. The bytes
  // of each item are reversed on a big-endian host.
  size_t FWriteEndian(const void *buffer, size_t size, size_t count);

private:
  // The buffered data from the file.
  std::vector<char> *data_ = nullptr;
  // The number of bytes used so far.
  unsigned offset_ = 0;
  // True if the data_ pointer is owned by *this.
  bool data_is_owned_ = false;
  // True if the TFile is open for writing.
  bool is_writing_ = false;
};

} // namespace tesseract.

#endif
