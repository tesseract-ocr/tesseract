/******************************************************************************
 ** Filename:    adaptive.c
 ** Purpose:     Adaptive matcher.
 ** Author:      Dan Johnson
 **
 ** (c) Copyright Hewlett-Packard Company, 1988.
 ** Licensed under the Apache License, Version 2.0 (the "License");
 ** you may not use this file except in compliance with the License.
 ** You may obtain a copy of the License at
 ** http://www.apache.org/licenses/LICENSE-2.0
 ** Unless required by applicable law or agreed to in writing, software
 ** distributed under the License is distributed on an "AS IS" BASIS,
 ** WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 ** See the License for the specific language governing permissions and
 ** limitations under the License.
 ******************************************************************************/

#include "adaptive.h"

#include "classify.h"
#include "tesserrstream.h" // for tesserr

#include <cassert>
#include <cstddef> // for offsetof
#include <cstdio>
#include <cstring> // for memcpy
#include <vector>

namespace tesseract {

// The file of adapted templates holds the binary images of structs with
// pointer members. The readers allocate whatever those members point to and
// ignore the stored values, so the writers must not dump the structs as they
// are in memory: that would put heap addresses of the running process into
// the file. They start from an image of zeros instead (which also covers the
// padding bytes) and use this helper to copy the plain members into it, so
// the file format is unchanged.
template <typename T>
static void CopyToImage(std::vector<char> &Image, size_t Offset, const T &Member) {
  memcpy(&Image[Offset], &Member, sizeof(Member));
}

/*----------------------------------------------------------------------------
              Public Code
----------------------------------------------------------------------------*/
/*---------------------------------------------------------------------------*/
/**
 * This routine adds a new adapted class to an existing
 * set of adapted templates.
 *
 * @param Templates set of templates to add new class to
 * @param Class new class to add to templates
 * @param ClassId class id to associate with new class
 *
 * @note Globals: none
 */
bool AddAdaptedClass(ADAPT_TEMPLATES_STRUCT *Templates, ADAPT_CLASS_STRUCT *Class, CLASS_ID ClassId) {
  assert(Templates != nullptr);
  assert(Class != nullptr);
  assert(Class->NumPermConfigs == 0);

  // ClassId indexes the fixed-size Templates->Class[] array, so reject an
  // out-of-range id instead of writing out of bounds below.
  if (!LegalClassId(ClassId)) {
    tesserr << "Error: illegal class id " << ClassId << " in AddAdaptedClass\n";
    delete Class;
    return false;
  }

  auto IntClass = new INT_CLASS_STRUCT(1);
  // Adapted classes have no font set: their configs are not listed in the
  // fontset table (see GetFontinfoId for the font of an adapted config).
  IntClass->font_set_id = -1;
  if (!AddIntClass(Templates->Templates, ClassId, IntClass)) {
    delete IntClass;
    delete Class;
    return false;
  }

  assert(Templates->Class[ClassId] == nullptr);
  Templates->Class[ClassId] = Class;

  return true;
} /* AddAdaptedClass */

/*---------------------------------------------------------------------------*/

PERM_CONFIG_STRUCT::~PERM_CONFIG_STRUCT() {
  delete[] Ambigs;
}

ADAPT_CLASS_STRUCT::ADAPT_CLASS_STRUCT() :
  NumPermConfigs(0),
  MaxNumTimesSeen(0),
  PermProtos(NewBitVector(MAX_NUM_PROTOS)),
  PermConfigs(NewBitVector(MAX_NUM_CONFIGS)),
  TempProtos(NIL_LIST) {
  zero_all_bits(PermProtos, WordsInVectorOfSize(MAX_NUM_PROTOS));
  zero_all_bits(PermConfigs, WordsInVectorOfSize(MAX_NUM_CONFIGS));
}

ADAPT_CLASS_STRUCT::~ADAPT_CLASS_STRUCT() {
  for (int i = 0; i < MAX_NUM_CONFIGS; i++) {
    if (ConfigIsPermanent(this, i) && PermConfigFor(this, i) != nullptr) {
      delete PermConfigFor(this, i);
    } else if (!ConfigIsPermanent(this, i) && TempConfigFor(this, i) != nullptr) {
      delete TempConfigFor(this, i);
    }
  }
  FreeBitVector(PermProtos);
  FreeBitVector(PermConfigs);
  auto list = TempProtos;
  while (list != nullptr) {
    delete reinterpret_cast<TEMP_PROTO_STRUCT *>(list->node);
    list = pop(list);
  }
}

/// Constructor for adapted templates.
/// Add an empty class for each char in unicharset to the newly created templates.
/// The unicharset must not have more than MAX_NUM_CLASSES entries, as a unichar
/// id indexes the fixed-size class arrays. If it does, the construction fails:
/// the object is left unusable and valid() returns false, so callers have to
/// check it.
ADAPT_TEMPLATES_STRUCT::ADAPT_TEMPLATES_STRUCT(UNICHARSET &unicharset) :
  Templates(new INT_TEMPLATES_STRUCT), NumNonEmptyClasses(0), NumPermClasses(0) {
  // Insert an empty class for each unichar id in unicharset.
  // Class is value-initialized to nullptr in-class.
  for (unsigned i = 0; i < unicharset.size(); i++) {
    if (!AddAdaptedClass(this, new ADAPT_CLASS_STRUCT, i)) {
      // A rejected ClassId i means the classes 0..NumClasses-1 were stored
      // successfully. The destructor skips the Class[] cleanup once Templates
      // is set to nullptr below, so free them here.
      for (unsigned j = 0; j < Templates->NumClasses; j++) {
        delete Class[j];
      }
      delete Templates;
      Templates = nullptr;
      return;
    }
  }
}

ADAPT_TEMPLATES_STRUCT::~ADAPT_TEMPLATES_STRUCT() {
  if (Templates != nullptr) {
    // NumClasses comes from an untrusted file, so never trust it to bound
    // the loop over the fixed-size Class[] array.
    for (unsigned i = 0; i < (Templates)->NumClasses && i < MAX_NUM_CLASSES; i++) {
      delete Class[i];
    }
    delete Templates;
  }
}

// Returns FontinfoId of the given config of the given adapted class.
int Classify::GetFontinfoId(ADAPT_CLASS_STRUCT *Class, uint8_t ConfigId) {
  return (ConfigIsPermanent(Class, ConfigId) ? PermConfigFor(Class, ConfigId)->FontinfoId
                                             : TempConfigFor(Class, ConfigId)->FontinfoId);
}

/// This constructor allocates and returns a new temporary config.
///
/// @param MaxProtoId  max id of any proto in new config
/// @param FontinfoId font information from pre-trained templates
TEMP_CONFIG_STRUCT::TEMP_CONFIG_STRUCT(int maxProtoId, int fontinfoId) :
  NumTimesSeen(1),
  ProtoVectorSize(WordsInVectorOfSize(maxProtoId + 1)),
  MaxProtoId(maxProtoId),
  Protos(NewBitVector(maxProtoId + 1)),
  FontinfoId(fontinfoId) {
  zero_all_bits(Protos, ProtoVectorSize);
}

TEMP_CONFIG_STRUCT::~TEMP_CONFIG_STRUCT() {
  FreeBitVector(Protos);
}

/*---------------------------------------------------------------------------*/
/**
 * This routine prints a summary of the adapted templates
 *  in Templates to File.
 *
 * @param File    open text file to print Templates to
 * @param Templates adapted templates to print to File
 *
 * @note Globals: none
 */
void Classify::PrintAdaptedTemplates(FILE *File, ADAPT_TEMPLATES_STRUCT *Templates) {
  INT_CLASS_STRUCT *IClass;
  ADAPT_CLASS_STRUCT *AClass;

  fprintf(File, "\n\nSUMMARY OF ADAPTED TEMPLATES:\n\n");
  fprintf(File, "Num classes = %d;  Num permanent classes = %d\n\n", Templates->NumNonEmptyClasses,
          Templates->NumPermClasses);
  fprintf(File, "   Id  NC NPC  NP NPP\n");
  fprintf(File, "------------------------\n");

  for (unsigned i = 0; i < (Templates->Templates)->NumClasses; i++) {
    IClass = Templates->Templates->Class[i];
    AClass = Templates->Class[i];
    if (!IsEmptyAdaptedClass(AClass)) {
      fprintf(File, "%5u  %s %3d %3d %3d %3zd\n", i, unicharset.id_to_unichar(i), IClass->NumConfigs,
              AClass->NumPermConfigs, IClass->NumProtos,
              IClass->NumProtos - count(AClass->TempProtos));
    }
  }
  fprintf(File, "\n");

} /* PrintAdaptedTemplates */

/*---------------------------------------------------------------------------*/
// Returns the font id of the current classifier for a font id which was
// saved with an adapted config. The id from the file indexes the font table
// of the classifier which saved it, so it is unknown here if that table has
// no such font or if the current classifier does not have that font.
static int MapFontinfoId(int font_id, const std::vector<int> &font_id_map) {
  if (font_id == kBlankFontinfoId) {
    return font_id;
  }
  if (font_id < 0 || static_cast<size_t>(font_id) >= font_id_map.size()) {
    return kUnknownFontinfoId;
  }
  return font_id_map[font_id];
}

/*---------------------------------------------------------------------------*/
/**
 * Read an adapted class description from file and return
 * a ptr to the adapted class.
 *
 * @param fp open file to read adapted class from
 * @param font_id_map if not nullptr, the font ids of the current classifier
 *        for the font ids of the classifier which saved the class. They
 *        replace the font ids of the configs.
 * @return Ptr to new adapted class, or nullptr if the file is truncated or
 *         has invalid data.
 *
 * @note Globals: none
 */
ADAPT_CLASS_STRUCT *ReadAdaptedClass(TFile *fp, const std::vector<int> *font_id_map) {
  int NumTempProtos = 0;
  int NumConfigs = 0;
  int i;
  ADAPT_CLASS_STRUCT *Class;

  // first read high level adapted class structure
  Class = new ADAPT_CLASS_STRUCT;
  // The FRead below overwrites the whole struct, including the PermProtos and
  // PermConfigs pointers the constructor just allocated; release those
  // allocations first or the clobbering leaks them.
  FreeBitVector(Class->PermProtos);
  FreeBitVector(Class->PermConfigs);
  bool ok = fp->FRead(Class, sizeof(ADAPT_CLASS_STRUCT), 1) == 1;
  // The read above overwrote every member with file bytes, including the
  // pointer-bearing ones (the TempProtos list and the Config[] union
  // pointers). The destructor unconditionally destroys all MAX_NUM_CONFIGS
  // Config entries and walks TempProtos, so neutralise the file-sourced
  // pointers before any exit path can reach it; the members are then filled
  // with real allocations below.
  Class->TempProtos = NIL_LIST;
  for (i = 0; i < MAX_NUM_CONFIGS; i++) {
    Class->Config[i].Temp = nullptr;
  }

  // then read in the definitions of the permanent protos and configs
  Class->PermProtos = NewBitVector(MAX_NUM_PROTOS);
  Class->PermConfigs = NewBitVector(MAX_NUM_CONFIGS);
  zero_all_bits(Class->PermProtos, WordsInVectorOfSize(MAX_NUM_PROTOS));
  zero_all_bits(Class->PermConfigs, WordsInVectorOfSize(MAX_NUM_CONFIGS));
  ok = ok &&
       fp->FRead(Class->PermProtos, sizeof(uint32_t), WordsInVectorOfSize(MAX_NUM_PROTOS)) ==
           WordsInVectorOfSize(MAX_NUM_PROTOS) &&
       fp->FRead(Class->PermConfigs, sizeof(uint32_t), WordsInVectorOfSize(MAX_NUM_CONFIGS)) ==
           WordsInVectorOfSize(MAX_NUM_CONFIGS);
  // The loop above activated the Temp member of every Config[] union slot.
  // For slots the file marks permanent, activate the (aliased) Perm member so
  // the destructor reads the active union member rather than an inactive one.
  for (i = 0; i < MAX_NUM_CONFIGS; i++) {
    if (test_bit(Class->PermConfigs, i)) {
      Class->Config[i].Perm = nullptr;
    }
  }

  // then read in the list of temporary protos
  ok = ok && fp->FRead(&NumTempProtos, sizeof(int), 1) == 1;
  if (!ok || NumTempProtos < 0 || NumTempProtos > MAX_NUM_PROTOS) {
    tprintf("Bad read of adapted class!\n");
    delete Class;
    return nullptr;
  }
  for (i = 0; i < NumTempProtos; i++) {
    auto TempProto = new TEMP_PROTO_STRUCT;
    ok = fp->FRead(TempProto, sizeof(TEMP_PROTO_STRUCT), 1) == 1;
    Class->TempProtos = push_last(Class->TempProtos, TempProto);
    if (!ok) {
      tprintf("Bad read of adapted class!\n");
      delete Class;
      return nullptr;
    }
  }

  // then read in the adapted configs
  ok = fp->FRead(&NumConfigs, sizeof(int), 1) == 1;
  // NumConfigs is used as a loop bound that writes into the fixed-size
  // Config[] array, so reject a corrupt or malicious file instead of
  // writing out of bounds.
  if (!ok || NumConfigs < 0 || NumConfigs > MAX_NUM_CONFIGS) {
    tprintf("Bad read of adapted class!\n");
    delete Class;
    return nullptr;
  }
  // A new temporary config takes the next free slot of Config[]. If that were
  // marked as permanent, the destructor would delete it as a permanent one.
  for (i = NumConfigs; i < MAX_NUM_CONFIGS; i++) {
    if (test_bit(Class->PermConfigs, i)) {
      tprintf("Bad read of adapted class (permanent config %d of %d)!\n", i, NumConfigs);
      delete Class;
      return nullptr;
    }
  }
  for (i = 0; i < NumConfigs; i++) {
    int *font_id = nullptr;
    if (test_bit(Class->PermConfigs, i)) {
      Class->Config[i].Perm = ReadPermConfig(fp);
      if (Class->Config[i].Perm != nullptr) {
        font_id = &Class->Config[i].Perm->FontinfoId;
      }
    } else {
      Class->Config[i].Temp = ReadTempConfig(fp);
      if (Class->Config[i].Temp != nullptr) {
        font_id = &Class->Config[i].Temp->FontinfoId;
      }
    }
    if (font_id == nullptr) {
      tprintf("Bad read of adapted class (config %d)!\n", i);
      delete Class;
      return nullptr;
    }
    if (font_id_map != nullptr) {
      *font_id = MapFontinfoId(*font_id, *font_id_map);
    }
  }

  return (Class);

} /* ReadAdaptedClass */

/*---------------------------------------------------------------------------*/
/**
 * Read a set of adapted templates from file and return
 * a ptr to the templates.
 *
 * @param fp open text file to read adapted templates from
 * @return Ptr to adapted templates read from file.
 *
 * @note Globals: none
 */
ADAPT_TEMPLATES_STRUCT *Classify::ReadAdaptedTemplates(TFile *fp) {
  auto Templates = new ADAPT_TEMPLATES_STRUCT;

  // first read in the high level adaptive template struct
  const size_t ReadCount = fp->FRead(Templates, sizeof(ADAPT_TEMPLATES_STRUCT), 1);
  // The read above overwrote every member with file bytes, including the
  // Templates pointer and the Class[] array. ~ADAPT_TEMPLATES_STRUCT reads
  // Templates->NumClasses through Templates and deletes each Class[] entry,
  // so neutralise the file-sourced pointers before the reject path below can
  // reach the destructor; they are then filled with real allocations.
  Templates->Templates = nullptr;
  for (unsigned i = 0; i < MAX_NUM_CLASSES; i++) {
    Templates->Class[i] = nullptr;
  }
  if (ReadCount != 1) {
    tprintf("Bad read of adapted templates!\n");
    delete Templates;
    return nullptr;
  }

  // then read in the basic integer templates, but keep the font tables of
  // the pre-trained templates: the copy in the file is only needed to map
  // the font ids of the adapted configs to those tables
  std::vector<int> font_id_map;
  Templates->Templates = ReadIntTemplates(fp, false, &font_id_map);
  if (Templates->Templates == nullptr) {
    delete Templates;
    return nullptr;
  }
  // The classes of adapted templates are unichar ids, which index the
  // unicharset without any further check.
  if (Templates->Templates->NumClasses > unicharset.size()) {
    tprintf("Error: adapted templates have %u classes, but the unicharset has only %zu "
            "characters\n",
            Templates->Templates->NumClasses, unicharset.size());
    delete Templates;
    return nullptr;
  }

  // then read in the adaptive info for each class
  for (unsigned i = 0; i < (Templates->Templates)->NumClasses; i++) {
    // Adapted classes have no font set (see AddAdaptedClass), whatever the
    // file says: older versions wrote the id of an unrelated font set.
    Templates->Templates->Class[i]->font_set_id = -1;
    Templates->Class[i] = ReadAdaptedClass(fp, &font_id_map);
    if (Templates->Class[i] == nullptr) {
      tprintf("Bad read of adapted templates (class %u)!\n", i);
      delete Templates;
      return nullptr;
    }
    // The number of configs in the integer class selects the slot for a new
    // config, so the adapted class must have the same number: no config is
    // missing before that slot, and the slot is free.
    const ADAPT_CLASS_STRUCT *Class = Templates->Class[i];
    const INT_CLASS_STRUCT *IClass = Templates->Templates->Class[i];
    const int NumConfigs = IClass->NumConfigs;
    int NumPermConfigs = 0;
    for (int j = 0; j < MAX_NUM_CONFIGS; j++) {
      const bool has_config = ConfigIsPermanent(Class, j) ? PermConfigFor(Class, j) != nullptr
                                                          : TempConfigFor(Class, j) != nullptr;
      if (has_config != (j < NumConfigs)) {
        tprintf("Wrong number of configs in adapted templates (class %u)!\n", i);
        delete Templates;
        return nullptr;
      }
      if (has_config && ConfigIsPermanent(Class, j)) {
        NumPermConfigs++;
      }
    }
    // The number of permanent configs is stored, too, and tells whether the
    // class is empty. An empty class is filled by InitAdaptedClass, which
    // numbers the new protos from 0 and uses config 0, so its integer class
    // must be empty, too.
    if (Class->NumPermConfigs != NumPermConfigs ||
        (IsEmptyAdaptedClass(Class) && (IClass->NumProtos != 0 || NumConfigs != 0))) {
      tprintf("Inconsistent adapted templates (class %u)!\n", i);
      delete Templates;
      return nullptr;
    }
  }
  return (Templates);
} /* ReadAdaptedTemplates */

/*---------------------------------------------------------------------------*/
/**
 * Read a permanent configuration description from file
 * and return a ptr to it.
 *
 * @param fp open file to read permanent config from
 * @return Ptr to new permanent configuration description, or nullptr if the
 *         file is truncated.
 *
 * @note Globals: none
 */
PERM_CONFIG_STRUCT *ReadPermConfig(TFile *fp) {
  uint8_t NumAmbigs;
  if (fp->FRead(&NumAmbigs, sizeof(NumAmbigs), 1) != 1) {
    return nullptr;
  }
  auto Config = new PERM_CONFIG_STRUCT;
  Config->Ambigs = new UNICHAR_ID[NumAmbigs + 1];
  if (fp->FRead(Config->Ambigs, sizeof(UNICHAR_ID), NumAmbigs) != NumAmbigs ||
      fp->FRead(&(Config->FontinfoId), sizeof(int), 1) != 1) {
    delete Config;
    return nullptr;
  }
  Config->Ambigs[NumAmbigs] = -1;

  return (Config);

} /* ReadPermConfig */

/*---------------------------------------------------------------------------*/
/**
 * Read a temporary configuration description from file
 * and return a ptr to it.
 *
 * @param fp open file to read temporary config from
 * @return Ptr to new temporary configuration description, or nullptr if the
 *         file is truncated or has invalid data.
 *
 * @note Globals: none
 */
TEMP_CONFIG_STRUCT *ReadTempConfig(TFile *fp) {
  auto Config = new TEMP_CONFIG_STRUCT;
  const size_t ReadCount = fp->FRead(Config, sizeof(TEMP_CONFIG_STRUCT), 1);
  // The read above overwrote the pointer with file bytes, so reset it before
  // the destructor can use it.
  Config->Protos = nullptr;
  // MaxProtoId bounds the proto ids which are looked up in Protos, so it must
  // be a bit of that vector.
  if (ReadCount != 1 || Config->ProtoVectorSize > WordsInVectorOfSize(MAX_NUM_PROTOS) ||
      Config->MaxProtoId < 0 ||
      static_cast<size_t>(Config->MaxProtoId) >= Config->ProtoVectorSize * BITSINLONG) {
    delete Config;
    return nullptr;
  }

  Config->Protos = NewBitVector(Config->ProtoVectorSize * BITSINLONG);
  if (fp->FRead(Config->Protos, sizeof(uint32_t), Config->ProtoVectorSize) !=
      Config->ProtoVectorSize) {
    delete Config;
    return nullptr;
  }

  return (Config);

} /* ReadTempConfig */

/*---------------------------------------------------------------------------*/
/**
 * This routine writes a binary representation of Class
 * to File.
 *
 * @param File    open file to write Class to
 * @param Class   adapted class to write to File
 * @param NumConfigs  number of configs in Class
 *
 * @note Globals: none
 */
void WriteAdaptedClass(FILE *File, ADAPT_CLASS_STRUCT *Class, int NumConfigs) {
  /* first write high level adapted class structure (without its pointers) */
  std::vector<char> Image(sizeof(ADAPT_CLASS_STRUCT));
  CopyToImage(Image, offsetof(ADAPT_CLASS_STRUCT, NumPermConfigs), Class->NumPermConfigs);
  CopyToImage(Image, offsetof(ADAPT_CLASS_STRUCT, MaxNumTimesSeen), Class->MaxNumTimesSeen);
  fwrite(Image.data(), Image.size(), 1, File);

  /* then write out the definitions of the permanent protos and configs */
  fwrite(Class->PermProtos, sizeof(uint32_t), WordsInVectorOfSize(MAX_NUM_PROTOS), File);
  fwrite(Class->PermConfigs, sizeof(uint32_t), WordsInVectorOfSize(MAX_NUM_CONFIGS), File);

  /* then write out the list of temporary protos */
  uint32_t NumTempProtos = count(Class->TempProtos);
  fwrite(&NumTempProtos, sizeof(NumTempProtos), 1, File);
  auto TempProtos = Class->TempProtos;
  iterate(TempProtos) {
    auto proto = reinterpret_cast<TEMP_PROTO_STRUCT *>(TempProtos->node);
    std::vector<char> ProtoImage(sizeof(TEMP_PROTO_STRUCT));
    CopyToImage(ProtoImage, offsetof(TEMP_PROTO_STRUCT, ProtoId), proto->ProtoId);
    CopyToImage(ProtoImage, offsetof(TEMP_PROTO_STRUCT, Proto), proto->Proto);
    fwrite(ProtoImage.data(), ProtoImage.size(), 1, File);
  }

  /* then write out the adapted configs */
  fwrite(&NumConfigs, sizeof(int), 1, File);
  for (int i = 0; i < NumConfigs; i++) {
    if (test_bit(Class->PermConfigs, i)) {
      WritePermConfig(File, Class->Config[i].Perm);
    } else {
      WriteTempConfig(File, Class->Config[i].Temp);
    }
  }

} /* WriteAdaptedClass */

/*---------------------------------------------------------------------------*/
/**
 * This routine saves Templates to File in a binary format.
 *
 * @param File    open text file to write Templates to
 * @param Templates set of adapted templates to write to File
 *
 * @note Globals: none
 */
void Classify::WriteAdaptedTemplates(FILE *File, ADAPT_TEMPLATES_STRUCT *Templates) {
  /* first write the high level adaptive template struct (without its pointers) */
  std::vector<char> Image(sizeof(ADAPT_TEMPLATES_STRUCT));
  CopyToImage(Image, offsetof(ADAPT_TEMPLATES_STRUCT, NumNonEmptyClasses),
              Templates->NumNonEmptyClasses);
  CopyToImage(Image, offsetof(ADAPT_TEMPLATES_STRUCT, NumPermClasses), Templates->NumPermClasses);
  fwrite(Image.data(), Image.size(), 1, File);

  /* then write out the basic integer templates */
  WriteIntTemplates(File, Templates->Templates, unicharset);

  /* then write out the adaptive info for each class */
  for (unsigned i = 0; i < (Templates->Templates)->NumClasses; i++) {
    WriteAdaptedClass(File, Templates->Class[i], Templates->Templates->Class[i]->NumConfigs);
  }
} /* WriteAdaptedTemplates */

/*---------------------------------------------------------------------------*/
/**
 * This routine writes a binary representation of a
 * permanent configuration to File.
 *
 * @param File  open file to write Config to
 * @param Config  permanent config to write to File
 *
 * @note Globals: none
 */
void WritePermConfig(FILE *File, PERM_CONFIG_STRUCT *Config) {
  uint8_t NumAmbigs = 0;

  assert(Config != nullptr);
  while (Config->Ambigs[NumAmbigs] > 0) {
    ++NumAmbigs;
  }

  fwrite(&NumAmbigs, sizeof(uint8_t), 1, File);
  fwrite(Config->Ambigs, sizeof(UNICHAR_ID), NumAmbigs, File);
  fwrite(&(Config->FontinfoId), sizeof(int), 1, File);
} /* WritePermConfig */

/*---------------------------------------------------------------------------*/
/**
 * This routine writes a binary representation of a
 * temporary configuration to File.
 *
 * @param File  open file to write Config to
 * @param Config  temporary config to write to File
 *
 * @note Globals: none
 */
void WriteTempConfig(FILE *File, TEMP_CONFIG_STRUCT *Config) {
  assert(Config != nullptr);

  /* write the struct without its pointer to the protos, which follow it */
  std::vector<char> Image(sizeof(TEMP_CONFIG_STRUCT));
  CopyToImage(Image, offsetof(TEMP_CONFIG_STRUCT, NumTimesSeen), Config->NumTimesSeen);
  CopyToImage(Image, offsetof(TEMP_CONFIG_STRUCT, ProtoVectorSize), Config->ProtoVectorSize);
  CopyToImage(Image, offsetof(TEMP_CONFIG_STRUCT, MaxProtoId), Config->MaxProtoId);
  CopyToImage(Image, offsetof(TEMP_CONFIG_STRUCT, FontinfoId), Config->FontinfoId);
  fwrite(Image.data(), Image.size(), 1, File);
  fwrite(Config->Protos, sizeof(uint32_t), Config->ProtoVectorSize, File);

} /* WriteTempConfig */

} // namespace tesseract
